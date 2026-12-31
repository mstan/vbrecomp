/* vb_remix_depth.cpp - stereo depth of the displayed eye pictures.
 *
 * The Virtual Boy has no depth buffer, but every world, background row and
 * object carries the distance between its left and its right eye position.
 * viewport.c can already replay the displayed frame from the inputs the VIP
 * drew it with; here that replay also reports the distance of every pixel.
 *
 * The replay is only believed when its levels equal the displayed framebuffer
 * pixel for pixel. A frame the program painted itself, a frame from before the
 * inputs were captured and a frame with one distance everywhere stay flat. */
#include "vb_remix.h"

#include "renderer.h"
#include "viewport.h"
#include "vip.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace vb_remix {
namespace {

struct Replay {
    bool tracking = false;
    std::vector<std::uint32_t> argb;
    std::vector<std::uint8_t> levels, shown;
    std::vector<std::uint16_t> worlds;
    std::vector<VbSourceTexel> sources;
    std::vector<std::int16_t> parallax;
    std::vector<float> depth[kEyes];
    std::vector<std::uint32_t> unlit[kEyes];
};

Replay& replay() {
    static Replay value;
    return value;
}

/* Level 0 of the framebuffer lights no LED. That is a fact of the picture
 * shown, whoever drew it and whatever color a mod gives the other levels. */
const std::uint32_t* unlit_pixels(std::vector<std::uint32_t>& unlit,
                                  const std::vector<std::uint8_t>& levels, std::size_t count) {
    unlit.resize(count);
    for (std::size_t i = 0; i < count; ++i) unlit[i] = levels[i] ? 0u : 0xffffffffu;
    return unlit.data();
}

/* A core may filter depth over a pixel's neighbors. The backdrop next to a
 * drawn pixel takes the nearest depth it touches, so the far plane does not
 * leak into the edge of the art. It is unlit, so its own depth never shows. */
void extend_edges(std::vector<float>& depth, const std::vector<std::uint16_t>& worlds, int width) {
    for (int y = 0; y < VB_RENDER_HEIGHT; ++y) {
        const int y0 = std::max(y - 1, 0), y1 = std::min(y + 1, VB_RENDER_HEIGHT - 1);
        for (int x = 0; x < width; ++x) {
            float& own = depth[std::size_t(y) * width + x];
            if (worlds[std::size_t(y) * width + x]) continue;
            const int x0 = std::max(x - 1, 0), x1 = std::min(x + 1, width - 1);
            for (int ny = y0; ny <= y1; ++ny)
                for (int nx = x0; nx <= x1; ++nx) {
                    const std::size_t at = std::size_t(ny) * width + nx;
                    if (worlds[at]) own = std::min(own, depth[at]);
                }
        }
    }
}

/* One eye. Widens [low, high] by the distances found; false = not reliable. */
bool replay_eye(Replay& r, int eye, int width, Picture& picture, int* low, int* high) {
    const std::size_t count = std::size_t(width) * VB_RENDER_HEIGHT;
    const int slot = vb_vip_display_fb() & 1;
    const bool native = width == VB_RENDER_WIDTH;
    if (native) {
        vb_vip_copy_levels(eye, r.shown.data());
        picture.unlit = unlit_pixels(r.unlit[eye], r.shown, count);
    }
    if (!vb_viewport_render_parallax(slot, eye, width, r.argb.data(), r.levels.data(),
                                     r.worlds.data(), r.sources.data(), r.parallax.data()))
        return false;
    /* A wider picture is this same replay, so only the native one can differ. */
    if (native && std::memcmp(r.shown.data(), r.levels.data(), count) != 0) return false;
    if (!native) picture.unlit = unlit_pixels(r.unlit[eye], r.levels, count);
    std::vector<float>& depth = r.depth[eye];
    depth.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (!r.worlds[i]) {
            depth[i] = 1.0f;
            continue;
        }
        const int parallax = r.parallax[i];
        if (parallax == VB_VIEWPORT_PARALLAX_UNKNOWN) return false;
        *low = std::min(*low, parallax);
        *high = std::max(*high, parallax);
        depth[i] = parallax_depth(parallax);
    }
    extend_edges(depth, r.worlds, width);
    return true;
}

}  // namespace

float parallax_depth(int parallax) {
    const float distance = std::clamp(float(parallax) / float(kParallaxRange), -1.0f, 1.0f);
    return kScreenDepth + distance * (distance < 0.0f ? kScreenDepth : 1.0f - kScreenDepth);
}

bool describe_depth(Picture* eyes, int count) {
    if (!eyes || count < 1 || count > kEyes) return false;
    Replay& r = replay();
    for (int eye = 0; eye < count; ++eye) {
        eyes[eye].depth = nullptr;
        eyes[eye].unlit = nullptr;
    }
    if (!r.tracking) {
        /* The rows of the frame on screen were not captured: start now. */
        vb_viewport_parallax_track(1);
        r.tracking = true;
    }
    const int width = eyes[0].width;
    if (width < VB_RENDER_WIDTH || width > VB_VIEWPORT_MAX_WIDTH) return false;
    for (int eye = 0; eye < count; ++eye)
        if (eyes[eye].width != width || eyes[eye].height != VB_RENDER_HEIGHT) return false;
    const std::size_t pixels = std::size_t(width) * VB_RENDER_HEIGHT;
    r.argb.resize(pixels);
    r.levels.resize(pixels);
    r.shown.resize(VB_RENDER_PIXELS);
    r.worlds.resize(pixels);
    r.sources.resize(pixels);
    r.parallax.resize(pixels);
    int low = VB_RENDER_WIDTH * 4, high = -low;
    bool reliable = true;
    for (int eye = 0; eye < count; ++eye)
        if (!replay_eye(r, eye, width, eyes[eye], &low, &high)) reliable = false;
    /* One distance everywhere, or nothing drawn at all: a flat picture. */
    if (!reliable || low >= high) return false;
    for (int eye = 0; eye < count; ++eye) eyes[eye].depth = r.depth[eye].data();
    return true;
}

void stop_depth() {
    Replay& r = replay();
    if (!r.tracking) return;
    /* Rows still owed to the framebuffer borrow the captured inputs. */
    (void)vb_vip_shadow();
    vb_viewport_parallax_track(0);
    r = Replay{};
}

}  // namespace vb_remix
