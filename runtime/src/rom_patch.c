#include "rom_patch.h"
#include "native_guard.h"
#include "vb_sha256.h"
#include <stdlib.h>
#include <string.h>

static uint8_t* s_rom;
static uint32_t s_size;
static const VbRomDataPatch* s_plan;
static unsigned s_count;
static int s_enabled;
static const VbRomHashPatch* s_hash_plan;
static VbRomDataPatch* s_hash_resolved;
static uint8_t* s_hash_source;

static int valid(const VbRomDataPatch* p, unsigned count) {
    if (!p || !count || count > 4096) return 0;
    for (unsigned i = 0; i < count; ++i) {
        if (!p[i].size || !p[i].source || !p[i].target ||
            p[i].offset > UINT32_MAX - p[i].size) return 0;
        for (unsigned j = 0; j < i; ++j)
            if (p[i].offset < p[j].offset + p[j].size &&
                p[j].offset < p[i].offset + p[i].size) return 0;
    }
    return 1;
}

static int apply(uint8_t* rom, uint32_t size, const VbRomDataPatch* p,
                 unsigned count, int enabled) {
    for (unsigned i = 0; i < count; ++i) {
        if (p[i].offset > size || p[i].size > size - p[i].offset) return 0;
        const uint8_t* current = rom + p[i].offset;
        if (memcmp(current, p[i].source, p[i].size) &&
            memcmp(current, p[i].target, p[i].size)) return 0;
    }
    for (unsigned i = 0; i < count; ++i) {
        memcpy(rom + p[i].offset, enabled ? p[i].target : p[i].source, p[i].size);
        /* Generated code matches the original (source) bytes. Spans may cover
         * instructions: code changed by the target runs on the interpreter. */
        if (enabled && memcmp(p[i].source, p[i].target, p[i].size))
            vb_native_code_written(p[i].offset, p[i].size, size);
    }
    return 1;
}

static void clear_hash_capture(void) {
    if (s_plan == s_hash_resolved) s_plan = NULL;
    free(s_hash_resolved); free(s_hash_source);
    s_hash_resolved = NULL; s_hash_source = NULL;
}

static int valid_hashed(const VbRomHashPatch* p, unsigned count) {
    if (!p || !count || count > 4096) return 0;
    for (unsigned i = 0; i < count; ++i) {
        if (!p[i].size || !p[i].source_sha256 || !p[i].target ||
            p[i].offset > UINT32_MAX - p[i].size) return 0;
        for (unsigned j = 0; j < i; ++j)
            if (p[i].offset < p[j].offset + p[j].size &&
                p[j].offset < p[i].offset + p[i].size) return 0;
    }
    return 1;
}

static int capture_hashed(const uint8_t* rom, uint32_t size,
                          const VbRomHashPatch* p, unsigned count,
                          VbRomDataPatch** resolved, uint8_t** source) {
    size_t total = 0;
    for (unsigned i = 0; i < count; ++i) {
        uint8_t digest[32];
        if (p[i].offset > size || p[i].size > size - p[i].offset ||
            p[i].size > SIZE_MAX - total) return 0;
        vb_sha256_compute(rom + p[i].offset, p[i].size, digest);
        if (memcmp(digest, p[i].source_sha256, sizeof(digest))) return 0;
        total += p[i].size;
    }
    VbRomDataPatch* views = (VbRomDataPatch*)calloc(count, sizeof(*views));
    uint8_t* bytes = (uint8_t*)malloc(total);
    if (!views || !bytes) { free(views); free(bytes); return 0; }
    size_t cursor = 0;
    for (unsigned i = 0; i < count; ++i) {
        views[i].offset = p[i].offset; views[i].size = p[i].size;
        views[i].source = bytes + cursor; views[i].target = p[i].target;
        memcpy(bytes + cursor, rom + p[i].offset, p[i].size);
        cursor += p[i].size;
    }
    *resolved = views; *source = bytes;
    return 1;
}

int vb_rom_patch_select(const VbRomDataPatch* p, unsigned count, int enabled) {
    if (!valid(p, count)) return 0;
    if (s_hash_plan && s_enabled) return 0;
    if (s_enabled && (p != s_plan || count != s_count)) return 0;
    if (s_rom && !apply(s_rom, s_size, p, count, enabled)) return 0;
    clear_hash_capture(); s_hash_plan = NULL;
    s_plan = p; s_count = count; s_enabled = !!enabled;
    return 1;
}

int vb_rom_patch_select_hashed(const VbRomHashPatch* p, unsigned count, int enabled) {
    if (!valid_hashed(p, count)) return 0;
    if (s_enabled && (p != s_hash_plan || count != s_count)) return 0;
    if (!s_rom) {
        clear_hash_capture();
        s_plan = NULL; s_hash_plan = p; s_count = count; s_enabled = !!enabled;
        return 1;
    }
    if (p == s_hash_plan && count == s_count && s_hash_resolved) {
        if (!apply(s_rom, s_size, s_hash_resolved, count, enabled)) return 0;
        s_enabled = !!enabled;
        return 1;
    }
    VbRomDataPatch* resolved = NULL; uint8_t* source = NULL;
    if (!capture_hashed(s_rom, s_size, p, count, &resolved, &source)) return 0;
    if (!apply(s_rom, s_size, resolved, count, enabled)) {
        free(resolved); free(source); return 0;
    }
    clear_hash_capture();
    s_hash_plan = p; s_hash_resolved = resolved; s_hash_source = source;
    s_plan = resolved; s_count = count; s_enabled = !!enabled;
    return 1;
}

int vb_rom_patch_attach(uint8_t* rom, uint32_t size) {
    if (!rom) {
        s_rom = NULL; s_size = 0;
        if (s_hash_plan) clear_hash_capture();
        return 1;
    }
    if (!size) return 0;
    if (s_hash_plan && !s_hash_resolved) {
        VbRomDataPatch* resolved = NULL; uint8_t* source = NULL;
        if (!capture_hashed(rom, size, s_hash_plan, s_count, &resolved, &source)) return 0;
        if (!apply(rom, size, resolved, s_count, s_enabled)) {
            free(resolved); free(source); return 0;
        }
        s_hash_resolved = resolved; s_hash_source = source; s_plan = resolved;
    } else if (s_plan && !apply(rom, size, s_plan, s_count, s_enabled)) return 0;
    s_rom = rom; s_size = size;
    return 1;
}
