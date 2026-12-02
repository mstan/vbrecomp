/* Bounded postmortem reports from the guest thread's loud failure floor.
 * No heap allocation, native pointers, ROM image or bulk memory is dumped. */
#include "crash_trace.h"
#include "cpu_state.h"
#include "v810_interpreter.h"
#include "native_guard.h"
#include "wtrace.h"
#include "fntrace.h"
#include "ring_frame.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#ifndef VBRECOMP_BUILD_PROFILE
#define VBRECOMP_BUILD_PROFILE "unspecified"
#endif
#ifndef VBRECOMP_EXECUTION_PROFILE
#define VBRECOMP_EXECUTION_PROFILE "hle"
#endif

enum { WRITE_LIMIT=4096, FUNCTION_LIMIT=2048, FRAME_LIMIT=128, CHUNK=32 };
static const struct CPUState* active_cpu;
static char failure_reason[2048]="Diagnostic report";
static uint32_t failure_pc,failure_address=UINT32_MAX;
static char report_path[2048]="vb_last_run_report.json";
static int writing;

void vb_crash_trace_bind_cpu(const struct CPUState* cpu) {active_cpu=cpu;}
void vb_crash_trace_configure(const char* settings_path) {
    const char* slash=NULL;
    if(settings_path)for(const char* p=settings_path;*p;++p)if(*p=='/' || *p=='\\')slash=p;
    const size_t directory=slash?(size_t)(slash-settings_path)+1:0;
    static const char leaf[]="vb_last_run_report.json";
    if(directory+sizeof(leaf)>sizeof(report_path))return;
    if(directory)memcpy(report_path,settings_path,directory);
    memcpy(report_path+directory,leaf,sizeof(leaf));
}
void vb_crash_trace_failure(const char* reason,uint32_t pc,uint32_t address) {
    snprintf(failure_reason,sizeof(failure_reason),"%s",reason?reason:"Unspecified fatal error");
    failure_pc=pc;failure_address=address;
}
const char* vb_crash_trace_path(void) {return report_path;}
static void quoted(FILE* file,const char* value) {
    fputc('"',file);
    for(const unsigned char* p=(const unsigned char*)(value?value:"");*p;++p) {
        if(*p=='"' || *p=='\\') {fputc('\\',file);fputc(*p,file);}
        else if(*p<32)fprintf(file,"\\u%04x",(unsigned)*p);
        else fputc(*p,file);
    }
    fputc('"',file);
}
#ifdef _WIN32
static int wide_path(const char* path,wchar_t* out,int capacity) {
    return MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,out,capacity)>0;
}
#endif
static FILE* open_report(const char* path) {
#ifdef _WIN32
    wchar_t wide[2048];return wide_path(path,wide,2048)?_wfopen(wide,L"wb"):NULL;
#else
    return fopen(path,"wb");
#endif
}
static int publish_report(const char* temporary,const char* target) {
#ifdef _WIN32
    wchar_t from[2048],to[2048];
    return wide_path(temporary,from,2048) && wide_path(target,to,2048)
        && MoveFileExW(from,to,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
#else
    return rename(temporary,target)==0;
#endif
}
static void remove_temporary(const char* path) {
#ifdef _WIN32
    wchar_t wide[2048];if(wide_path(path,wide,2048))_wremove(wide);
#else
    remove(path);
#endif
}
#if VB_TRACE_RECORDING
static uint64_t first_sequence(uint64_t sequence,uint64_t limit) {
    return sequence>limit?sequence-limit:0;
}
static void write_stores(FILE* file) {
    const uint64_t sequence=vb_wtrace_seq(),first=first_sequence(sequence,WRITE_LIMIT);
    fprintf(file,"\"write_ring\":{\"capacity\":%zu,\"sequence\":%"PRIu64",\"first\":%"PRIu64",\"limit\":%u,\"entries\":[",
        vb_wtrace_capacity(),sequence,first,WRITE_LIMIT);
    VBWTraceFilter filter={0};filter.from_seq=first;filter.to_seq=sequence;
    VBWTraceEntry rows[CHUNK];int comma=0;
    while(filter.from_seq<sequence) {
        const size_t count=vb_wtrace_query(&filter,rows,CHUNK);if(!count)break;
        for(size_t i=0;i<count;++i) {
            const VBWTraceEntry* row=&rows[i];
            fprintf(file,"%s{\"seq\":%"PRIu64",\"cycle\":%"PRIu64",\"pc\":%u,\"address\":%u,\"value\":%u,\"width\":%u,\"region\":%u}",
                comma?",":"",row->seq,row->cycle,row->pc,row->addr,row->value,row->width,row->region);
            comma=1;
        }
        filter.from_seq=rows[count-1].seq+1;
    }
    fputs("]}",file);
}
static void write_functions(FILE* file) {
    const uint64_t sequence=vb_fntrace_seq(),first=first_sequence(sequence,FUNCTION_LIMIT);
    fprintf(file,"\"function_ring\":{\"capacity\":%zu,\"sequence\":%"PRIu64",\"first\":%"PRIu64",\"limit\":%u,\"entries\":[",
        vb_fntrace_capacity(),sequence,first,FUNCTION_LIMIT);
    VBFnTraceFilter filter={0};filter.from_seq=first;filter.to_seq=sequence;
    VBFnTraceEntry rows[CHUNK];int comma=0;
    while(filter.from_seq<sequence) {
        const size_t count=vb_fntrace_query(&filter,rows,CHUNK);if(!count)break;
        for(size_t i=0;i<count;++i) {
            const VBFnTraceEntry* row=&rows[i];
            fprintf(file,"%s{\"seq\":%"PRIu64",\"cycle\":%"PRIu64",\"pc\":%u,\"return_pc\":%u}",
                comma?",":"",row->seq,row->cycle,row->pc,row->lp);
            comma=1;
        }
        filter.from_seq=rows[count-1].seq+1;
    }
    fputs("]}",file);
}
static void write_frames(FILE* file) {
    const uint64_t sequence=vb_ring_frame_seq();uint64_t from=first_sequence(sequence,FRAME_LIMIT);
    fprintf(file,"\"frame_ring\":{\"capacity\":%u,\"sequence\":%"PRIu64",\"first\":%"PRIu64",\"limit\":%u,\"entries\":[",
        VB_FRAME_RING_CAP,sequence,from,FRAME_LIMIT);
    VBFrameRecord rows[CHUNK];int comma=0;
    while(from<sequence) {
        const size_t count=vb_ring_frame_dump(from,rows,CHUNK);if(!count)break;
        for(size_t i=0;i<count;++i) {
            const VBFrameRecord* row=&rows[i];
            fprintf(file,"%s{\"seq\":%"PRIu64",\"frame\":%u,\"pc\":%u,\"psw\":%u,\"gpr\":[",
                comma?",":"",row->seq,row->frame_idx,row->pc,row->sysreg_psw);
            for(unsigned reg=0;reg<32;++reg)fprintf(file,"%s%u",reg?",":"",row->gpr_snapshot[reg]);
            fputs("]}",file);comma=1;
        }
        from=rows[count-1].seq+1;
    }
    fputs("]}",file);
}
#endif
int vb_crash_trace_write_json(const char* path) {
    if(writing)return 0;
    writing=1;
    if(!path || !*path)path=report_path;
    char temporary[2048];
    const int length=snprintf(temporary,sizeof(temporary),"%s.tmp",path);
    if(length<0 || (size_t)length>=sizeof(temporary)){writing=0;return 0;}
    FILE* file=open_report(temporary);if(!file){writing=0;return 0;}
    fputs("{\"format\":\"vbrecomp-crash-1\",\"reason\":",file);quoted(file,failure_reason);
    fprintf(file,",\"timestamp\":%"PRId64",\"pc\":%u,\"address\":%u,\"frame\":%u,\"cycles\":%"PRIu64",\"build\":",
        (int64_t)time(NULL),failure_pc,failure_address,active_cpu?active_cpu->frame:0,active_cpu?active_cpu->cycles:0);
    quoted(file,VBRECOMP_BUILD_PROFILE);fputs(",\"execution\":",file);quoted(file,VBRECOMP_EXECUTION_PROFILE);
    fprintf(file,",\"rings_enabled\":%s,\"counters\":{\"native_entries\":%"PRIu64",\"native_instructions\":%"PRIu64",\"interpreted\":%"PRIu64",\"fallback_instructions\":%"PRIu64",\"fallback_runs\":%"PRIu64",\"first_fallback_pc\":%u,\"last_fallback_pc\":%u,\"withdrawn_functions\":%u,\"native_functions\":%u}",
        VB_TRACE_RECORDING?"true":"false",vb_execution.native_entries,vb_execution.native_instructions,
        vb_execution.interpreted,vb_execution.fallback,vb_fallback_runs(),
        vb_execution.first_fallback_pc,vb_execution.last_fallback_pc,
        vb_native_withdrawn_functions(),vb_native_function_count());
#if VB_TRACE_RECORDING
    fputc(',',file);write_stores(file);fputc(',',file);write_functions(file);fputc(',',file);write_frames(file);
#else
    fputs(",\"ring_history\":\"Disabled in this player build\"",file);
#endif
    fputs("}\n",file);
    int good=!ferror(file);if(fclose(file))good=0;
    if(good)good=publish_report(temporary,path);
    if(!good)remove_temporary(temporary);
    writing=0;return good;
}
void vb_crash_trace_dump_json(const char* path) {
    const int good=vb_crash_trace_write_json(path);
    fprintf(stderr,"vb-runtime: crash report %s: %s\n",path&&*path?path:report_path,good?"written":"could not be written");
}
