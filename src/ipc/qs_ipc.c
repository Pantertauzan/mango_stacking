#include "mango/ipc/qs_ipc.h"
#include "mango/common/log.h"
#include "mango/common/server.h"
#include "mango/common/util.h"
#include "mango/config/parse.h"
#include "mango/dispatch/bind.h"
#include "mango/input/autoscroll.h"
#include "mango/ipc/ipc.h"
#include "mango/layout/arrange.h"
#include "mango/layout/layout.h"
#include "mango/manage/client.h"
#include "mango/manage/monitor.h"
#include <cjson/cJSON.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <wayland-server-core.h>

#define QS_IPC_MAX_LINE (64 * 1024)
#define QS_IPC_MAX_MON_CACHE 16

struct qs_client {
	struct wl_list link;
	int fd;
	struct wl_event_source *source;
	char *buf;
	size_t buf_len;
	size_t buf_cap;
	bool in_callback;
	bool dead;
};

struct qs_mon_cache {
	bool valid;
	char name[64];
	int32_t active_tag;
	uint32_t occupied_mask;
	char layout[32];
};

struct qs_focus_cache {
	bool initialized;
	bool has_focus;
	uint32_t id;
	bool floating;
	bool maximized;
	bool xwayland;
	char *app_id;
	char *title;
};

static struct wl_list qs_clients;
static bool qs_clients_init;
static int qs_socket_fd = -1;
static struct wl_event_source *qs_event_source;
static char qs_socket_path[256];

static struct qs_mon_cache qs_mon_caches[QS_IPC_MAX_MON_CACHE];
static struct qs_focus_cache qs_focus_cache;
static bool qs_autoscroll_cached;

static void qs_cache_reset(void) {
	memset(qs_mon_caches, 0, sizeof(qs_mon_caches));
	free(qs_focus_cache.app_id);
	free(qs_focus_cache.title);
	memset(&qs_focus_cache, 0, sizeof(qs_focus_cache));
	qs_autoscroll_cached = false;
}

static bool qs_socket_is_live(const char *path) {
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return false;

	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	if (snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path) >=
		(int)sizeof(addr.sun_path)) {
		close(fd);
		return false;
	}

	bool live = (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
	close(fd);
	return live;
}

static void qs_remove_client(struct qs_client *client) {
	if (!client || client->dead)
		return;
	client->dead = true;
	wl_list_remove(&client->link);
	wl_list_init(&client->link);
	if (client->source) {
		wl_event_source_remove(client->source);
		client->source = NULL;
	}
	if (client->fd >= 0) {
		close(client->fd);
		client->fd = -1;
	}
	if (!client->in_callback) {
		free(client->buf);
		free(client);
	}
}

static bool qs_send_raw(int fd, const char *msg, size_t len) {
	if (fd < 0 || !msg)
		return false;
	return send(fd, msg, len, MSG_NOSIGNAL) >= 0;
}

static bool qs_send_json(int fd, cJSON *obj) {
	if (!obj || fd < 0)
		return false;
	char *raw = cJSON_PrintUnformatted(obj);
	if (!raw)
		return false;
	size_t len = strlen(raw);
	char *line = malloc(len + 2);
	if (!line) {
		free(raw);
		return false;
	}
	memcpy(line, raw, len);
	line[len] = '\n';
	line[len + 1] = '\0';
	free(raw);

	bool ok = qs_send_raw(fd, line, len + 1);
	free(line);
	return ok;
}

static void qs_broadcast_json(cJSON *obj) {
	if (!obj || !qs_clients_init || wl_list_empty(&qs_clients))
		return;
	char *raw = cJSON_PrintUnformatted(obj);
	if (!raw)
		return;
	size_t len = strlen(raw);
	char *line = malloc(len + 2);
	if (!line) {
		free(raw);
		return;
	}
	memcpy(line, raw, len);
	line[len] = '\n';
	line[len + 1] = '\0';
	free(raw);

	struct qs_client *client, *tmp;
	wl_list_for_each_safe(client, tmp, &qs_clients, link) {
		if (!qs_send_raw(client->fd, line, len + 1))
			qs_remove_client(client);
	}
	free(line);
}

static void qs_send_error(int fd, const char *message) {
	cJSON *resp = cJSON_CreateObject();
	cJSON_AddBoolToObject(resp, "ok", false);
	cJSON_AddStringToObject(resp, "error", message ? message : "error");
	qs_send_json(fd, resp);
	cJSON_Delete(resp);
}

static uint32_t qs_monitor_occupied_mask(Monitor *m) {
	uint32_t mask = 0;
	Client *c;
	wl_list_for_each(c, &server.clients, link) {
		if (c->mon != m || c->iskilling)
			continue;
		mask |= c->tags & TAGMASK;
	}
	return mask;
}

static cJSON *qs_build_workspace_event(Monitor *m, int32_t active_tag,
									   uint32_t occupied_mask,
									   const char *layout_name) {
	cJSON *ev = cJSON_CreateObject();
	cJSON_AddStringToObject(ev, "event", "workspace");
	cJSON_AddStringToObject(ev, "monitor",
							m->wlr_output->name ? m->wlr_output->name : "");
	cJSON_AddNumberToObject(ev, "active_tag", active_tag);
	cJSON_AddItemToObject(ev, "occupied_tags",
						  tags_mask_to_array(occupied_mask));
	cJSON_AddStringToObject(ev, "layout", layout_name ? layout_name : "");
	return ev;
}

static cJSON *qs_build_focus_event(Client *c) {
	cJSON *ev = cJSON_CreateObject();
	cJSON_AddStringToObject(ev, "event", "window_focus");
	if (!c || c->iskilling) {
		cJSON_AddNullToObject(ev, "id");
		cJSON_AddNullToObject(ev, "app_id");
		cJSON_AddNullToObject(ev, "title");
		cJSON_AddBoolToObject(ev, "floating", false);
		cJSON_AddBoolToObject(ev, "maximized", false);
		cJSON_AddBoolToObject(ev, "xwayland", false);
		return ev;
	}
	const char *app_id = client_get_appid(c);
	const char *title = client_get_title(c);
	cJSON_AddNumberToObject(ev, "id", c->id);
	cJSON_AddStringToObject(ev, "app_id", app_id ? app_id : "");
	cJSON_AddStringToObject(ev, "title", title ? title : "");
	cJSON_AddBoolToObject(ev, "floating", c->isfloating != 0);
	cJSON_AddBoolToObject(ev, "maximized", c->ismaximizescreen != 0);
	cJSON_AddBoolToObject(ev, "xwayland", c->type == X11);
	return ev;
}

static cJSON *qs_build_state_snapshot(void) {
	cJSON *root = cJSON_CreateObject();
	cJSON_AddStringToObject(root, "event", "state");

	cJSON *monitors = cJSON_CreateArray();
	Monitor *m;
	wl_list_for_each(m, &server.monitors, link) {
		if (!m->wlr_output || !m->wlr_output->enabled)
			continue;
		int32_t cur_tag = (int32_t)get_mon_curtag(m);
		const Layout *lt = m->pertag ? m->pertag->ltidxs[cur_tag] : NULL;
		uint32_t occupied = qs_monitor_occupied_mask(m);

		cJSON *mo = cJSON_CreateObject();
		cJSON_AddStringToObject(mo, "name",
								m->wlr_output->name ? m->wlr_output->name : "");
		cJSON_AddBoolToObject(mo, "active", m == server.selected_monitor);
		cJSON_AddNumberToObject(mo, "x", m->m.x);
		cJSON_AddNumberToObject(mo, "y", m->m.y);
		cJSON_AddNumberToObject(mo, "width", m->m.width);
		cJSON_AddNumberToObject(mo, "height", m->m.height);
		cJSON_AddNumberToObject(mo, "scale", m->wlr_output->scale);
		cJSON_AddNumberToObject(mo, "active_tag", cur_tag);
		cJSON_AddItemToObject(mo, "occupied_tags",
							  tags_mask_to_array(occupied));
		cJSON_AddStringToObject(mo, "layout", lt ? lt->name : "");
		cJSON_AddItemToObject(mo, "tags", build_tags_json(m));
		cJSON_AddItemToArray(monitors, mo);
	}
	cJSON_AddItemToObject(root, "monitors", monitors);

	cJSON *layouts_arr = cJSON_CreateArray();
	for (size_t i = 0; i < LENGTH(layouts); i++)
		cJSON_AddItemToArray(layouts_arr, cJSON_CreateString(layouts[i].name));
	cJSON_AddItemToObject(root, "layouts", layouts_arr);

	cJSON *windows = cJSON_CreateArray();
	Client *c;
	wl_list_for_each(c, &server.clients, link) {
		if (c->iskilling)
			continue;
		const char *app_id = client_get_appid(c);
		const char *title = client_get_title(c);
		cJSON *wo = cJSON_CreateObject();
		cJSON_AddNumberToObject(wo, "id", c->id);
		cJSON_AddStringToObject(wo, "app_id", app_id ? app_id : "");
		cJSON_AddStringToObject(wo, "title", title ? title : "");
		cJSON_AddStringToObject(wo, "monitor",
								c->mon && c->mon->wlr_output
									? c->mon->wlr_output->name
									: "");
		cJSON_AddItemToObject(wo, "tags", tags_mask_to_array(c->tags));
		cJSON_AddBoolToObject(wo, "focused", c->isfocusing);
		cJSON_AddBoolToObject(wo, "floating", c->isfloating != 0);
		cJSON_AddBoolToObject(wo, "maximized", c->ismaximizescreen != 0);
		cJSON_AddBoolToObject(wo, "minimized", c->isminimized != 0);
		cJSON_AddBoolToObject(wo, "fullscreen", c->isfullscreen != 0);
		cJSON_AddBoolToObject(wo, "xwayland", c->type == X11);
		cJSON_AddNumberToObject(wo, "x", c->geom.x);
		cJSON_AddNumberToObject(wo, "y", c->geom.y);
		cJSON_AddNumberToObject(wo, "width", c->geom.width);
		cJSON_AddNumberToObject(wo, "height", c->geom.height);
		cJSON_AddItemToArray(windows, wo);
	}
	cJSON_AddItemToObject(root, "windows", windows);

	Client *sel = server.selected_monitor ? server.selected_monitor->sel : NULL;
	if (sel && !sel->iskilling)
		cJSON_AddNumberToObject(root, "focused_window_id", sel->id);
	else
		cJSON_AddNullToObject(root, "focused_window_id");

	cJSON_AddBoolToObject(root, "autoscroll", autoscroll_is_active());
	return root;
}

static void qs_handle_json_line(struct qs_client *client, const char *line) {
	cJSON *req = cJSON_Parse(line);
	if (!req || !cJSON_IsObject(req)) {
		if (req)
			cJSON_Delete(req);
		qs_send_error(client->fd, "invalid json");
		return;
	}

	cJSON *cmd_item = cJSON_GetObjectItemCaseSensitive(req, "cmd");
	if (!cJSON_IsString(cmd_item) || !cmd_item->valuestring) {
		cJSON_Delete(req);
		qs_send_error(client->fd, "missing cmd");
		return;
	}
	const char *cmd = cmd_item->valuestring;

	if (strcmp(cmd, "get_state") == 0) {
		cJSON *snap = qs_build_state_snapshot();
		qs_send_json(client->fd, snap);
		cJSON_Delete(snap);
	} else if (strcmp(cmd, "set_layout") == 0) {
		cJSON *layout_item = cJSON_GetObjectItemCaseSensitive(req, "layout");
		if (!cJSON_IsString(layout_item) || !layout_item->valuestring) {
			cJSON_Delete(req);
			qs_send_error(client->fd, "missing layout");
			return;
		}
		const Layout *target_lt = NULL;
		for (size_t i = 0; i < LENGTH(layouts); i++) {
			if (strcmp(layouts[i].name, layout_item->valuestring) == 0) {
				target_lt = &layouts[i];
				break;
			}
		}
		if (!target_lt) {
			cJSON_Delete(req);
			qs_send_error(client->fd, "unknown layout");
			return;
		}

		Monitor *m = server.selected_monitor;
		cJSON *mon_item = cJSON_GetObjectItemCaseSensitive(req, "monitor");
		if (cJSON_IsString(mon_item) && mon_item->valuestring) {
			m = monitor_by_name(mon_item->valuestring);
			if (!m) {
				cJSON_Delete(req);
				qs_send_error(client->fd, "monitor not found");
				return;
			}
		}
		if (!m) {
			cJSON_Delete(req);
			qs_send_error(client->fd, "no active monitor");
			return;
		}

		m->pertag->ltidxs[get_mon_curtag(m)] = target_lt;
		clear_visible_fullscreen_and_maximize_screen_state(m);
		arrange(m, false, false);
		printstatus(IPC_WATCH_ARRANGGE);

		cJSON *resp = cJSON_CreateObject();
		cJSON_AddBoolToObject(resp, "ok", true);
		cJSON_AddStringToObject(resp, "cmd", "set_layout");
		cJSON_AddStringToObject(resp, "layout", target_lt->name);
		qs_send_json(client->fd, resp);
		cJSON_Delete(resp);
	} else if (strcmp(cmd, "focus_window") == 0) {
		cJSON *id_item = cJSON_GetObjectItemCaseSensitive(req, "id");
		if (!cJSON_IsNumber(id_item) || id_item->valueint <= 0) {
			cJSON_Delete(req);
			qs_send_error(client->fd, "invalid id");
			return;
		}
		Client *c = client_by_id_all((uint32_t)id_item->valueint);
		if (!c || c->iskilling) {
			cJSON_Delete(req);
			qs_send_error(client->fd, "window not found");
			return;
		}
		if (c->isminimized)
			unminimize(c);
		if (c->mon && !(c->tags & c->mon->tagset[c->mon->seltags]) &&
			!c->isglobal) {
			client_view_on_monitor(&(Arg){.ui = c->tags}, true, c->mon, false);
		}
		client_focus(c, (FocusOpts){.lift = true});
		printstatus(IPC_WATCH_ARRANGGE);

		cJSON *resp = cJSON_CreateObject();
		cJSON_AddBoolToObject(resp, "ok", true);
		cJSON_AddStringToObject(resp, "cmd", "focus_window");
		cJSON_AddNumberToObject(resp, "id", c->id);
		qs_send_json(client->fd, resp);
		cJSON_Delete(resp);
	} else if (strcmp(cmd, "toggle_floating") == 0) {
		Client *c = NULL;
		cJSON *id_item = cJSON_GetObjectItemCaseSensitive(req, "id");
		if (cJSON_IsNumber(id_item) && id_item->valueint > 0)
			c = client_by_id_all((uint32_t)id_item->valueint);
		else if (server.selected_monitor)
			c = server.selected_monitor->sel;

		if (!c || c->iskilling) {
			cJSON_Delete(req);
			qs_send_error(client->fd, "window not found");
			return;
		}
		toggle_floating(&(Arg){.tc = c});

		cJSON *resp = cJSON_CreateObject();
		cJSON_AddBoolToObject(resp, "ok", true);
		cJSON_AddStringToObject(resp, "cmd", "toggle_floating");
		cJSON_AddNumberToObject(resp, "id", c->id);
		cJSON_AddBoolToObject(resp, "floating", c->isfloating != 0);
		qs_send_json(client->fd, resp);
		cJSON_Delete(resp);
	} else {
		qs_send_error(client->fd, "unknown command");
	}

	cJSON_Delete(req);
}

static int qs_client_data_cb(int fd, uint32_t mask, void *data) {
	struct qs_client *client = data;
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
		qs_remove_client(client);
		return 0;
	}

	if (!(mask & WL_EVENT_READABLE))
		return 0;

	client->in_callback = true;
	for (;;) {
		size_t avail = client->buf_cap - client->buf_len;
		if (avail < 1024) {
			size_t new_cap = client->buf_cap ? client->buf_cap * 2 : 4096;
			if (new_cap > QS_IPC_MAX_LINE + 1)
				new_cap = QS_IPC_MAX_LINE + 1;
			if (client->buf_cap >= QS_IPC_MAX_LINE + 1) {
				qs_send_error(client->fd, "line too long");
				qs_remove_client(client);
				break;
			}
			char *new_buf = realloc(client->buf, new_cap);
			if (!new_buf) {
				qs_remove_client(client);
				break;
			}
			client->buf = new_buf;
			client->buf_cap = new_cap;
			avail = client->buf_cap - client->buf_len;
		}

		ssize_t n =
			recv(fd, client->buf + client->buf_len, avail - 1, 0);
		if (n == 0) {
			qs_remove_client(client);
			break;
		}
		if (n < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK)
				break;
			qs_remove_client(client);
			break;
		}

		client->buf_len += (size_t)n;
		client->buf[client->buf_len] = '\0';

		for (;;) {
			char *nl = memchr(client->buf, '\n', client->buf_len);
			if (!nl)
				break;
			*nl = '\0';
			if (nl > client->buf && nl[-1] == '\r')
				nl[-1] = '\0';
			char *line = client->buf[0] != '\0' ? strdup(client->buf) : NULL;

			size_t consumed = (size_t)(nl - client->buf) + 1;
			size_t remaining = client->buf_len - consumed;
			if (remaining > 0)
				memmove(client->buf, nl + 1, remaining);
			client->buf_len = remaining;
			client->buf[client->buf_len] = '\0';

			if (line) {
				qs_handle_json_line(client, line);
				free(line);
			}
			if (client->dead)
				break;
		}
		if (client->dead)
			break;
	}
	client->in_callback = false;
	if (client->dead) {
		free(client->buf);
		free(client);
	}
	return 0;
}

static int qs_handle_connection(int fd, uint32_t mask, void *data) {
	struct wl_event_loop *loop = data;
	int cfd = accept(fd, NULL, NULL);
	if (cfd < 0)
		return 0;

	int flags = fcntl(cfd, F_GETFL, 0);
	if (flags == -1 || fcntl(cfd, F_SETFL, flags | O_NONBLOCK) == -1) {
		close(cfd);
		return 0;
	}
	flags = fcntl(cfd, F_GETFD, 0);
	if (flags == -1 || fcntl(cfd, F_SETFD, flags | FD_CLOEXEC) == -1) {
		close(cfd);
		return 0;
	}

	struct qs_client *client = calloc(1, sizeof(*client));
	if (!client) {
		close(cfd);
		return 0;
	}
	client->fd = cfd;
	client->source = wl_event_loop_add_fd(
		loop, cfd, WL_EVENT_READABLE | WL_EVENT_HANGUP | WL_EVENT_ERROR,
		qs_client_data_cb, client);
	if (!client->source) {
		close(cfd);
		free(client);
		return 0;
	}
	wl_list_insert(&qs_clients, &client->link);
	return 0;
}

static struct qs_mon_cache *qs_find_or_alloc_mon_cache(const char *name) {
	struct qs_mon_cache *empty = NULL;
	for (int i = 0; i < QS_IPC_MAX_MON_CACHE; i++) {
		if (qs_mon_caches[i].valid && strcmp(qs_mon_caches[i].name, name) == 0)
			return &qs_mon_caches[i];
		if (!qs_mon_caches[i].valid && !empty)
			empty = &qs_mon_caches[i];
	}
	if (empty) {
		empty->valid = false;
		snprintf(empty->name, sizeof(empty->name), "%s", name);
	}
	return empty;
}

void qs_ipc_on_status_change(void) {
	if (qs_socket_fd < 0 || !qs_clients_init)
		return;

	Monitor *m;
	wl_list_for_each(m, &server.monitors, link) {
		if (!m->wlr_output || !m->wlr_output->enabled)
			continue;
		const char *name = m->wlr_output->name ? m->wlr_output->name : "";
		int32_t cur_tag = (int32_t)get_mon_curtag(m);
		uint32_t occupied = qs_monitor_occupied_mask(m);
		const Layout *lt = m->pertag ? m->pertag->ltidxs[cur_tag] : NULL;
		const char *layout_name = lt ? lt->name : "";

		struct qs_mon_cache *mc = qs_find_or_alloc_mon_cache(name);
		bool changed = !mc || !mc->valid || mc->active_tag != cur_tag ||
					   mc->occupied_mask != occupied ||
					   strcmp(mc->layout, layout_name) != 0;
		if (!changed)
			continue;

		if (mc) {
			mc->valid = true;
			mc->active_tag = cur_tag;
			mc->occupied_mask = occupied;
			snprintf(mc->layout, sizeof(mc->layout), "%s", layout_name);
		}
		if (!wl_list_empty(&qs_clients)) {
			cJSON *ev =
				qs_build_workspace_event(m, cur_tag, occupied, layout_name);
			qs_broadcast_json(ev);
			cJSON_Delete(ev);
		}
	}

	Client *sel = server.selected_monitor ? server.selected_monitor->sel : NULL;
	if (sel && sel->iskilling)
		sel = NULL;
	bool has_focus = (sel != NULL);
	uint32_t id = has_focus ? sel->id : 0;
	bool floating = has_focus && sel->isfloating != 0;
	bool maximized = has_focus && sel->ismaximizescreen != 0;
	bool xwayland = has_focus && sel->type == X11;
	const char *app_id = has_focus ? client_get_appid(sel) : NULL;
	const char *title = has_focus ? client_get_title(sel) : NULL;
	if (!app_id)
		app_id = "";
	if (!title)
		title = "";

	bool focus_changed =
		!qs_focus_cache.initialized || qs_focus_cache.has_focus != has_focus ||
		qs_focus_cache.id != id || qs_focus_cache.floating != floating ||
		qs_focus_cache.maximized != maximized ||
		qs_focus_cache.xwayland != xwayland ||
		!qs_focus_cache.app_id || strcmp(qs_focus_cache.app_id, app_id) != 0 ||
		!qs_focus_cache.title || strcmp(qs_focus_cache.title, title) != 0;

	if (focus_changed) {
		qs_focus_cache.initialized = true;
		qs_focus_cache.has_focus = has_focus;
		qs_focus_cache.id = id;
		qs_focus_cache.floating = floating;
		qs_focus_cache.maximized = maximized;
		qs_focus_cache.xwayland = xwayland;
		free(qs_focus_cache.app_id);
		free(qs_focus_cache.title);
		qs_focus_cache.app_id = strdup(app_id);
		qs_focus_cache.title = strdup(title);

		if (!wl_list_empty(&qs_clients)) {
			cJSON *ev = qs_build_focus_event(sel);
			qs_broadcast_json(ev);
			cJSON_Delete(ev);
		}
	}
}

void qs_ipc_notify_autoscroll(bool active) {
	if (qs_socket_fd < 0 || !qs_clients_init)
		return;
	if (qs_autoscroll_cached == active)
		return;
	qs_autoscroll_cached = active;
	if (wl_list_empty(&qs_clients))
		return;

	cJSON *ev = cJSON_CreateObject();
	cJSON_AddStringToObject(ev, "event", "autoscroll");
	cJSON_AddBoolToObject(ev, "active", active);
	qs_broadcast_json(ev);
	cJSON_Delete(ev);
}

void qs_ipc_init(struct wl_event_loop *loop) {
	if (!qs_clients_init) {
		wl_list_init(&qs_clients);
		qs_clients_init = true;
	}
	if (!loop || !config.qs_ipc_enable || qs_socket_fd >= 0)
		return;

	const char *xdg_runtime = getenv("XDG_RUNTIME_DIR");
	if (!xdg_runtime || xdg_runtime[0] == '\0')
		return;

	char preferred[256];
	snprintf(preferred, sizeof(preferred), "%s/mango-qs.sock", xdg_runtime);
	if (qs_socket_is_live(preferred)) {
		snprintf(qs_socket_path, sizeof(qs_socket_path),
				 "%s/mango-qs-%d.sock", xdg_runtime, getpid());
	} else {
		snprintf(qs_socket_path, sizeof(qs_socket_path), "%s", preferred);
		unlink(qs_socket_path);
	}

	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return;

	int flags = fcntl(fd, F_GETFD, 0);
	if (flags == -1 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == -1) {
		close(fd);
		return;
	}
	flags = fcntl(fd, F_GETFL, 0);
	if (flags == -1 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
		close(fd);
		return;
	}

	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	int len =
		snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", qs_socket_path);
	if (len < 0 || (size_t)len >= sizeof(addr.sun_path)) {
		mango_error(true, WLR_ERROR, "QS IPC socket path too long");
		close(fd);
		return;
	}

	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		mango_error(true, WLR_ERROR, "QS IPC bind(%s) failed: %s",
					qs_socket_path, strerror(errno));
		close(fd);
		return;
	}
	if (listen(fd, 16) < 0) {
		close(fd);
		unlink(qs_socket_path);
		return;
	}

	qs_event_source = wl_event_loop_add_fd(loop, fd, WL_EVENT_READABLE,
										   qs_handle_connection, loop);
	if (!qs_event_source) {
		close(fd);
		unlink(qs_socket_path);
		return;
	}

	qs_socket_fd = fd;
	qs_cache_reset();
	setenv("MANGO_QS_SOCKET", qs_socket_path, 1);
	mango_error(true, WLR_INFO, "Quickshell IPC listening on %s",
				qs_socket_path);
}

void qs_ipc_cleanup(void) {
	if (qs_clients_init) {
		struct qs_client *client, *tmp;
		wl_list_for_each_safe(client, tmp, &qs_clients, link)
			qs_remove_client(client);
	}
	if (qs_event_source) {
		wl_event_source_remove(qs_event_source);
		qs_event_source = NULL;
	}
	if (qs_socket_fd >= 0) {
		close(qs_socket_fd);
		qs_socket_fd = -1;
	}
	if (qs_socket_path[0] != '\0') {
		unlink(qs_socket_path);
		qs_socket_path[0] = '\0';
	}
	unsetenv("MANGO_QS_SOCKET");
	qs_cache_reset();
}

void qs_ipc_reapply(void) {
	if (config.qs_ipc_enable && qs_socket_fd < 0)
		qs_ipc_init(server.event_loop);
	else if (!config.qs_ipc_enable && qs_socket_fd >= 0)
		qs_ipc_cleanup();
}
