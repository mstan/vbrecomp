/* png_write.h - the engine's 32bpp PNG writer contract.
 *
 * Shared by the runtime and oracle screenshot commands, headless capture and
 * tile dumps so every process emits comparable PNGs. Encoding is delegated to
 * recomp-presentation-core's dependency-free writer; the file is an 8-bit
 * RGBA (colour type 6), top-down image from 0xAARRGGBB pixels, alpha kept.
 */
#ifndef VB_PNG_WRITE_H
#define VB_PNG_WRITE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Write `argb` (w*h pixels, 0xAARRGGBB, row-major top-down) to `path`
 * as an 8-bit RGBA PNG. Returns 0 on success, non-zero on failure. */
int vb_write_png_32bpp(const char* path, int w, int h, const uint32_t* argb);

#ifdef __cplusplus
}
#endif

#endif /* VB_PNG_WRITE_H */
