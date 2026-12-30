#ifndef __MANAGE_WINPOS_H__
#define __MANAGE_WINPOS_H__ 1

#include "mango/common/types.h"
#include <stdbool.h>
#include <stdint.h>
#include <wlr/util/box.h>

void winpos_load(void);
void winpos_record(const Client *c, bool flush);
bool winpos_restore(Client *c, Monitor **mon_ptr, bool rule_set_mon,
					bool rule_set_pos, bool rule_set_size,
					uint32_t target_tags);
void winpos_save_all_and_cleanup(void);

struct wlr_box winpos_clamp_box(struct wlr_box work_area, struct wlr_box saved);

#endif
