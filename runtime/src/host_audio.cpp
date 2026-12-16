/* host_audio.cpp - see host_audio.h.
 *
 * The VSU's Blip_Buffer output is console synthesis (5 MHz channel deltas
 * band-limited to the 44.1 kHz rate the oracle also produces), so it stays in
 * vsu.c. What moved here and into recomp-audio-core is host delivery: the old
 * callback drained the VSU ring at the device's clock and padded silence when
 * it ran dry, which let the two clocks drift and turned every shortfall into a
 * click. The shared bridge resamples to the device rate with a bounded
 * ratio servo and conceals short producer stalls.
 *
 * Profile: RECOMP_AUDIO_GBA. Its concealment is bounded (stretch_limit_ms,
 * 80 ms by default) before fading to silence. The Virtual Boy host pauses the
 * guest often (settings menu, state browser, TCP pause, netplay admission
 * stalls); an unbounded loop profile would repeat the last audio through
 * every such pause. When a stall outlasts that concealment and drains the
 * bridge, the next feed restarts it so playback resumes behind a full
 * startup cushion instead of underrunning until the ratio servo catches up. */
#include "host_audio.h"
#include "savestate.h" /* vb_vsu_discard_playback */
#include "vsu.h"

#include <SDL.h>
#include <recomp_audio.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
SDL_AudioDeviceID device;
recomp_audio* bridge;
int device_hz, device_frames;
bool enabled_state = true, muted_state;
std::atomic<int> volume_state{100};
std::atomic<bool> silent{false};
std::vector<int16_t> staging;
uint64_t skipped, recoveries, seen_underruns;
rab_stats past; // counters of bridge runs before its last reset
std::string error;
// A drained bridge after an exhausted concealment: restart behind a full cushion.
constexpr double kDrainedMs = 12.0;

void callback(void*, Uint8* stream, int bytes) {
    const int frames = bytes / (int)(2 * sizeof(int16_t));
    int16_t* samples = reinterpret_cast<int16_t*>(stream);
    // The device lock is held around this callback, which serializes it with
    // every guest-thread bridge operation (push, reset, observation).
    if (!bridge || silent.load(std::memory_order_relaxed)) {
        std::memset(stream, 0, (size_t)bytes);
        return;
    }
    recomp_audio_pull(bridge, samples, frames);
    const int volume = volume_state.load(std::memory_order_relaxed);
    if (volume < 100) {
        for (int i = 0; i < frames * 2; ++i)
            samples[i] = (int16_t)((int)samples[i] * volume / 100);
    }
}

void accumulate_locked() {
    if (!bridge) return;
    rab_stats now{};
    recomp_audio_stats(bridge, &now);
    past.pushed_frames += now.pushed_frames; past.pulled_frames += now.pulled_frames;
    past.underrun_events += now.underrun_events; past.overflow_drops += now.overflow_drops;
    past.stretch_frames += now.stretch_frames; past.stretch_events += now.stretch_events;
}

void reset_locked() {
    vb_vsu_discard_playback();
    if (!bridge) return;
    accumulate_locked();
    recomp_audio_reset(bridge);
    seen_underruns = 0;
}
}  // namespace

extern "C" {

int vb_host_audio_open(int enabled, int volume) {
    vb_host_audio_close();
    error.clear();
    SDL_AudioSpec want{}, have{};
    want.freq = VSU_OUTPUT_HZ;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = callback;
    // The bridge resamples to whatever rate the device prefers.
    device = SDL_OpenAudioDevice(nullptr, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (!device) { error = SDL_GetError(); return 0; }
    rab_config config;
    rab_config_defaults(&config);
    config.delivery_profile = RECOMP_AUDIO_GBA;
    config.channels = 2;
    config.source_rate = VSU_OUTPUT_HZ;
    config.host_rate = have.freq;
    bridge = recomp_audio_create(&config);
    if (!bridge) {
        SDL_CloseAudioDevice(device); device = 0;
        error = "cannot create the audio bridge for " + std::to_string(VSU_OUTPUT_HZ) +
                " -> " + std::to_string(have.freq) + " Hz";
        return 0;
    }
    device_hz = have.freq; device_frames = have.samples;
    staging.reserve(4096);
    skipped = recoveries = seen_underruns = 0;
    past = rab_stats{};
    volume_state = volume < 0 ? 0 : volume > 100 ? 100 : volume;
    enabled_state = enabled != 0; muted_state = false;
    silent = false;
    vb_vsu_discard_playback();
    SDL_PauseAudioDevice(device, enabled_state ? 0 : 1);
    return 1;
}

const char* vb_host_audio_error(void) { return error.c_str(); }

void vb_host_audio_close(void) {
    if (device) { SDL_PauseAudioDevice(device, 1); SDL_CloseAudioDevice(device); device = 0; }
    // Destroy only after the callback has stopped.
    recomp_audio_destroy(bridge); bridge = nullptr;
    device_hz = device_frames = 0;
}

const char* vb_host_audio_driver(void) {
    const char* name = SDL_GetCurrentAudioDriver();
    return name ? name : "none";
}

void vb_host_audio_set_enabled(int enabled) {
    if (!device) { enabled_state = enabled != 0; return; }
    if ((enabled != 0) == enabled_state) return;
    enabled_state = enabled != 0;
    SDL_LockAudioDevice(device); reset_locked(); SDL_UnlockAudioDevice(device);
    SDL_PauseAudioDevice(device, enabled_state ? 0 : 1);
}

void vb_host_audio_set_volume(int volume) {
    volume_state = volume < 0 ? 0 : volume > 100 ? 100 : volume;
}

void vb_host_audio_set_muted(int muted) {
    if ((muted != 0) == muted_state) return;
    muted_state = muted != 0;
    if (!device) return;
    SDL_LockAudioDevice(device);
    silent = muted_state;
    reset_locked();
    SDL_UnlockAudioDevice(device);
}

void vb_host_audio_feed(int deliver) {
    if (!device || !bridge) return;
    const size_t frames = vb_vsu_pending_frames();
    if (!frames) return;
    if (!deliver || !enabled_state || muted_state) {
        vb_vsu_discard_playback();
        skipped += frames;
        return;
    }
    staging.resize(frames * 2);
    const size_t got = vb_vsu_pull_samples(staging.data(), frames);
    SDL_LockAudioDevice(device);
    rab_stats now{};
    recomp_audio_stats(bridge, &now);
    if (now.underrun_events != seen_underruns) {
        seen_underruns = now.underrun_events;
        if (recomp_audio_fill_ms(bridge) < kDrainedMs) {
            accumulate_locked();
            recomp_audio_reset(bridge);
            seen_underruns = 0;
            ++recoveries;
        }
    }
    recomp_audio_push(bridge, staging.data(), (int)got);
    SDL_UnlockAudioDevice(device);
}

void vb_host_audio_lock(void*) { if (device) SDL_LockAudioDevice(device); }
void vb_host_audio_unlock(void*) { if (device) SDL_UnlockAudioDevice(device); }

void vb_host_audio_stats(VbHostAudioStats* out) {
    if (!out) return;
    *out = VbHostAudioStats{};
    out->source_hz = VSU_OUTPUT_HZ;
    out->skipped_frames = skipped;
    out->recoveries = recoveries;
    if (!device || !bridge) return;
    rab_stats stats{};
    SDL_LockAudioDevice(device);
    recomp_audio_stats(bridge, &stats);
    const double fill = recomp_audio_fill_ms(bridge);
    SDL_UnlockAudioDevice(device);
    out->open = 1;
    out->device_hz = device_hz; out->device_frames = device_frames;
    out->fill_ms = fill; out->correction = stats.last_correction;
    out->pushed_frames = past.pushed_frames + stats.pushed_frames;
    out->pulled_frames = past.pulled_frames + stats.pulled_frames;
    out->underrun_events = past.underrun_events + stats.underrun_events;
    out->overflow_drops = past.overflow_drops + stats.overflow_drops;
    out->stretch_events = past.stretch_events + stats.stretch_events;
    out->stretch_frames = past.stretch_frames + stats.stretch_frames;
}

int vb_host_audio_stats_json(char* out, size_t capacity) {
    VbHostAudioStats s;
    vb_host_audio_stats(&s);
    return std::snprintf(out, capacity,
        "{\"open\":%s,\"core\":\"recomp-audio-core\",\"profile\":\"gba\",\"source_hz\":%d,"
        "\"device_hz\":%d,\"device_frames\":%d,\"fill_ms\":%.3f,\"correction\":%.6f,"
        "\"pushed_frames\":%llu,\"pulled_frames\":%llu,\"underrun_events\":%llu,"
        "\"overflow_drops\":%llu,\"stretch_events\":%llu,\"stretch_frames\":%llu,"
        "\"skipped_frames\":%llu,\"recoveries\":%llu}",
        s.open ? "true" : "false", s.source_hz, s.device_hz, s.device_frames, s.fill_ms,
        s.correction, (unsigned long long)s.pushed_frames, (unsigned long long)s.pulled_frames,
        (unsigned long long)s.underrun_events, (unsigned long long)s.overflow_drops,
        (unsigned long long)s.stretch_events, (unsigned long long)s.stretch_frames,
        (unsigned long long)s.skipped_frames, (unsigned long long)s.recoveries);
}

}  // extern "C"
