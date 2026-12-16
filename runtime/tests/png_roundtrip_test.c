/* The engine's PNG contract through recomp-presentation-core's encoder:
 * ARGB words keep their alpha (tile dumps mark index 0 transparent) and the
 * file is readable by the asset-pack decoder, including multi-block IDATs. */
#include "png_read.h"
#include "png_write.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void roundtrip(const char* path, int w, int h) {
    uint32_t* pixels = (uint32_t*)malloc((size_t)w * h * sizeof(uint32_t));
    assert(pixels);
    for (int i = 0; i < w * h; ++i)
        pixels[i] = (i % 5 == 0) ? 0x00000000u : (0xFF000000u | (uint32_t)(i * 2654435761u >> 8));
    pixels[1] = 0x80123456u; /* partial alpha survives */
    assert(vb_write_png_32bpp(path, w, h, pixels) == 0);
    uint32_t* back = NULL; int bw = 0, bh = 0;
    assert(vb_read_png_rgba(path, &back, &bw, &bh) == 0);
    assert(bw == w && bh == h);
    assert(memcmp(back, pixels, (size_t)w * h * sizeof(uint32_t)) == 0);
    free(back); free(pixels);
    remove(path);
}

int main(int argc, char** argv) {
    const char* dir = argc > 1 ? argv[1] : ".";
    char path[1024];
    snprintf(path, sizeof(path), "%s/png-roundtrip-small.png", dir);
    roundtrip(path, 8, 8);
    snprintf(path, sizeof(path), "%s/png-roundtrip-wide.png", dir);
    roundtrip(path, 768, 448); /* > 65535 raw bytes: several stored blocks */
    assert(vb_write_png_32bpp(NULL, 1, 1, (const uint32_t*)path) != 0);
    assert(vb_write_png_32bpp(path, 0, 1, (const uint32_t*)path) != 0);
    puts("PASS: RGBA PNG round trip through the shared encoder");
    return 0;
}
