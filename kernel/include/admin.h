#ifndef KERNOS_ADMIN_H
#define KERNOS_ADMIN_H

#include <stdint.h>

int admin_configure (int rotate);
int admin_capture_key (unsigned key);
int admin_attention_key (unsigned code,
                         unsigned modifiers,
                         unsigned flags);
int admin_capturing (void);
void admin_reset_input (void);
int64_t admin_submit (uint64_t requester,
                      unsigned action,
                      uint64_t target);
int admin_cancel (uint64_t requester, uint64_t request);
void admin_poll (void);
void admin_requester_exit (uint64_t requester);

#endif
