#include "stereo.h"
#include "mod_runtime.h"
#include "stub_abort.h"
#include <algorithm>
#include <cstring>

namespace {
int mode = VB_STEREO_SINGLE;
void reset() { mode = VB_STEREO_SINGLE; }
void activate_anaglyph() { mode = VB_STEREO_ANAGLYPH; }
void activate() {
    char selected[32]{};
    if (!vb_mod_option("mode", selected, sizeof(selected)))
        vb_stub_abort_simple("Display mode unavailable", 0);
    if (!std::strcmp(selected, "single")) mode = VB_STEREO_SINGLE;
    else if (!std::strcmp(selected, "stacked")) mode = VB_STEREO_STACKED;
    else if (!std::strcmp(selected, "anaglyph")) mode = VB_STEREO_ANAGLYPH;
    else if (!std::strcmp(selected, "side-by-side")) mode = VB_STEREO_SIDE_BY_SIDE;
    else vb_stub_abort_simple("Unknown display mode", 0);
}
unsigned brightness(uint32_t pixel) {
    // Preserve the faithful red renderer's full brightness as well as the
    // color renderer's brightest channel. Output is monochrome per eye.
    return std::max({(pixel >> 16) & 255u, (pixel >> 8) & 255u, pixel & 255u});
}
}
VB_MOD_CONSTRUCTOR(register_stereo) {
    vb_mod_register_reset_callback(reset);
    vb_mod_register_exclusive_plugin("vb.display.mode", "video.stereo", activate);
    vb_mod_register_exclusive_plugin("vb.display.anaglyph", "video.stereo", activate_anaglyph);
}
extern "C" int vb_stereo_mode() { return mode; }
extern "C" int vb_stereo_anaglyph_enabled() { return mode == VB_STEREO_ANAGLYPH; }
extern "C" void vb_stereo_anaglyph(uint32_t* left, const uint32_t* right, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        const unsigned l = brightness(left[i]), r = brightness(right[i]);
        left[i] = 0xFF000000u | (l << 16) | (r << 8) | r;
    }
}
