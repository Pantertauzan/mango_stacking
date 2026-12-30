#ifndef __MANAGE_DRAG_DROP_H__
#define __MANAGE_DRAG_DROP_H__ 1

#include "mango/common/types.h"
#include "mango/manage/client.h"
#include <stdbool.h>
#include <wlr/util/box.h>

bool client_drag_card_begin(Client *c, const struct wlr_box *geometry);
void client_drag_card_update(Client *c, const struct wlr_box *geometry);
bool client_drag_card_finish(Client *c);
void client_drag_card_cancel(Client *c);
bool client_drag_card_active(const Client *c);

/* Keep the live card synchronized with rendering/animation updates. */
void client_drag_card_layout(Client *c);

bool client_drag_begin(Client *c, double x, double y);
void client_drag_prepare_move(Client *c);
void client_drag_restore_state(Client *c);
void client_drag_motion(Client *c, double x, double y, bool wsov_drop_target);
void client_drag_motion_wsov(double x, double y);
bool client_drag_finish_on_group(Client *c, double x, double y);
void client_drag_update_wsov_drop_area(Client *c, double x, double y);
void client_drag_cancel_wsov_handoff(Client *c);

Client *client_drag_find_closest_tiled(Client *c);
void client_drag_place_tile(Client *c);
void client_drag_place_tile_on(Client *c, Client *target);

EdgeSnapZone edge_snap_detect_zone(struct wlr_box work_area, double x,
								   double y, int32_t threshold);
struct wlr_box edge_snap_target_box(struct wlr_box work_area,
									EdgeSnapZone zone);
EdgeSnapZone edge_snap_next_zone(EdgeSnapZone cur, int32_t dir,
								 bool *want_minimize,
								 bool *want_cross_monitor);
struct wlr_box edge_snap_unsnap_box(struct wlr_box work_area, double x,
									double y, int32_t width, int32_t height);
void edge_snap_preview_update(Client *c, double x, double y,
							  bool wsov_drop_target);
void edge_snap_preview_hide(void);

#endif
