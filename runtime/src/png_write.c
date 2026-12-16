/* png_write.c - see png_write.h.
 *
 * The encoder is recomp-presentation-core's dependency-free PNG writer
 * (retro_presentation/png.h): stored deflate, filter 0, one IDAT. The engine
 * keeps only its pixel contract: 0xAARRGGBB words become RGBA8 bytes so the
 * colour-type-6 file preserves alpha. Tile dumps rely on that (index 0 is
 * transparent) and asset packs read it back through png_read.c.
 */
#include "png_write.h"

#include <retro_presentation/png.h>

#include <stdint.h>
#include <stdlib.h>

int vb_write_png_32bpp(const char* path, int w, int h, const uint32_t* argb) {
    if (w <= 0 || h <= 0 || !argb || !path) return -1;
    const size_t count = (size_t)w * (size_t)h;
    if (count / (size_t)w != (size_t)h || count > SIZE_MAX / 4u) return -1;
    uint8_t* rgba = (uint8_t*)malloc(count * 4u);
    if (!rgba) return -1;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t p = argb[i];
        rgba[i * 4 + 0] = (uint8_t)(p >> 16);
        rgba[i * 4 + 1] = (uint8_t)(p >> 8);
        rgba[i * 4 + 2] = (uint8_t)p;
        rgba[i * 4 + 3] = (uint8_t)(p >> 24);
    }
    const int rc = rp_png_write_rgba(path, rgba, w, h, (size_t)w * 4u);
    free(rgba);
    return rc == 0 ? 0 : -1;
}
