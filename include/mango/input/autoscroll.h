#ifndef __MANGO_INPUT_AUTOSCROLL_H__
#define __MANGO_INPUT_AUTOSCROLL_H__ 1

#include <stdbool.h>
#include <stdint.h>

struct wl_event_loop;
struct wlr_pointer_button_event;

typedef struct AutoscrollStep {
	double dx;
	double dy;
	bool active;
} AutoscrollStep;

AutoscrollStep autoscroll_compute_step(double anchor_x, double anchor_y,
									   double cur_x, double cur_y,
									   int32_t deadzone, double speed,
									   double delta_ms);

void autoscroll_init(struct wl_event_loop *loop);
void autoscroll_finish(void);
bool autoscroll_is_active(void);
bool autoscroll_is_pending(void);
void autoscroll_stop(void);
bool autoscroll_handle_button(struct wlr_pointer_button_event *event);
bool autoscroll_handle_motion(double cur_x, double cur_y);
bool autoscroll_handle_key_escape(void);

#endif
