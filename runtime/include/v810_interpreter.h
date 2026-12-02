#ifndef VB_V810_INTERPRETER_H
#define VB_V810_INTERPRETER_H
#include "cpu_state.h"
#ifdef VB_SIMULATION_POINTS
#include "simulation_points.h"
#endif
#ifdef __cplusplus
extern "C" {
#endif
/* HYBRID is the player contract: generated code where it exists, the counted
 * interpreter fallback everywhere else. INTERPRETER is a diagnostic that
 * fetches every instruction from the live bus. There is no native-only mode. */
enum { VB_EXEC_HYBRID = 0, VB_EXEC_INTERPRETER = 2 };
typedef struct {
    uint64_t interpreted, fallback, native_entries;
    uint32_t first_fallback_pc, last_fallback_pc;
    int mode;
    uint64_t native_instructions, step_remaining;
    uint32_t breakpoint_pc;
    int stepping, breakpoint_enabled, stopped, skip_break;
} VbExecutionStats;
extern VbExecutionStats vb_execution;

/* Always-on bounded PC/hit coverage. Overflow is explicit; consumers must not
 * treat an incomplete report as an exhaustive set of missing native blocks. */
enum { VB_FALLBACK_COVERAGE_CAPACITY = 4096 };
int vb_fallback_coverage_get(unsigned slot, uint32_t* pc, uint64_t* hits);
uint64_t vb_fallback_coverage_overflow(void);

/* Dispatch misses. A run starts where generated code had no route (or was
 * withdrawn after an in-memory code write) and continues on the interpreter
 * until a routed PC is reached again. Each distinct run-entry PC is a coverage
 * lead for the recompiler; the exit report prints them. Bounded, with explicit
 * overflow. Kept outside VbExecutionStats so the frozen-reference differential
 * tests still compare the original fields exactly. */
typedef struct {
    uint32_t pc, first_frame;
    uint64_t runs, instructions;
} VbFallbackMiss;
enum { VB_FALLBACK_MISS_CAPACITY = 256 };
uint64_t vb_fallback_runs(void);
int vb_fallback_miss_get(unsigned slot, VbFallbackMiss* out);
uint64_t vb_fallback_miss_overflow(void);

/* Explicit game-owned simulation extension. Disabled consumers compile the
 * original branch expression directly; no host/CPU-specific implementation. */
enum { VB_BRANCH_LT, VB_BRANCH_LE, VB_BRANCH_GT, VB_BRANCH_GE };
enum { VB_BRANCH_RULE_CAPACITY = 128, VB_BRANCH_RULE_SLOTS = 256 };
typedef struct {
    uint32_t pc, word, reg, comparison;
    int32_t bound, last_value;
    uint64_t hits, changed;
} VbBranchRule;
extern unsigned vb_branch_rule_count;
extern int vb_branch_rules_enabled;
int vb_branch_rule_add(uint32_t pc, uint16_t word, unsigned reg, unsigned comparison, int32_t bound);
void vb_branch_rules_reset(void);
void vb_branch_rules_enable(int enabled);
int vb_branch_rule_get(unsigned index, VbBranchRule* result);
int vb_branch_predicate_lookup(const CPUState* cpu, uint32_t pc, uint16_t word, int original);
#if defined(VB_BRANCH_OVERRIDES) && defined(VBRECOMP_DEBUG_TOOLS)
#define VB_BRANCH_PREDICATE(cpu,pc,word,original) (vb_branch_rules_enabled && vb_branch_rule_count ? vb_branch_predicate_lookup(cpu,pc,word,original) : (original))
#else
#define VB_BRANCH_PREDICATE(cpu,pc,word,original) (original)
#endif

/* Virtual Boy has a 16-bit external bus in every region. Preserve load/store
 * pipeline state across native calls, interpreter handoffs and device yields.
 * Reference: Beetle v810_oploop.inc LD/ST/IN/OUT handlers and lastop updates. */
static inline void vb_execution_charge(CPUState* c, unsigned op, unsigned base) {
    unsigned access_cost=base;
    int previous=c->pipeline_class;
    c->pipeline_class=0;
    if (op==0x30 || op==0x31 || op==0x33) {
        if(previous>=0) base+=(previous==1 ? 1:2)+(op==0x33 ? 2:0);
        c->pipeline_class=1;
    } else if(op==0x34 || op==0x35 || op==0x37) {
        if(previous==2) base+=op==0x37 ? 3:1;
        c->pipeline_class=2;
    } else if(op==0x38 || op==0x39 || op==0x3b) {
        if(op==0x3b) { base+=2;access_cost+=2; }
        c->pipeline_class=3;
    } else if(op==0x3c || op==0x3d || op==0x3f) {
        if(previous==4) base+=op==0x3f ? 3:1;
        c->pipeline_class=4;
    } else if((op>=8 && op<=11) || op==0x3e) c->pipeline_class=-1;
    c->cycles+=base;
    c->bus_tail_cycles=(uint8_t)(base-access_cost);
}
/* Execute one real instruction through the live bus. No host call stack. */
void vb_interpreter_step(CPUState* cpu);
#ifndef VB_INTERPRETER_BATCH
#define VB_INTERPRETER_BATCH 0
#endif
#if VB_INTERPRETER_BATCH
/* Exact forced-interpreter dispatch span. Every instruction still performs live
 * bus fetches and observer checks. Return on caller PC, halt/yield, exhausted
 * budget/deadline or an observer changing the selected execution backend. */
void vb_interpreter_run(CPUState* cpu, uint64_t return_pc);
/* Generic host has no native routes: batch its ordinary hybrid fallback too,
 * retaining the original per-instruction fallback accounting and mode checks. */
void vb_interpreter_run_generic(CPUState* cpu, uint64_t return_pc);
#endif
void vb_interpreter_fallback(CPUState* cpu);
void vb_interpreter_extended(CPUState* cpu, uint16_t first, uint16_t second);
int vb_execution_debug_check(CPUState* cpu);
#ifndef VBRECOMP_INSTRUCTION_DEBUG
#define VBRECOMP_INSTRUCTION_DEBUG 1
#endif
#ifndef VB_NATIVE_REGIONS
#define VB_NATIVE_REGIONS 1
#endif
/* Arithmetic-only generated regions have no guest bus, host callbacks or
 * exceptions. A whole run is legal only with exact budget/deadline headroom
 * and no observer inside it. Near a deadline the original instruction path
 * remains authoritative, including its final-instruction cycle overshoot.
 */
static inline int vb_execution_region_ready(const CPUState* cpu,
        uint32_t first, uint32_t last, unsigned count, unsigned cycles) {
    if(cpu->step_budget<count || cpu->cycles>cpu->cycle_deadline ||
       cpu->cycle_deadline-cpu->cycles<cycles)return 0;
#if VBRECOMP_INSTRUCTION_DEBUG
    if(vb_execution.stepping || vb_execution.breakpoint_enabled)return 0;
#endif
#ifdef VB_SIMULATION_POINTS
    if(vb_simulation_points_enabled && !vb_simulation_region_clear(first,last))return 0;
#else
    (void)first;(void)last;
#endif
    return 1;
}
static inline int vb_execution_before(CPUState* cpu) {
#if VBRECOMP_INSTRUCTION_DEBUG
    if((vb_execution.stepping || vb_execution.breakpoint_enabled) && vb_execution_debug_check(cpu))return 1;
#endif
#ifdef VB_SIMULATION_POINTS
    return vb_simulation_before(cpu);
#else
    return 0;
#endif
}
#ifdef __cplusplus
}
#endif
#endif
