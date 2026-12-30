#ifndef __MANGO_DRAW_TITLEBAR_H__
#define __MANGO_DRAW_TITLEBAR_H__ 1

#include "mango/common/types.h"
#include <scenefx/types/fx/clipped_region.h>
#include <stdbool.h>
#include <stdint.h>

typedef enum TitlebarButton {
	TITLEBAR_BTN_NONE = 0,
	TITLEBAR_BTN_MINIMIZE,
	TITLEBAR_BTN_MAXIMIZE,
	TITLEBAR_BTN_CLOSE,
} TitlebarButton;

struct MangoTitlebar {
	Client *client;
	struct wlr_scene_tree *scene;
	struct wlr_scene_buffer *scene_buffer;
	struct wlr_buffer *buffer;
	int32_t width;
	int32_t height;
	float scale;
	bool focused;
	bool maximized;
	TitlebarButton hovered_btn;
	char *cached_title;
	bool dirty;
};

TitlebarButton titlebar_button_at(int32_t width, int32_t height, double lx,
								  double ly);
MangoTitlebar *titlebar_create(Client *c, struct wlr_scene_tree *parent);
void titlebar_destroy(MangoTitlebar *tb);
void titlebar_set_hover(MangoTitlebar *tb, TitlebarButton btn);
void titlebar_set_focus(MangoTitlebar *tb, bool focused);
void titlebar_set_maximized(MangoTitlebar *tb, bool maximized);
void titlebar_mark_dirty(MangoTitlebar *tb);
void titlebar_render(MangoTitlebar *tb, int32_t width, int32_t height,
					 float scale, const char *title,
					 struct fx_corner_radii corners);
bool titlebar_hit_test(Client *c, double lx, double ly, double *local_x,
					   double *local_y);

#endif
