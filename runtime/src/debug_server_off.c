/*
 * debug_server_off.c - the runtime's debug-server entry points for builds
 * without the TCP listener (VBRECOMP_DEBUG_TOOLS=OFF, the production build).
 *
 * Compiled instead of debug_server.c (and the opt-in cpuhook.c). It opens no
 * socket: vb_debug_server_start() returns 0 without listening, polling never
 * requests a quit, and the session is never paused from outside. Debug rings
 * are selected separately by VBRECOMP_DEBUG_RINGS: development/debug builds
 * retain them, while player builds omit both rings and the TCP listener.
 *
 * Signatures mirror debug_server.h exactly.
 */
#include "debug_server.h"
#include "cpu_state.h"
#include <stddef.h>
#include <stdint.h>
void vb_debug_server_set_host_capture(VbDebugHostCapture capture, void* context) {
    (void)capture; (void)context;
}
void vb_debug_server_set_host_input(VbDebugHostInput input,void* context) {(void)input;(void)context;}
void vb_debug_server_set_host_audio(VbDebugHostAudio audio) { (void)audio; }

int  vb_debug_server_start(int port, CPUState* cpu) { (void)port; (void)cpu; return 0; }
void vb_debug_server_stop(void) {}
int  vb_debug_server_poll(void) { return 0; }  /* 0 = keep running, never quits via TCP */
int vb_debug_server_is_paused(void) { return 0; }
int vb_debug_server_input_override(void) { return 0; }
void vb_debug_server_set_paused(int paused) { (void)paused; }
