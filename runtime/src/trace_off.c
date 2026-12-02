/* Disabled developer instrumentation: no storage or listener in player builds. */
#include "wtrace.h"
#include "fntrace.h"
#include "ring_frame.h"
#include "vip_phase.h"
#include "wram_hash.h"
void vb_wtrace_init(void) {}
void vb_wtrace_shutdown(void) {}
void vb_wtrace_set_active_cpu(struct CPUState* cpu) {(void)cpu;}
void vb_wtrace_record(uint32_t addr,uint32_t value,uint8_t width) {(void)addr;(void)value;(void)width;}
void vb_wtrace_reset(void) {}
uint64_t vb_wtrace_seq(void) {return 0;}
size_t vb_wtrace_capacity(void) {return 0;}
size_t vb_wtrace_query(const VBWTraceFilter* f,VBWTraceEntry* out,size_t max) {(void)f;(void)out;(void)max;return 0;}
void vb_fntrace_init(void) {}
void vb_fntrace_shutdown(void) {}
void vb_fntrace_set_active_cpu(struct CPUState* cpu) {(void)cpu;}
void vb_fntrace_record(uint32_t pc,uint32_t lp) {(void)pc;(void)lp;}
void vb_fntrace_reset(void) {}
uint64_t vb_fntrace_seq(void) {return 0;}
size_t vb_fntrace_capacity(void) {return 0;}
size_t vb_fntrace_query(const VBFnTraceFilter* f,VBFnTraceEntry* out,size_t max) {(void)f;(void)out;(void)max;return 0;}
void vb_ring_frame_init(void) {}
void vb_ring_frame_shutdown(void) {}
void vb_ring_frame_record(const CPUState* cpu) {(void)cpu;}
size_t vb_ring_frame_dump(uint64_t from,VBFrameRecord* out,size_t max) {(void)from;(void)out;(void)max;return 0;}
uint64_t vb_ring_frame_seq(void) {return 0;}
void vb_vip_phase_record(uint16_t event,uint16_t dp,uint16_t xp) {(void)event;(void)dp;(void)xp;}
uint64_t vb_vip_phase_head(void) {return 0;}
size_t vb_vip_phase_read_abs(uint64_t start,vb_vipphase_rec* out,size_t max,uint64_t* head,uint64_t* lo) {
    (void)start;(void)out;(void)max;if(head)*head=0;if(lo)*lo=0;return 0;
}
void vb_vip_phase_reset(void) {}
void vb_wram_hash_record(const uint32_t fnv[VB_WRAMHASH_REGIONS]) {(void)fnv;}
int vb_wram_hash_recording(void) {return 0;}
void vb_wram_hash_set_reader(int active) {(void)active;}
uint64_t vb_wram_hash_computed(void) {return 0;}
uint64_t vb_wram_hash_head(void) {return 0;}
size_t vb_wram_hash_read_abs(uint64_t start,vb_wramhash_rec* out,size_t max,uint64_t* head,uint64_t* lo) {
    (void)start;(void)out;(void)max;if(head)*head=0;if(lo)*lo=0;return 0;
}
void vb_wram_hash_reset(void) {}
