#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum VbStereoMode {
    VB_STEREO_SINGLE = 0,
    VB_STEREO_STACKED,
    VB_STEREO_ANAGLYPH,
    VB_STEREO_SIDE_BY_SIDE
};
int vb_stereo_mode(void);
int vb_stereo_anaglyph_enabled(void);
/* Red lens on the left, cyan lens on the right. The two inputs must be
 * independently rendered eye images of the same size. Left is replaced. */
void vb_stereo_anaglyph(uint32_t* left, const uint32_t* right, size_t count);
#ifdef __cplusplus
}
#endif
