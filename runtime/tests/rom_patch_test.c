#include "rom_patch.h"
#include "native_guard.h"
#include <assert.h>
#include <string.h>

/* Record native withdrawal notifications (the generated dispatch owns them). */
static unsigned notified;
static uint32_t notified_first[16], notified_last[16], notified_mask[16];
unsigned vb_native_withdraw_rom(uint32_t first, uint32_t last, uint32_t rom_mask) {
    assert(notified < 16);
    notified_first[notified] = first; notified_last[notified] = last; notified_mask[notified] = rom_mask;
    ++notified; return 1;
}
unsigned vb_native_withdrawn_functions(void) { return notified; }
unsigned vb_native_function_count(void) { return 0; }

int main(void) {
    uint8_t rom[] = {0,1,2,3,4,5,6,7};
    const uint8_t original[] = {0,1,2,3,4,5,6,7};
    const uint8_t a[] = {1,2}, b[] = {11,12}, c[] = {5,6}, d[] = {15,16};
    const VbRomDataPatch p[] = {{1,2,a,b},{5,2,c,d}};
    assert(vb_rom_patch_select(p,2,1));
    assert(!memcmp(rom,original,8)); /* Pending until verified attachment. */
    assert(!notified);
    assert(vb_rom_patch_attach(rom,8));
    assert(rom[1]==11 && rom[5]==15 && rom[0]==0 && rom[7]==7);
    /* Changed spans notify the generated-code guard with inclusive offsets. */
    assert(notified==2 && notified_first[0]==1 && notified_last[0]==2 && notified_mask[0]==7);
    assert(notified_first[1]==5 && notified_last[1]==6 && notified_mask[1]==7);
    assert(vb_rom_patch_select(p,2,1)); /* Repeated enable. */
    assert(notified==4);
    assert(vb_rom_patch_select(p,2,0));
    assert(!memcmp(rom,original,8));
    assert(notified==4); /* Restoring original bytes needs no withdrawal. */
    rom[5]=99;
    assert(!vb_rom_patch_select(p,2,1)); /* Last guard fails: no first write. */
    assert(rom[1]==1 && rom[5]==99);
    assert(notified==4);
    rom[5]=5;
    const VbRomDataPatch overlap[] = {{1,2,a,b},{2,2,c,d}};
    assert(!vb_rom_patch_select(overlap,2,1));
    const VbRomDataPatch overflow[] = {{UINT32_MAX,2,a,b}};
    assert(!vb_rom_patch_select(overflow,1,1));
    const VbRomDataPatch outside[] = {{7,2,a,b}};
    assert(!vb_rom_patch_select(outside,1,1));
    assert(!vb_rom_patch_select(0,0,1));
    assert(!memcmp(rom,original,8));
    assert(vb_rom_patch_select(p,2,1));
    assert(!vb_rom_patch_select(outside,1,1)); /* Active exclusive plan. */
    assert(vb_rom_patch_attach(0,0));
    memcpy(rom,original,8);
    assert(vb_rom_patch_attach(rom,8)); /* Reload uses selected language. */
    assert(rom[1]==11 && rom[5]==15);
    assert(vb_rom_patch_select(p,2,0));
    assert(!memcmp(rom,original,8));
    assert(vb_rom_patch_attach(0,0));
    assert(vb_rom_patch_select(outside,1,1));
    assert(!vb_rom_patch_attach(rom,8));
    assert(!memcmp(rom,original,8));
    return 0;
}
