#include "mango/input/autoscroll.h"
#include "mango/common/input-event-codes.h"
#include "mango/common/server.h"
#include "mango/common/util.h"
#include "mango/config/parse.h"
#include "mango/input/keyboard.h"
#include "mango/input/pointer.h"
#include "mango/input/seat.h"
#include "mango/ipc/qs_ipc.h"
#include "mango/manage/monitor.h"
#include "mango/switcher/switcher.h"
#include "mango/workspace_overview/workspace_overview.h"
#include <cairo.h>
#include <drm_fourcc.h>
#include <math.h>
#include <scenefx/types/wlr_scene.h>
#include <stdlib.h>
#include <time.h>
#include <wayland-server-core.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_seat.h>

enum autoscroll_phase {
	AS_IDLE = 0,
	AS_PENDING,
	AS_ACTIVE,
};

struct autoscroll_cairo_buffer {
	struct wlr_buffer base;
	cairo_surface_t *surface;
};

static void autoscroll_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct autoscroll_cairo_buffer *buf =
		wl_container_of(wlr_buffer, buf, base);
	if (buf->surface)
		cairo_surface_destroy(buf->surface);
	free(buf);
}

static bool autoscroll_buffer_begin_data_ptr_access(
	struct wlr_buffer *wlr_buffer, uint32_t flags, void **data,
	uint32_t *format, size_t *stride) {
	if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE)
		return false;

	struct autoscroll_cairo_buffer *buf =
		wl_container_of(wlr_buffer, buf, base);
	if (!buf->surface)
		return false;

	*data = cairo_image_surface_get_data(buf->surface);
	*format = DRM_FORMAT_ARGB8888;
	*stride = cairo_image_surface_get_stride(buf->surface);
	return true;
}

static void autoscroll_buffer_end_data_ptr_access(
	struct wlr_buffer *wlr_buffer) {}

static const struct wlr_buffer_impl autoscroll_buffer_impl = {
	.destroy = autoscroll_buffer_destroy,
	.begin_data_ptr_access = autoscroll_buffer_begin_data_ptr_access,
	.end_data_ptr_access = autoscroll_buffer_end_data_ptr_access,
};

static struct {
	enum autoscroll_phase state;
	bool shutting_down;
	double anchor_x;
	double anchor_y;
	uint32_t press_time_msec;
	bool button_held;
	bool scrolled_while_held;
	uint32_t swallow_release_button;
	struct wl_event_source *hold_timer;
	struct wl_event_source *tick_timer;
	struct timespec last_tick;
	struct wlr_surface *target_surface;
	struct wl_listener target_destroy;
	struct wlr_scene_buffer *icon_node;
	struct wlr_buffer *icon_buffer;
} as;

static double autoscroll_axis_rate(double offset, int32_t deadzone,
								   double speed) {
	double mag = fabs(offset) - (double)deadzone;
	if (mag <= 0.0)
		return 0.0;
	double rate = (mag * 4.0 + (mag * mag) * 0.04) * speed;
	return offset > 0.0 ? rate : -rate;
}

AutoscrollStep autoscroll_compute_step(double anchor_x, double anchor_y,
									   double cur_x, double cur_y,
									   int32_t deadzone, double speed,
									   double delta_ms) {
	if (delta_ms <= 0.0 || speed <= 0.0)
		return (AutoscrollStep){0};
	if (delta_ms > 100.0)
		delta_ms = 100.0;
	if (deadzone < 0)
		deadzone = 0;

	double dx = autoscroll_axis_rate(cur_x - anchor_x, deadzone, speed) *
				(delta_ms / 1000.0);
	double dy = autoscroll_axis_rate(cur_y - anchor_y, deadzone, speed) *
				(delta_ms / 1000.0);
	bool active = (dx != 0.0 || dy != 0.0);
	return (AutoscrollStep){.dx = dx, .dy = dy, .active = active};
}

static void autoscroll_icon_hide(void) {
	if (as.icon_node) {
		wlr_scene_node_destroy(&as.icon_node->node);
		as.icon_node = NULL;
	}
	if (as.icon_buffer) {
		wlr_buffer_drop(as.icon_buffer);
		as.icon_buffer = NULL;
	}
}

static void autoscroll_icon_show(double ax, double ay) {
	autoscroll_icon_hide();
	if (!server.layers[LyrOverlay])
		return;

	const int32_t logical_size = 32;
	Monitor *m = monitor_at_point(ax, ay);
	float scale = (m && m->wlr_output && m->wlr_output->scale > 0.f)
					  ? m->wlr_output->scale
					  : 1.0f;
	int32_t px = MANGO_MAX(1, (int32_t)lroundf(logical_size * scale));

	cairo_surface_t *surface =
		cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
	if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surface);
		return;
	}

	cairo_t *cr = cairo_create(surface);
	cairo_scale(cr, scale, scale);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	const double cx = logical_size / 2.0;
	const double cy = logical_size / 2.0;

	/* Outer translucent dark circle */
	cairo_arc(cr, cx, cy, 14.0, 0.0, 2.0 * 3.141592653589793);
	cairo_set_source_rgba(cr, 0x1e / 255.0, 0x1e / 255.0, 0x2e / 255.0, 0.86);
	cairo_fill_preserve(cr);
	cairo_set_line_width(cr, 1.5);
	cairo_set_source_rgba(cr, 0xcd / 255.0, 0xd6 / 255.0, 0xf4 / 255.0, 0.85);
	cairo_stroke(cr);

	/* Center dot */
	cairo_arc(cr, cx, cy, 2.2, 0.0, 2.0 * 3.141592653589793);
	cairo_set_source_rgba(cr, 0xcd / 255.0, 0xd6 / 255.0, 0xf4 / 255.0, 0.95);
	cairo_fill(cr);

	/* Up triangle */
	cairo_move_to(cr, cx, cy - 10.5);
	cairo_line_to(cr, cx - 3.5, cy - 6.0);
	cairo_line_to(cr, cx + 3.5, cy - 6.0);
	cairo_close_path(cr);
	cairo_fill(cr);

	/* Down triangle */
	cairo_move_to(cr, cx, cy + 10.5);
	cairo_line_to(cr, cx - 3.5, cy + 6.0);
	cairo_line_to(cr, cx + 3.5, cy + 6.0);
	cairo_close_path(cr);
	cairo_fill(cr);

	/* Left triangle */
	cairo_move_to(cr, cx - 10.5, cy);
	cairo_line_to(cr, cx - 6.0, cy - 3.5);
	cairo_line_to(cr, cx - 6.0, cy + 3.5);
	cairo_close_path(cr);
	cairo_fill(cr);

	/* Right triangle */
	cairo_move_to(cr, cx + 10.5, cy);
	cairo_line_to(cr, cx + 6.0, cy - 3.5);
	cairo_line_to(cr, cx + 6.0, cy + 3.5);
	cairo_close_path(cr);
	cairo_fill(cr);

	cairo_surface_flush(surface);
	cairo_destroy(cr);

	struct autoscroll_cairo_buffer *buf = calloc(1, sizeof(*buf));
	if (!buf) {
		cairo_surface_destroy(surface);
		return;
	}
	wlr_buffer_init(&buf->base, &autoscroll_buffer_impl, px, px);
	buf->surface = surface;

	as.icon_node =
		wlr_scene_buffer_create(server.layers[LyrOverlay], &buf->base);
	if (!as.icon_node) {
		wlr_buffer_drop(&buf->base);
		return;
	}
	as.icon_buffer = &buf->base;
	wlr_scene_buffer_set_dest_size(as.icon_node, logical_size, logical_size);
	wlr_scene_node_set_position(&as.icon_node->node,
								(int32_t)lround(ax) - logical_size / 2,
								(int32_t)lround(ay) - logical_size / 2);
	wlr_scene_node_raise_to_top(&as.icon_node->node);
}

static void handle_target_surface_destroy(struct wl_listener *listener,
										  void *data) {
	autoscroll_stop();
}

static void autoscroll_detach_target(void) {
	if (as.target_surface) {
		wl_list_remove(&as.target_destroy.link);
		as.target_surface = NULL;
	}
}

void autoscroll_stop(void) {
	bool was_active = (as.state == AS_ACTIVE);
	if (as.state == AS_PENDING && as.button_held && !as.shutting_down)
		as.swallow_release_button = BTN_MIDDLE;
	if (as.hold_timer)
		wl_event_source_timer_update(as.hold_timer, 0);
	if (as.tick_timer)
		wl_event_source_timer_update(as.tick_timer, 0);

	autoscroll_detach_target();
	autoscroll_icon_hide();

	as.state = AS_IDLE;
	as.button_held = false;
	as.scrolled_while_held = false;

	if (was_active)
		qs_ipc_notify_autoscroll(false);

	if (was_active && !as.shutting_down && server.seat && server.display &&
		server.cursor) {
		if (!server.cursor_hidden)
			wlr_cursor_set_xcursor(server.cursor, server.cursor_manager,
								   "default");
		mango_seat_pointer_clear_focus(server.seat);
		pointer_process_motion(0, NULL, 0, 0, 0, 0);
	}
}

static void autoscroll_activate(void) {
	if (as.state == AS_ACTIVE || as.shutting_down)
		return;

	if (as.hold_timer)
		wl_event_source_timer_update(as.hold_timer, 0);

	as.state = AS_ACTIVE;
	as.scrolled_while_held = false;
	clock_gettime(CLOCK_MONOTONIC, &as.last_tick);

	autoscroll_detach_target();
	if (server.seat && server.seat->pointer_state.focused_surface) {
		as.target_surface = server.seat->pointer_state.focused_surface;
		as.target_destroy.notify = handle_target_surface_destroy;
		wl_signal_add(&as.target_surface->events.destroy, &as.target_destroy);
	}

	autoscroll_icon_show(as.anchor_x, as.anchor_y);
	if (!server.cursor_hidden && server.cursor && server.cursor_manager)
		wlr_cursor_set_xcursor(server.cursor, server.cursor_manager,
							   "all-scroll");

	if (as.tick_timer)
		wl_event_source_timer_update(as.tick_timer, 16);
	qs_ipc_notify_autoscroll(true);
}

static int autoscroll_hold_timer_cb(void *data) {
	if (as.state == AS_PENDING && as.button_held && !server.session_locked)
		autoscroll_activate();
	return 0;
}

static int autoscroll_tick_cb(void *data) {
	if (as.state != AS_ACTIVE || server.session_locked || as.shutting_down) {
		autoscroll_stop();
		return 0;
	}

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	double delta_ms = (double)(now.tv_sec - as.last_tick.tv_sec) * 1000.0 +
					  (double)(now.tv_nsec - as.last_tick.tv_nsec) / 1000000.0;
	as.last_tick = now;

	AutoscrollStep step = autoscroll_compute_step(
		as.anchor_x, as.anchor_y, server.cursor->x, server.cursor->y,
		config.autoscroll_deadzone, config.autoscroll_speed, delta_ms);

	if (!server.cursor_hidden && server.cursor && server.cursor_manager) {
		const char *shape = "all-scroll";
		if (step.dy != 0.0 && step.dx == 0.0)
			shape = "ns-resize";
		else if (step.dx != 0.0 && step.dy == 0.0)
			shape = "ew-resize";
		wlr_cursor_set_xcursor(server.cursor, server.cursor_manager, shape);
	}

	if (step.active && server.seat) {
		if (as.button_held)
			as.scrolled_while_held = true;
		uint32_t now_msec =
			(uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000);
		if (step.dy != 0.0) {
			mango_seat_pointer_notify_axis(
				server.seat, now_msec, WL_POINTER_AXIS_VERTICAL_SCROLL, step.dy,
				0, WL_POINTER_AXIS_SOURCE_CONTINUOUS,
				WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL);
		}
		if (step.dx != 0.0) {
			mango_seat_pointer_notify_axis(
				server.seat, now_msec, WL_POINTER_AXIS_HORIZONTAL_SCROLL,
				step.dx, 0, WL_POINTER_AXIS_SOURCE_CONTINUOUS,
				WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL);
		}
		mango_seat_pointer_notify_frame(server.seat);
	}

	if (as.tick_timer)
		wl_event_source_timer_update(as.tick_timer, 16);
	return 0;
}

void autoscroll_init(struct wl_event_loop *loop) {
	if (!loop)
		return;
	as.shutting_down = false;
	as.state = AS_IDLE;
	as.hold_timer =
		wl_event_loop_add_timer(loop, autoscroll_hold_timer_cb, NULL);
	as.tick_timer = wl_event_loop_add_timer(loop, autoscroll_tick_cb, NULL);
}

void autoscroll_finish(void) {
	as.shutting_down = true;
	autoscroll_stop();
	if (as.hold_timer) {
		wl_event_source_remove(as.hold_timer);
		as.hold_timer = NULL;
	}
	if (as.tick_timer) {
		wl_event_source_remove(as.tick_timer);
		as.tick_timer = NULL;
	}
}

bool autoscroll_is_active(void) { return as.state == AS_ACTIVE; }

bool autoscroll_is_pending(void) { return as.state == AS_PENDING; }

bool autoscroll_handle_button(struct wlr_pointer_button_event *event) {
	if (!event)
		return false;

	if (as.swallow_release_button &&
		event->state == WL_POINTER_BUTTON_STATE_RELEASED &&
		event->button == as.swallow_release_button) {
		as.swallow_release_button = 0;
		return true;
	}

	if (as.state == AS_ACTIVE) {
		if (event->state == WL_POINTER_BUTTON_STATE_RELEASED &&
			event->button == BTN_MIDDLE && as.button_held) {
			as.button_held = false;
			if (as.scrolled_while_held)
				autoscroll_stop();
			return true;
		}
		if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
			as.swallow_release_button = event->button;
			autoscroll_stop();
			return true;
		}
		return true;
	}

	if (as.state == AS_PENDING) {
		if (event->state == WL_POINTER_BUTTON_STATE_RELEASED &&
			event->button == BTN_MIDDLE) {
			if (as.hold_timer)
				wl_event_source_timer_update(as.hold_timer, 0);
			as.state = AS_IDLE;
			as.button_held = false;
			/* Replay normal middle-click (paste / close tab). */
			mango_seat_pointer_notify_button(server.seat, as.press_time_msec,
											 BTN_MIDDLE,
											 WL_POINTER_BUTTON_STATE_PRESSED);
			mango_seat_pointer_notify_frame(server.seat);
			mango_seat_pointer_notify_button(server.seat, event->time_msec,
											 BTN_MIDDLE,
											 WL_POINTER_BUTTON_STATE_RELEASED);
			mango_seat_pointer_notify_frame(server.seat);
			return true;
		}
		if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
			autoscroll_stop();
			return false;
		}
		return false;
	}

	if (config.autoscroll_mode != AUTOSCROLL_WHEEL)
		return false;
	if (event->button != BTN_MIDDLE ||
		event->state != WL_POINTER_BUTTON_STATE_PRESSED)
		return false;
	if (server.session_locked || server.cursor_mode != CurNormal ||
		server.grab_client)
		return false;
	if (CLEANMASK(keyboard_hard_modifiers()) != 0)
		return false;
	if (switcher_is_active())
		return false;

	Monitor *m = monitor_at_point(server.cursor->x, server.cursor->y);
	if (!m || m->isoverview || workspace_overview_is_active_on(m))
		return false;
	if (!server.seat || !server.seat->pointer_state.focused_surface)
		return false;

	as.anchor_x = server.cursor->x;
	as.anchor_y = server.cursor->y;
	as.press_time_msec = event->time_msec;
	as.button_held = true;
	as.scrolled_while_held = false;

	if (config.autoscroll_threshold_ms <= 0) {
		autoscroll_activate();
	} else {
		as.state = AS_PENDING;
		if (as.hold_timer)
			wl_event_source_timer_update(as.hold_timer,
										 config.autoscroll_threshold_ms);
	}
	return true;
}

bool autoscroll_handle_motion(double cur_x, double cur_y) {
	if (as.state == AS_PENDING) {
		if (hypot(cur_x - as.anchor_x, cur_y - as.anchor_y) >= 6.0) {
			autoscroll_activate();
			return true;
		}
		return false;
	}
	return as.state == AS_ACTIVE;
}

bool autoscroll_handle_key_escape(void) {
	if (as.state == AS_IDLE)
		return false;
	autoscroll_stop();
	return true;
}
