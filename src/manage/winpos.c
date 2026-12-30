#include "mango/manage/winpos.h"
#include "mango/common/log.h"
#include "mango/common/server.h"
#include "mango/common/util.h"
#include "mango/config/parse.h"
#include "mango/layout/layout.h"
#include "mango/manage/client.h"
#include "mango/manage/monitor.h"
#include <cjson/cJSON.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define WINPOS_MAX_ENTRIES 256
#define WINPOS_MIN_W 100
#define WINPOS_MIN_H 80

typedef struct {
	char app_id[128];
	char monitor[64];
	int32_t x;
	int32_t y;
	int32_t width;
	int32_t height;
	bool maximized;
} WinPosEntry;

static WinPosEntry *winpos_entries = NULL;
static size_t winpos_count = 0;
static size_t winpos_cap = 0;
static bool winpos_dirty = false;
static bool winpos_shutting_down = false;

static bool winpos_get_dir(char *buf, size_t size) {
	const char *xdg = getenv("XDG_STATE_HOME");
	const char *base = NULL;
	const char *suffix = "";

	if (xdg && xdg[0] != '\0') {
		base = xdg;
		suffix = "/mango_stacking";
	} else {
		const char *home = getenv("HOME");
		if (!home || home[0] == '\0')
			return false;
		base = home;
		suffix = "/.local/state/mango_stacking";
	}

	size_t len = strlen(base);
	while (len > 1 && base[len - 1] == '/')
		len--;
	if (len == 1 && base[0] == '/')
		len = 0;

	int n = snprintf(buf, size, "%.*s%s", (int)len, base, suffix);
	return n > 0 && (size_t)n < size;
}

static void mkdir_p(const char *path) {
	char tmp[1024];
	if (snprintf(tmp, sizeof(tmp), "%s", path) >= (int)sizeof(tmp))
		return;
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	mkdir(tmp, 0755);
}

static int winpos_find_index(const char *app_id) {
	if (!app_id || !app_id[0])
		return -1;
	for (size_t i = 0; i < winpos_count; i++) {
		if (strcmp(winpos_entries[i].app_id, app_id) == 0)
			return (int)i;
	}
	return -1;
}

static void winpos_upsert(const WinPosEntry *entry) {
	if (!entry || !entry->app_id[0] || entry->width <= 0 || entry->height <= 0)
		return;

	int idx = winpos_find_index(entry->app_id);
	if (idx >= 0) {
		/* Move updated entry to the end for simple LRU ordering */
		if ((size_t)idx + 1 < winpos_count) {
			memmove(&winpos_entries[idx], &winpos_entries[idx + 1],
					(winpos_count - (size_t)idx - 1) * sizeof(WinPosEntry));
		}
		winpos_entries[winpos_count - 1] = *entry;
		winpos_dirty = true;
		return;
	}

	if (winpos_count >= WINPOS_MAX_ENTRIES) {
		memmove(&winpos_entries[0], &winpos_entries[1],
				(winpos_count - 1) * sizeof(WinPosEntry));
		winpos_entries[winpos_count - 1] = *entry;
		winpos_dirty = true;
		return;
	}

	if (winpos_count == winpos_cap) {
		size_t next_cap = winpos_cap ? winpos_cap * 2 : 32;
		if (next_cap > WINPOS_MAX_ENTRIES)
			next_cap = WINPOS_MAX_ENTRIES;
		WinPosEntry *next =
			realloc(winpos_entries, next_cap * sizeof(WinPosEntry));
		if (!next)
			return;
		winpos_entries = next;
		winpos_cap = next_cap;
	}

	winpos_entries[winpos_count++] = *entry;
	winpos_dirty = true;
}

static void winpos_flush(void) {
	if (!winpos_dirty)
		return;

	char dir[900];
	if (!winpos_get_dir(dir, sizeof(dir)))
		return;
	mkdir_p(dir);

	char path[1024];
	char tmp_path[1040];
	if (snprintf(path, sizeof(path), "%s/window_positions.json", dir) >=
			(int)sizeof(path) ||
		snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%d", path,
				 (int)getpid()) >= (int)sizeof(tmp_path))
		return;

	cJSON *arr = cJSON_CreateArray();
	if (!arr)
		return;

	for (size_t i = 0; i < winpos_count; i++) {
		const WinPosEntry *e = &winpos_entries[i];
		cJSON *obj = cJSON_CreateObject();
		if (!obj)
			continue;
		cJSON_AddStringToObject(obj, "app_id", e->app_id);
		cJSON_AddStringToObject(obj, "monitor", e->monitor);
		cJSON_AddNumberToObject(obj, "x", e->x);
		cJSON_AddNumberToObject(obj, "y", e->y);
		cJSON_AddNumberToObject(obj, "width", e->width);
		cJSON_AddNumberToObject(obj, "height", e->height);
		cJSON_AddBoolToObject(obj, "maximized", e->maximized);
		cJSON_AddItemToArray(arr, obj);
	}

	char *json = cJSON_PrintUnformatted(arr);
	cJSON_Delete(arr);
	if (!json)
		return;

	FILE *fp = fopen(tmp_path, "w");
	if (fp) {
		size_t len = strlen(json);
		bool ok = (fwrite(json, 1, len, fp) == len) && (fputc('\n', fp) != EOF);
		if (fclose(fp) == 0 && ok) {
			if (rename(tmp_path, path) == 0)
				winpos_dirty = false;
			else
				unlink(tmp_path);
		} else {
			unlink(tmp_path);
		}
	}
	free(json);
}

void winpos_load(void) {
	winpos_shutting_down = false;
	char dir[900];
	if (!winpos_get_dir(dir, sizeof(dir)))
		return;

	char path[1024];
	if (snprintf(path, sizeof(path), "%s/window_positions.json", dir) >=
		(int)sizeof(path))
		return;

	FILE *fp = fopen(path, "r");
	if (!fp)
		return;

	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		return;
	}
	long sz = ftell(fp);
	if (sz <= 0 || sz > 1024 * 1024) {
		fclose(fp);
		return;
	}
	rewind(fp);

	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(fp);
		return;
	}
	size_t nread = fread(buf, 1, (size_t)sz, fp);
	fclose(fp);
	buf[nread] = '\0';

	cJSON *arr = cJSON_Parse(buf);
	free(buf);
	if (!cJSON_IsArray(arr)) {
		cJSON_Delete(arr);
		return;
	}

	cJSON *item = NULL;
	cJSON_ArrayForEach(item, arr) {
		if (!cJSON_IsObject(item))
			continue;
		cJSON *app = cJSON_GetObjectItemCaseSensitive(item, "app_id");
		cJSON *mon = cJSON_GetObjectItemCaseSensitive(item, "monitor");
		cJSON *x = cJSON_GetObjectItemCaseSensitive(item, "x");
		cJSON *y = cJSON_GetObjectItemCaseSensitive(item, "y");
		cJSON *w = cJSON_GetObjectItemCaseSensitive(item, "width");
		cJSON *h = cJSON_GetObjectItemCaseSensitive(item, "height");
		cJSON *mx = cJSON_GetObjectItemCaseSensitive(item, "maximized");
		if (!cJSON_IsString(app) || !app->valuestring || !app->valuestring[0] ||
			!cJSON_IsNumber(x) || !cJSON_IsNumber(y) || !cJSON_IsNumber(w) ||
			!cJSON_IsNumber(h))
			continue;

		WinPosEntry e = {0};
		snprintf(e.app_id, sizeof(e.app_id), "%s", app->valuestring);
		if (cJSON_IsString(mon) && mon->valuestring)
			snprintf(e.monitor, sizeof(e.monitor), "%s", mon->valuestring);
		e.x = (int32_t)x->valueint;
		e.y = (int32_t)y->valueint;
		e.width = (int32_t)w->valueint;
		e.height = (int32_t)h->valueint;
		e.maximized = cJSON_IsBool(mx) && cJSON_IsTrue(mx);
		winpos_upsert(&e);
	}
	winpos_dirty = false;
	cJSON_Delete(arr);
}

struct wlr_box winpos_clamp_box(struct wlr_box work_area,
								struct wlr_box saved) {
	if (work_area.width <= 0 || work_area.height <= 0)
		return saved;

	int32_t min_w = MANGO_MIN(WINPOS_MIN_W, work_area.width);
	int32_t min_h = MANGO_MIN(WINPOS_MIN_H, work_area.height);
	int32_t w = saved.width;
	int32_t h = saved.height;
	if (w < min_w)
		w = min_w;
	if (w > work_area.width)
		w = work_area.width;
	if (h < min_h)
		h = min_h;
	if (h > work_area.height)
		h = work_area.height;

	int32_t x = saved.x;
	int32_t y = saved.y;
	if (x < work_area.x)
		x = work_area.x;
	if (x + w > work_area.x + work_area.width)
		x = work_area.x + work_area.width - w;
	if (y < work_area.y)
		y = work_area.y;
	if (y + h > work_area.y + work_area.height)
		y = work_area.y + work_area.height - h;

	return (struct wlr_box){.x = x, .y = y, .width = w, .height = h};
}

void winpos_record(const Client *c, bool flush) {
	if (winpos_shutting_down || !config.remember_window_position || !c ||
		!c->mon || !c->mon->wlr_output)
		return;
	if (!c->isfloating || c->isnamedscratchpad || c->isoverlay ||
		c->isfullscreen || client_is_unmanaged((Client *)c) ||
		client_is_x11_popup((Client *)c))
		return;

	const char *app_id = client_get_appid((Client *)c);
	if (!app_id || !app_id[0] || strcmp(app_id, "broken") == 0)
		return;

	struct wlr_box box = c->geom;
	if (c->ismaximizescreen) {
		if (c->has_pre_snap_geom && c->pre_snap_geom.width > 0 &&
			c->pre_snap_geom.height > 0)
			box = c->pre_snap_geom;
		else if (c->float_geom.width > 0 && c->float_geom.height > 0)
			box = c->float_geom;
	}
	if (box.width <= 0 || box.height <= 0)
		return;

	WinPosEntry e = {0};
	snprintf(e.app_id, sizeof(e.app_id), "%s", app_id);
	if (c->mon->wlr_output->name)
		snprintf(e.monitor, sizeof(e.monitor), "%s", c->mon->wlr_output->name);
	e.x = box.x;
	e.y = box.y;
	e.width = box.width;
	e.height = box.height;
	e.maximized = c->ismaximizescreen != 0;

	winpos_upsert(&e);
	if (flush)
		winpos_flush();
}

static Monitor *winpos_find_monitor(const char *name) {
	if (!name || !name[0])
		return NULL;
	Monitor *m;
	wl_list_for_each(m, &server.monitors, link) {
		if (m->wlr_output && m->wlr_output->enabled && m->wlr_output->name &&
			strcmp(m->wlr_output->name, name) == 0)
			return m;
	}
	return NULL;
}

static bool has_overlapping_window_at(const Client *self, Monitor *mon,
									  int32_t x, int32_t y) {
	Client *other;
	wl_list_for_each(other, &server.clients, link) {
		if (other == self || other->iskilling || other->isminimized ||
			other->mon != mon || !other->isfloating)
			continue;
		if (abs(other->geom.x - x) < 16 && abs(other->geom.y - y) < 16)
			return true;
	}
	return false;
}

bool winpos_restore(Client *c, Monitor **mon_ptr, bool rule_set_mon,
					bool rule_set_pos, bool rule_set_size,
					uint32_t target_tags) {
	if (winpos_shutting_down || !config.remember_window_position || !c ||
		!mon_ptr || !*mon_ptr)
		return false;
	if (rule_set_pos || c->isnamedscratchpad || c->isoverlay ||
		c->isfullscreen || client_is_unmanaged(c) || client_is_x11_popup(c))
		return false;

	Monitor *mon = *mon_ptr;
	uint32_t tag_idx = target_tags ? get_tags_first_tag_num(target_tags)
								   : get_mon_curtag(mon);
	bool stacking_mode = mon->pertag && tag_idx <= (uint32_t)config.tag_num &&
						 mon->pertag->ltidxs[tag_idx] &&
						 mon->pertag->ltidxs[tag_idx]->id == STACKING;
	if (!c->isfloating && !stacking_mode)
		return false;

	const char *app_id = client_get_appid(c);
	if (!app_id || !app_id[0] || strcmp(app_id, "broken") == 0)
		return false;

	int idx = winpos_find_index(app_id);
	if (idx < 0)
		return false;

	const WinPosEntry *saved = &winpos_entries[idx];
	if (!rule_set_mon && saved->monitor[0]) {
		Monitor *saved_mon = winpos_find_monitor(saved->monitor);
		if (saved_mon) {
			mon = saved_mon;
			*mon_ptr = saved_mon;
		}
	}

	struct wlr_box desired = {
		.x = saved->x,
		.y = saved->y,
		.width = rule_set_size && c->float_geom.width > 0 ? c->float_geom.width
														  : saved->width,
		.height = rule_set_size && c->float_geom.height > 0
					  ? c->float_geom.height
					  : saved->height,
	};
	struct wlr_box box = winpos_clamp_box(mon->w, desired);

	/* Stagger slightly if another window is already at the exact same spot */
	for (int step = 0; step < 6 && has_overlapping_window_at(c, mon, box.x, box.y);
		 step++) {
		box.x += 32;
		box.y += 32;
		box = winpos_clamp_box(mon->w, box);
	}

	c->float_geom = box;
	c->geom = box;
	c->iscustompos = 1;
	c->iscustomsize = 1;

	if (saved->maximized && !c->ismaximizescreen) {
		c->pre_snap_geom = box;
		c->has_pre_snap_geom = true;
		c->ismaximizescreen = 1;
		c->edge_snap_zone = EDGE_SNAP_MAXIMIZE;
	}
	return true;
}

void winpos_save_all_and_cleanup(void) {
	if (config.remember_window_position) {
		Client *c;
		wl_list_for_each(c, &server.clients, link) {
			if (!c->iskilling)
				winpos_record(c, false);
		}
		winpos_flush();
	}
	winpos_shutting_down = true;
	free(winpos_entries);
	winpos_entries = NULL;
	winpos_count = 0;
	winpos_cap = 0;
	winpos_dirty = false;
}
