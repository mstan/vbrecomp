#ifndef VB_CRASH_TRACE_H
#define VB_CRASH_TRACE_H
#include <stdint.h>
struct CPUState;
#ifdef __cplusplus
extern "C" {
#endif
/* Guest-thread fatal reports. Ring storage follows the build's single debug
 * property; PLAYER reports contain only the reason and execution counters. */
void vb_crash_trace_bind_cpu(const struct CPUState* cpu);
void vb_crash_trace_configure(const char* settings_path);
void vb_crash_trace_failure(const char* reason,uint32_t pc,uint32_t address);
const char* vb_crash_trace_path(void);
int vb_crash_trace_write_json(const char* path); /* NULL uses the settings folder. */
void vb_crash_trace_dump_json(const char* path);
#ifdef __cplusplus
}
#endif
#endif
