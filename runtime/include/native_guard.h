/* Generated-code withdrawal after in-memory code writes.
 *
 * Mods may write the loaded cartridge image, including instruction bytes
 * (guarded ROM plans and transactional cartridge patches). Generated C was
 * compiled from the original bytes, so every generated function whose guest
 * bytes a write touches is withdrawn: its routes become dispatch misses and the
 * patched code runs on the counted interpreter fallback, exactly like
 * RAM-resident code. Withdrawal lasts for the process; restoring the original
 * bytes later leaves the interpreter (always correct) in charge.
 *
 * The linked generated dispatch defines these; no_game_linked.c defines them
 * for a host without generated code. Call only between dispatch passes (the
 * runtime thread while no generated frame is on the host stack: before the
 * first instruction, or paused). */
#ifndef VB_NATIVE_GUARD_H
#define VB_NATIVE_GUARD_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Withdraw functions overlapping cartridge byte offsets [first, last] for a
 * ROM of rom_mask+1 bytes (a power of two). Returns newly withdrawn count. */
unsigned vb_native_withdraw_rom(uint32_t first, uint32_t last, uint32_t rom_mask);
unsigned vb_native_withdrawn_functions(void);
unsigned vb_native_function_count(void);
/* Host helper: notify a write of size bytes at cartridge offset in a loaded
 * image of rom_size bytes. No-op for size 0 or rom_size 0. */
static inline unsigned vb_native_code_written(uint32_t offset, uint32_t size, uint32_t rom_size) {
    if (!size || !rom_size) return 0;
    return vb_native_withdraw_rom(offset, offset + size - 1u, rom_size - 1u);
}
#ifdef __cplusplus
}
#endif
#endif
