/* Linux syntax-check stub for Darwin notify.h */
#ifndef STUB_NOTIFY_H
#define STUB_NOTIFY_H
#include <stdint.h>
#define NOTIFY_STATUS_OK 0u
typedef uint32_t notify_status_t; 
extern uint32_t notify_register_file_descriptor(const char *name, int *notify_fd, int flags, int *notify_token);
extern uint32_t notify_get_state(int token, uint64_t *state);
#ifndef JP_TEST_CUSTOM_NOTIFY_SUSPEND
static inline uint32_t notify_suspend(int token) { (void)token; return NOTIFY_STATUS_OK; }
static inline uint32_t notify_resume(int token)  { (void)token; return NOTIFY_STATUS_OK; }
#else
extern uint32_t notify_suspend(int token);
extern uint32_t notify_resume(int token);
#endif
#endif
