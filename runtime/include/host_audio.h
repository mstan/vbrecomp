/* host_audio.h - host audio delivery for the Virtual Boy runtime.
 *
 * Console synthesis stays in the engine: vsu.c runs the six VSU channels in
 * the 5 MHz device domain and its Blip_Buffer stage band-limits them into
 * native 44.1 kHz stereo S16 PCM, the stream the Beetle oracle comparison and
 * the always-on VSU ring observe. This module only delivers that native PCM to
 * the host: the shared recomp-audio-core bridge owns device-rate resampling,
 * the bounded ring, drift control, the startup gate and bounded stall
 * concealment. The SDL callback reads only the bridge; the VSU ring cursor is
 * guest-thread state.
 *
 * Threading: every function except the device callback runs on the guest
 * (main) thread. Bridge access is serialized with the SDL device lock. */
#ifndef VB_HOST_AUDIO_H
#define VB_HOST_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VbHostAudioStats {
    int open;              /* 1 when a device and bridge are active */
    int source_hz;         /* native VSU PCM rate */
    int device_hz;         /* rate the device opened at */
    int device_frames;     /* device callback size */
    double fill_ms;        /* bridge fill at observation */
    double correction;     /* applied resample-ratio correction (signed) */
    uint64_t pushed_frames, pulled_frames;
    uint64_t underrun_events, overflow_drops;
    uint64_t stretch_events, stretch_frames;
    uint64_t skipped_frames; /* native PCM intentionally not delivered (turbo, muted, disabled) */
    uint64_t recoveries;     /* restarts after a stall drained the bridge */
} VbHostAudioStats;

/* Opens the default SDL output device (the audio subsystem must already be
 * initialized) and a recomp-audio-core bridge from 44.1 kHz to the device's
 * rate. `enabled` selects whether playback starts unpaused. Returns 0 with
 * an error string on failure; the caller decides whether that is fatal. */
int vb_host_audio_open(int enabled, int volume);
const char* vb_host_audio_error(void);
/* Stops the callback, then destroys the bridge. Safe when not open. */
void vb_host_audio_close(void);
const char* vb_host_audio_driver(void);

/* Settings-menu controls. Re-enabling restarts the bridge so stale audio is
 * never replayed. */
void vb_host_audio_set_enabled(int enabled);
void vb_host_audio_set_volume(int volume);
/* Modal host UI (state browser/rewind): silence output and discard buffered
 * audio while set; delivery resumes with a fresh startup gate when cleared. */
void vb_host_audio_set_muted(int muted);

/* Once per presented guest frame: move newly synthesized VSU PCM into the
 * bridge. With `deliver` zero (turbo, fast-forward) the PCM is discarded
 * instead, so real-time playback never inherits a turbo backlog. A stall
 * that drained the bridge (pause, menu, netplay admission) restarts it here
 * behind a full startup cushion. Counters survive these restarts. */
void vb_host_audio_feed(int deliver);

/* Device-lock pair for guest-thread state transitions (savestate binding). */
void vb_host_audio_lock(void* unused);
void vb_host_audio_unlock(void* unused);

void vb_host_audio_stats(VbHostAudioStats* out);
/* Compact single-line JSON object (no newline) for the TCP developer
 * interface and the exit report. Returns the formatted length. */
int vb_host_audio_stats_json(char* out, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
