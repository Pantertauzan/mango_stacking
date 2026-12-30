#include "mango/draw/titlebar.h"
#include "mango/common/scene_node.h"
#include "mango/common/server.h"
#include "mango/common/util.h"
#include "mango/config/parse.h"
#include "mango/manage/client.h"
#include <cairo.h>
#include <drm_fourcc.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <scenefx/types/wlr_scene.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_buffer.h>

struct titlebar_cairo_buffer {
	struct wlr_buffer base;
	cairo_surface_t *surface;
};

static void titlebar_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct titlebar_cairo_buffer *buf =
		wl_container_of(wlr_buffer, buf, base);
	if (buf->surface)
		cairo_surface_destroy(buf->surface);
	free(buf);
}

static bool titlebar_buffer_begin_data_ptr_access(struct wlr_buffer *wlr_buffer,
												  uint32_t flags, void **data,
												  uint32_t *format,
												  size_t *stride) {
	if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE)
		return false;

	struct titlebar_cairo_buffer *buf =
		wl_container_of(wlr_buffer, buf, base);
	if (!buf->surface)
		return false;

	*data = cairo_image_surface_get_data(buf->surface);
	*format = DRM_FORMAT_ARGB8888;
	*stride = cairo_image_surface_get_stride(buf->surface);
	return true;
}

static void titlebar_buffer_end_data_ptr_access(struct wlr_buffer *wlr_buffer) {
}

static const struct wlr_buffer_impl titlebar_buffer_impl = {
	.destroy = titlebar_buffer_destroy,
	.begin_data_ptr_access = titlebar_buffer_begin_data_ptr_access,
	.end_data_ptr_access = titlebar_buffer_end_data_ptr_access,
};

static int32_t titlebar_button_width(int32_t width, int32_t height) {
	int32_t btn_w = MANGO_MAX(36, height);
	if (width < 3 * btn_w)
		btn_w = width / 3;
	return btn_w;
}

TitlebarButton titlebar_button_at(int32_t width, int32_t height, double lx,
								  double ly) {
	if (width <= 0 || height <= 0 || lx < 0 || lx >= width || ly < 0 ||
		ly >= height)
		return TITLEBAR_BTN_NONE;

	int32_t btn_w = titlebar_button_width(width, height);
	if (btn_w <= 0)
		return TITLEBAR_BTN_NONE;

	if (lx >= width - btn_w)
		return TITLEBAR_BTN_CLOSE;
	if (lx >= width - 2 * btn_w)
		return TITLEBAR_BTN_MAXIMIZE;
	if (lx >= width - 3 * btn_w)
		return TITLEBAR_BTN_MINIMIZE;
	return TITLEBAR_BTN_NONE;
}

MangoTitlebar *titlebar_create(Client *c, struct wlr_scene_tree *parent) {
	if (!c || !parent)
		return NULL;

	MangoTitlebar *tb = calloc(1, sizeof(*tb));
	if (!tb)
		return NULL;

	tb->client = c;
	tb->scene = wlr_scene_tree_create(parent);
	if (!tb->scene) {
		free(tb);
		return NULL;
	}

	tb->scene_buffer = wlr_scene_buffer_create(tb->scene, NULL);
	if (!tb->scene_buffer) {
		wlr_scene_node_destroy(&tb->scene->node);
		free(tb);
		return NULL;
	}

	mango_scene_node_set(&tb->scene->node, TitleBar, tb);
	wlr_scene_node_set_enabled(&tb->scene->node, false);
	tb->dirty = true;
	tb->scale = 1.0f;
	return tb;
}

void titlebar_destroy(MangoTitlebar *tb) {
	if (!tb)
		return;

	if (server.titlebar_hover == tb)
		server.titlebar_hover = NULL;
	if (server.titlebar_last_click_client == tb->client)
		server.titlebar_last_click_client = NULL;

	if (tb->buffer) {
		wlr_buffer_drop(tb->buffer);
		tb->buffer = NULL;
	}
	if (tb->scene) {
		wlr_scene_node_destroy(&tb->scene->node);
		tb->scene = NULL;
	}
	free(tb->cached_title);
	tb->cached_title = NULL;
	free(tb);
}

void titlebar_set_hover(MangoTitlebar *tb, TitlebarButton btn) {
	if (!tb || tb->hovered_btn == btn)
		return;
	tb->hovered_btn = btn;
	tb->dirty = true;
	if (tb->scene && tb->scene->node.enabled && tb->width > 0 &&
		tb->height > 0 && tb->client) {
		titlebar_render(tb, tb->width, tb->height, tb->scale,
						client_get_title(tb->client),
						tb->scene_buffer->corners);
	}
}

void titlebar_set_focus(MangoTitlebar *tb, bool focused) {
	if (!tb || tb->focused == focused)
		return;
	tb->focused = focused;
	tb->dirty = true;
	if (tb->scene && tb->scene->node.enabled && tb->width > 0 &&
		tb->height > 0 && tb->client) {
		titlebar_render(tb, tb->width, tb->height, tb->scale,
						client_get_title(tb->client),
						tb->scene_buffer->corners);
	}
}

void titlebar_set_maximized(MangoTitlebar *tb, bool maximized) {
	if (!tb || tb->maximized == maximized)
		return;
	tb->maximized = maximized;
	tb->dirty = true;
	if (tb->scene && tb->scene->node.enabled && tb->width > 0 &&
		tb->height > 0 && tb->client) {
		titlebar_render(tb, tb->width, tb->height, tb->scale,
						client_get_title(tb->client),
						tb->scene_buffer->corners);
	}
}

void titlebar_mark_dirty(MangoTitlebar *tb) {
	if (tb)
		tb->dirty = true;
}

static void draw_button_icon(cairo_t *cr, TitlebarButton btn, double cx,
							 double cy, bool maximized, const float fg[4],
							 bool hovered) {
	cairo_set_line_width(cr, 1.3);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);

	if (btn == TITLEBAR_BTN_CLOSE && hovered)
		cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
	else
		cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], fg[3]);

	switch (btn) {
	case TITLEBAR_BTN_MINIMIZE:
		cairo_move_to(cr, cx - 5.0, cy + 0.5);
		cairo_line_to(cr, cx + 5.0, cy + 0.5);
		cairo_stroke(cr);
		break;
	case TITLEBAR_BTN_MAXIMIZE:
		if (maximized) {
			/* Overlapping restore squares */
			cairo_rectangle(cr, cx - 2.0, cy - 5.0, 7.0, 7.0);
			cairo_stroke(cr);
			cairo_move_to(cr, cx - 5.0, cy - 2.0);
			cairo_line_to(cr, cx + 2.0, cy - 2.0);
			cairo_line_to(cr, cx + 2.0, cy + 5.0);
			cairo_line_to(cr, cx - 5.0, cy + 5.0);
			cairo_close_path(cr);
			cairo_stroke(cr);
		} else {
			cairo_rectangle(cr, cx - 5.0, cy - 5.0, 10.0, 10.0);
			cairo_stroke(cr);
		}
		break;
	case TITLEBAR_BTN_CLOSE:
		cairo_move_to(cr, cx - 5.0, cy - 5.0);
		cairo_line_to(cr, cx + 5.0, cy + 5.0);
		cairo_move_to(cr, cx + 5.0, cy - 5.0);
		cairo_line_to(cr, cx - 5.0, cy + 5.0);
		cairo_stroke(cr);
		break;
	default:
		break;
	}
}

void titlebar_render(MangoTitlebar *tb, int32_t width, int32_t height,
					 float scale, const char *title,
					 struct fx_corner_radii corners) {
	if (!tb || !tb->scene_buffer || width <= 0 || height <= 0)
		return;

	if (scale <= 0.0f)
		scale = 1.0f;
	if (!title)
		title = "";

	bool unchanged = !tb->dirty && tb->buffer && tb->width == width &&
					 tb->height == height && fabsf(tb->scale - scale) < 0.01f &&
					 tb->cached_title && strcmp(tb->cached_title, title) == 0;
	if (unchanged) {
		wlr_scene_buffer_set_dest_size(tb->scene_buffer, width, height);
		wlr_scene_buffer_set_corner_radii(tb->scene_buffer, corners);
		return;
	}

	int32_t pw = MANGO_MAX(1, (int32_t)lroundf(width * scale));
	int32_t ph = MANGO_MAX(1, (int32_t)lroundf(height * scale));
	cairo_surface_t *surface =
		cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
	if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surface);
		return;
	}

	const float *bg =
		tb->focused ? config.titlebar_bg_active : config.titlebar_bg_inactive;
	const float *fg =
		tb->focused ? config.titlebar_fg_active : config.titlebar_fg_inactive;

	cairo_t *cr = cairo_create(surface);
	cairo_scale(cr, scale, scale);

	/* Fill background */
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, bg[0], bg[1], bg[2], bg[3]);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	/* Subtle bottom separator */
	cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], 0.12);
	cairo_rectangle(cr, 0.0, height - 1.0, width, 1.0);
	cairo_fill(cr);

	/* Window buttons (right side): Minimize, Maximize/Restore, Close */
	int32_t btn_w = titlebar_button_width(width, height);
	if (btn_w > 0) {
		const TitlebarButton btns[3] = {
			TITLEBAR_BTN_MINIMIZE,
			TITLEBAR_BTN_MAXIMIZE,
			TITLEBAR_BTN_CLOSE,
		};
		for (int i = 0; i < 3; i++) {
			double bx = width - (3 - i) * btn_w;
			bool hovered = (tb->hovered_btn == btns[i]);
			if (hovered) {
				if (btns[i] == TITLEBAR_BTN_CLOSE)
					cairo_set_source_rgba(cr, 0.91, 0.07, 0.14, 0.92);
				else
					cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.12);
				cairo_rectangle(cr, bx, 0.0, btn_w, height);
				cairo_fill(cr);
			}
			draw_button_icon(cr, btns[i], bx + btn_w / 2.0, height / 2.0,
							 tb->maximized, fg, hovered);
		}
	}

	/* Window title via Pango */
	int32_t avail_w = width - 3 * btn_w - 24;
	if (avail_w > 8 && title[0] != '\0') {
		PangoLayout *layout = pango_cairo_create_layout(cr);
		PangoFontDescription *desc =
			pango_font_description_from_string(config.titlebar_font);
		pango_layout_set_font_description(layout, desc);
		pango_font_description_free(desc);
		pango_layout_set_single_paragraph_mode(layout, TRUE);
		pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
		pango_layout_set_width(layout, avail_w * PANGO_SCALE);
		pango_layout_set_text(layout, title, -1);

		int text_w = 0, text_h = 0;
		pango_layout_get_pixel_size(layout, &text_w, &text_h);
		cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], fg[3]);
		cairo_move_to(cr, 12.0, (height - text_h) / 2.0);
		pango_cairo_show_layout(cr, layout);
		g_object_unref(layout);
	}

	cairo_surface_flush(surface);
	cairo_destroy(cr);

	struct titlebar_cairo_buffer *buf = calloc(1, sizeof(*buf));
	if (!buf) {
		cairo_surface_destroy(surface);
		return;
	}
	wlr_buffer_init(&buf->base, &titlebar_buffer_impl, pw, ph);
	buf->surface = surface;

	wlr_scene_buffer_set_buffer(tb->scene_buffer, &buf->base);
	wlr_scene_buffer_set_dest_size(tb->scene_buffer, width, height);
	wlr_scene_buffer_set_corner_radii(tb->scene_buffer, corners);

	if (tb->buffer)
		wlr_buffer_drop(tb->buffer);
	tb->buffer = &buf->base;

	tb->width = width;
	tb->height = height;
	tb->scale = scale;
	tb->dirty = false;
	free(tb->cached_title);
	tb->cached_title = strdup(title);
}

bool titlebar_hit_test(Client *c, double lx, double ly, double *local_x,
					   double *local_y) {
	if (!c || !c->titlebar || !c->titlebar->scene ||
		!c->titlebar->scene->node.enabled || c->titlebar->width <= 0 ||
		c->titlebar->height <= 0)
		return false;

	int32_t tx = 0, ty = 0;
	wlr_scene_node_coords(&c->titlebar->scene->node, &tx, &ty);
	if (lx < tx || lx >= tx + c->titlebar->width || ly < ty ||
		ly >= ty + c->titlebar->height)
		return false;

	if (local_x)
		*local_x = lx - tx;
	if (local_y)
		*local_y = ly - ty;
	return true;
}
