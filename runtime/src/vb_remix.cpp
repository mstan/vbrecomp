/* vb_remix.cpp - optional Visual Remix presentation adapter.
 *
 * Hard rules enforced here:
 *   - No dlopen / LoadLibrary, no plugin search path, no environment variable.
 *   - Activated strictly by an enabled data-only mod package through the mod
 *     runtime (vb_remix_mod.cpp).
 *   - Presentation only, read-only inputs. Nothing here reads or writes guest
 *     memory, advances a device, or is serialized. This file sees only the
 *     finished eye pictures the host was about to join and upload, and the
 *     depth vb_remix_depth.cpp worked out for them.
 *   - With no remix package enabled: no probe, no log line, no allocation,
 *     and process_eyes() is never reached past one check.
 *
 * The messages below are player-facing host status lines, like the ones
 * main.cpp prints for the window and the audio device. They are printed only
 * while a remix package is enabled, at most once per event. */
#include "vb_remix.h"

#include "recomp_remix_api.h"

#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

static_assert(RECOMP_REMIX_API_VERSION_MAJOR == 1u && RECOMP_REMIX_API_VERSION_MINOR == 0u,
              "vb_remix.cpp requires recomp-remix-api v1.0.x");

namespace vb_remix {
namespace {

constexpr char kLossNotice[] = "Visual Remix disabled after GPU device loss.";

struct State {
    bool live = false; /* true while both eyes have a context */
    RrmxContext* ctx[kEyes]{};
    std::vector<std::uint32_t> frame[kEyes]; /* the copy a core may change in place */
    std::vector<float> flat;                 /* zeros, for a picture without depth */
    std::vector<std::uint32_t> output;       /* left picture, then right picture */
};

State& state() {
    static State value;
    return value;
}

/* Contexts first, then the host buffers they may still borrow. */
void release(State& s) {
    s.live = false;
    for (RrmxContext*& ctx : s.ctx) {
        if (ctx) rrmx_api_destroy(ctx);
        ctx = nullptr;
    }
    for (std::vector<std::uint32_t>& frame : s.frame) std::vector<std::uint32_t>().swap(frame);
    std::vector<float>().swap(s.flat);
    std::vector<std::uint32_t>().swap(s.output);
}

bool valid_size(int width, int height) {
    return width > 0 && height > 0 && width <= RECOMP_REMIX_MAX_OUTPUT_DIM &&
           height <= RECOMP_REMIX_MAX_OUTPUT_DIM;
}

/* Run one eye through its context. On success `pixels` points at the result
 * (the changed frame copy or the core's own output) of *width x *height. */
bool remix_eye(State& s, int eye, const Picture& source, const std::uint32_t** pixels,
               int* width, int* height) {
    RrmxContext* ctx = s.ctx[eye];
    if (!ctx) return false;
    const std::size_t count = std::size_t(source.width) * std::size_t(source.height);
    std::vector<std::uint32_t>& frame = s.frame[eye];
    frame.resize(count);
    for (std::size_t i = 0; i < count; ++i) frame[i] = 0xff000000u | source.pixels[i];
    if (!source.depth && s.flat.size() < count) s.flat.resize(count, 0.0f);
    RrmxFrame3D scene{};
    scene.width = source.width;
    scene.height = source.height;
    scene.depth_01 = source.depth ? source.depth : s.flat.data();
    scene.depth_stride_floats = std::size_t(source.width);
    scene.hud_mask_argb = source.unlit;
    /* Every frame, so the core never keeps the depth of an older picture. */
    rrmx_api_submit_frame_3d(ctx, &scene);
    if (!rrmx_api_on_frame_argb(ctx, frame.data(), std::size_t(source.width), source.width,
                                source.height)) {
        if (std::strcmp(rrmx_api_active_backend_name(ctx), "none") == 0) {
            /* The GPU went away. Both eyes go back to the ordinary picture. */
            release(s);
            std::fprintf(stderr, "[vb_remix] %s Running normally.\n", kLossNotice);
        }
        return false;
    }
    const std::uint32_t* out = nullptr;
    int w = 0, h = 0;
    if (!rrmx_api_get_output_frame_argb(ctx, &out, &w, &h, nullptr) || !out || !valid_size(w, h)) {
        /* The core changed the base frame in place. */
        out = frame.data();
        w = source.width;
        h = source.height;
    }
    *pixels = out;
    *width = w;
    *height = h;
    return true;
}

}  // namespace

int activate_package(const char* game_id, const char* display_name,
                     const char* package_root, char* error, std::size_t error_cap) {
    State& s = state();
    release(s);
    if (error && error_cap) error[0] = '\0';
    if (!package_root || !*package_root) {
        if (error && error_cap) std::snprintf(error, error_cap, "missing remix package root");
        return RRMX_STATUS_INVALID_ARGUMENT;
    }
    RrmxCreateDesc desc{};
    desc.api_version = RECOMP_REMIX_API_VERSION;
    /* Each eye is a picture with a stereo depth per pixel, see docs/VISUAL_REMIX.md. */
    desc.mode = RECOMP_REMIX_MODE_3D;
    desc.preferred_backend = RRMX_BACKEND_AUTO;
    desc.engine = "vbrecomp";
    desc.platform = "vb";
    desc.game_id = game_id ? game_id : "";
    desc.display_name = (display_name && *display_name) ? display_name : desc.game_id;
    desc.package_root = package_root;
    desc.entry_file = "remix.json";

    for (int eye = 0; eye < kEyes; ++eye) {
        char local[256] = {0};
        RrmxContext* ctx = nullptr;
        const RrmxStatus status = rrmx_api_create(&desc, &ctx, local, sizeof(local));
        if (status == RRMX_STATUS_OK && ctx) {
            s.ctx[eye] = ctx;
            continue;
        }
        if (ctx) rrmx_api_destroy(ctx);
        /* One eye without a remix is not a remix: drop the other one too. */
        release(s);
        const char* message = local[0] ? local : rrmx_api_status_message(status);
        if (error && error_cap) std::snprintf(error, error_cap, "%s", message);
        /* Reached only with a remix package enabled. One line for the package. */
        if (status == RRMX_STATUS_PLATFORM_UNSUPPORTED || status == RRMX_STATUS_CORE_ABSENT)
            std::fprintf(stderr, "[vb_remix] %s Running normally.\n", message);
        else
            std::fprintf(stderr, "[vb_remix] package disabled: %s\n", message);
        return status == RRMX_STATUS_OK ? int(RRMX_STATUS_INVALID_ARGUMENT) : int(status);
    }
    s.live = true;
    return RRMX_STATUS_OK;
}

bool active() noexcept {
    return state().live;
}

std::uint32_t* process_eyes(const Picture* source, int eyes, int* out_width, int* out_height) {
    State& s = state();
    if (!s.live) return nullptr;
    if (!source || eyes < 1 || eyes > kEyes || !out_width || !out_height) return nullptr;
    for (int eye = 0; eye < eyes; ++eye)
        if (!source[eye].pixels || !valid_size(source[eye].width, source[eye].height)) return nullptr;
    int width = 0, height = 0;
    std::size_t count = 0;
    for (int eye = 0; eye < eyes; ++eye) {
        const std::uint32_t* pixels = nullptr;
        int w = 0, h = 0;
        if (!remix_eye(s, eye, source[eye], &pixels, &w, &h)) return nullptr;
        if (eye == 0) {
            width = w;
            height = h;
            count = std::size_t(w) * std::size_t(h);
            if (count > std::numeric_limits<std::size_t>::max() / (kEyes * sizeof(std::uint32_t)))
                return nullptr;
            s.output.resize(count * std::size_t(eyes));
        } else if (w != width || h != height) {
            /* The eyes must stay a matching pair. */
            return nullptr;
        }
        /* The host may blend by alpha, so the result stays opaque. */
        std::uint32_t* out = s.output.data() + count * std::size_t(eye);
        for (std::size_t i = 0; i < count; ++i) out[i] = 0xff000000u | pixels[i];
    }
    *out_width = width;
    *out_height = height;
    return s.output.data();
}

const char* format_build_version(const char* base, char* out, std::size_t cap) {
    RrmxBuildInfo info{};
    rrmx_api_get_build_info(&info);
    if (!info.core_present || !info.version_tag || !info.version_tag[0] || !out || cap == 0)
        return base;
    std::snprintf(out, cap, "%s+%s", (base && *base) ? base : "dev", info.version_tag);
    return out;
}

void shutdown() {
    State& s = state();
    /* Contexts and buffers exist only while `live` is set. */
    if (!s.live) return;
    release(s);
}

}  // namespace vb_remix
