#include "stereo.h"
#include "mod_runtime.h"
#include "stub_abort.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// The Display choices are exclusive engine plugins on the "video.stereo"
// resource: vb.display.mode reads its "mode" option, vb.display.anaglyph is
// the legacy one-feature anaglyph switch. Both are presentation-only.
static VBModActivationCallback reset_cb, mode_cb, anaglyph_cb;
static const char* selected_mode = "single";
extern "C" int vb_mod_register_reset_callback(VBModActivationCallback cb) { reset_cb=cb; return 1; }
extern "C" int vb_mod_register_exclusive_plugin(const char* id, const char* resource,
                                                 VBModActivationCallback cb) {
    assert(!std::strcmp(resource,"video.stereo"));
    if(!std::strcmp(id,"vb.display.mode")) mode_cb=cb;
    else if(!std::strcmp(id,"vb.display.anaglyph")) anaglyph_cb=cb;
    else assert(!"unexpected display plugin");
    return 1;
}
extern "C" int vb_mod_option(const char* option, char* out, unsigned capacity) {
    assert(!std::strcmp(option,"mode") && capacity > std::strlen(selected_mode));
    std::strcpy(out,selected_mode); return 1;
}
extern "C" void vb_stub_abort_simple(const char* what, uint32_t) {
    std::fprintf(stderr,"unexpected abort: %s\n",what); std::abort();
}
static int activate_mode(const char* mode) { selected_mode=mode; reset_cb(); mode_cb(); return vb_stereo_mode(); }
int main() {
    assert(reset_cb && mode_cb && anaglyph_cb && vb_stereo_mode()==VB_STEREO_SINGLE);
    assert(activate_mode("single")==VB_STEREO_SINGLE);
    assert(activate_mode("stacked")==VB_STEREO_STACKED);
    assert(activate_mode("side-by-side")==VB_STEREO_SIDE_BY_SIDE);
    assert(activate_mode("anaglyph")==VB_STEREO_ANAGLYPH && vb_stereo_anaglyph_enabled());
    reset_cb(); assert(vb_stereo_mode()==VB_STEREO_SINGLE && !vb_stereo_anaglyph_enabled());
    anaglyph_cb(); assert(vb_stereo_anaglyph_enabled());
    // Different spatial positions in the real eye images must remain distinct:
    // copying the left eye twice would turn the first red pixel white.
    std::array<uint32_t,5> left{0xFFFF0000,0xFF000000,0xFF001F00,0xFF000000,0xFFFFFFFF};
    const std::array<uint32_t,5> right{0xFF000000,0xFFFF0000,0xFF00007F,0xFF000000,0xFFFFFFFF};
    const auto original_right=right;
    vb_stereo_anaglyph(left.data(),right.data(),left.size());
    assert((left==std::array<uint32_t,5>{0xFFFF0000,0xFF00FFFF,0xFF1F7F7F,0xFF000000,0xFFFFFFFF}));
    assert(right==original_right);
    reset_cb(); assert(!vb_stereo_anaglyph_enabled());
    std::puts("PASS: display mode plugins and anaglyph composition");
}
