#ifndef __MANGO_IPC_QS_IPC_H__
#define __MANGO_IPC_QS_IPC_H__ 1

#include <stdbool.h>

struct wl_event_loop;

void qs_ipc_init(struct wl_event_loop *loop);
void qs_ipc_cleanup(void);
void qs_ipc_reapply(void);
void qs_ipc_on_status_change(void);
void qs_ipc_notify_autoscroll(bool active);

#endif
