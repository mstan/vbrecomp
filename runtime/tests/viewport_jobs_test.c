/* Byte-for-byte differential across independently compiled raster paths.
 * Snapshots vary between eight-row blocks; all four output planes must agree.
 */
#include "viewport.h"
#include "../src/vip_raster.h"
#include "savestate.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ref_viewport_track(void);
int ref_viewport_register(const char*,unsigned,unsigned,int,VbViewportClassify,VbViewportArrange,void*);
void ref_viewport_capture(int,int,const uint16_t*,const uint16_t*,const uint16_t*,
    const uint8_t (*)[4],const uint8_t (*)[4],unsigned,const uint16_t*);
int ref_viewport_render(int,int,int,uint32_t*,uint8_t*,uint16_t*,VbSourceTexel*);
int ref_viewport_render_parallax(int,int,int,uint32_t*,uint8_t*,uint16_t*,VbSourceTexel*,int16_t*);
int vb_vip_display_fb(void) { return 0; }
uint32_t vb_vip_frame_seq(void) {return 71;}
void vb_vip_column_argb(int eye,uint32_t colors[96][4]) {
    for(unsigned g=0;g<96;++g)for(unsigned i=0;i<4;++i)
        colors[g][i]=0xff000000u|((g*17+i*53+eye*7)&255)<<16;
}
static uint32_t seed=0x19bcd71u;
static unsigned random_value(void) { seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed; }
static int classify(const VbViewportScene* s,void* c) { (void)s;(void)c;return 1; }
static int outside(int x,int y,int* sx,int* sy,void* c) {
    (void)c;*sx=x*3+7;*sy=y+(x&3);return (x&15)!=2;
}
static int cell(int x,int y,uint16_t* out,void* c) {
    (void)c;*out=(uint16_t)(x*91+y*17);return (x&7)!=1;
}
static size_t visited;
static void count_visit(void* context,void* data,size_t size){(void)context;(void)data;visited+=size;}
static unsigned scene;
static void arrange(const VbViewportScene* s,int kind,int width,VbViewportLayout* l,void* c) {
    (void)s;(void)kind;(void)width;(void)c;
    l->camera_shift_x=(int)(scene%13)-6;
    for(int w=0;w<32;++w) {
        l->worlds[w].top=scene%11;l->worlds[w].bottom=219;
        l->worlds[w].left_end=101;l->worlds[w].right_start=307;
        l->worlds[w].left_shift=-23;l->worlds[w].center_shift=5;l->worlds[w].right_shift=31;
        if(scene%3==0)l->worlds[w].outside=outside;
        if(scene%3==1)l->worlds[w].outside_cell=cell;
    }
}
static unsigned shaded_rows;
static uint32_t shade_value(uint32_t stock,unsigned level,unsigned world,const VbSourceTexel* source) {
    return stock^((source->tile_hash*1664525u+world*17u+level)&0xffffffu);
}
static void shade(const VbRenderFrame* frame,uint32_t* out,void* context) {
    assert(context==&shaded_rows && frame->height==1 && frame->frame_seq==71);
    assert(frame->stock_argb!=out && frame->sources && frame->worlds && frame->levels);
    for(int x=0;x<frame->width;++x) {
        const uint32_t stock=frame->stock_argb[x];assert(out[x]==stock);
        out[x]=shade_value(stock,frame->levels[x],frame->worlds[x],frame->sources+x);
        assert(frame->stock_argb[x]==stock);
    }
    ++shaded_rows;
}
int main(void) {
    enum {MAX=VB_VIEWPORT_MAX_WIDTH*224};
    uint32_t* a=malloc(MAX*4),*b=malloc(MAX*4);
    uint8_t* al=malloc(MAX),*bl=malloc(MAX);
    uint16_t* aw=malloc(MAX*2),*bw=malloc(MAX*2);
    VbSourceTexel* as=malloc(MAX*sizeof(*as)),*bs=malloc(MAX*sizeof(*bs));
    uint16_t* dram=malloc(131072),*chars=malloc(32768),spt[4]={127,255,511,1023},suppress[1024]={0};
    VbVipRasterJob* native_jobs=malloc(VB_VIP_RASTER_JOB_LIMIT*sizeof(*native_jobs));
    uint8_t* native_levels=malloc(384*224);
    assert(a&&b&&al&&bl&&aw&&bw&&as&&bs&&dram&&chars);
    /* A GPU-only capture must leave public/history state byte streams empty. */
    vb_viewport_raster_track();
    {
        uint8_t palette[4][4]={{0}};VbVipRasterBank bank;
        memset(dram,0,131072);memset(chars,0,32768);
        vb_viewport_capture(0,0,dram,chars,spt,palette,palette,0,suppress);
        assert(vb_viewport_raster_bank(0,0,&bank));
        visited=0;vb_viewport_state_visit(count_visit,0);assert(!visited);
        vb_viewport_state_visit_pages(count_visit,0,0);assert(!visited);
        vb_viewport_raster_loaded();assert(!vb_viewport_raster_bank(0,0,&bank));
        vb_viewport_raster_enable(0);
        uint64_t before,after;vb_viewport_capture_costs(&before,0);
        vb_viewport_capture(0,0,dram,chars,spt,palette,palette,0,suppress);vb_viewport_capture_costs(&after,0);assert(before==after);
        vb_viewport_raster_enable(1);assert(!vb_viewport_raster_bank(0,0,&bank));
        vb_viewport_raster_enable(0);
    }
    vb_viewport_track();ref_viewport_track();
    assert(vb_viewport_register("jobs",32,9,0,classify,arrange,0));
    assert(!vb_viewport_can_stream_rows());
    assert(!vb_viewport_register_row_local("collision",32,9,0,classify,arrange,0));
    assert(!vb_viewport_can_stream_rows());
    assert(!vb_viewport_render_local_pixels(0,0,384,a,al,aw,as,shade,&shaded_rows));
    assert(!vb_viewport_render_sampled_local_pixels(0,0,384,75,a,al,aw,as,shade,&shaded_rows));
    vb_viewport_reset();
    assert(vb_viewport_register_row_local("jobs.local",32,9,0,classify,arrange,0));
    assert(ref_viewport_register("scalar",32,9,0,classify,arrange,0));
    for(scene=0;scene<48;++scene) {
        for(int i=0;i<65536;++i)dram[i]=(uint16_t)random_value();
        for(int i=0;i<16384;++i)chars[i]=(uint16_t)random_value();
        uint8_t gplt[4][4],jplt[4][4];
        for(int p=0;p<4;++p)for(int i=0;i<4;++i) {gplt[p][i]=random_value()&3;jplt[p][i]=random_value()&3;}
        uint16_t* worlds=dram+0x1d800/2;
        for(int w=31;w>=28;--w) {
            uint16_t* v=worlds+w*16;
            v[0]=(uint16_t)(0xc000u|((scene+w)%3)<<12|((scene>>2)&3)<<10|((scene>>4)&3)<<8|(scene&1?128:0)|(w&15));
            v[1]=(uint16_t)((int)(scene*11%89)-37);v[2]=scene*7%31;v[3]=0;
            v[4]=(uint16_t)((int)(scene*37)-1900);v[5]=(uint16_t)(scene*5-100);v[6]=scene*13;
            v[7]=383;v[8]=223;v[9]=0x1000;v[10]=scene*947;
        }
        worlds[27*16]=64;
        for(int row=0;row<28;++row) {
            chars[(row*53)%16384]^=(uint16_t)(scene+row+1);
            vb_viewport_capture(0,row,dram,chars,spt,(const uint8_t (*)[4])gplt,
                (const uint8_t (*)[4])jplt,scene&3,suppress);
            ref_viewport_capture(0,row,dram,chars,spt,(const uint8_t (*)[4])gplt,
                (const uint8_t (*)[4])jplt,scene&3,suppress);
        }
        const int widths[]={384,398,522,796,VB_VIEWPORT_MAX_WIDTH};
        for(unsigned k=0;k<5;++k)for(int eye=0;eye<2;++eye) {
            if(k==4 && scene)continue;
            int width=widths[k];size_t n=(size_t)width*224;
            assert(vb_viewport_render(0,eye,width,a,al,aw,as));
            assert(ref_viewport_render(0,eye,width,b,bl,bw,bs));
            assert(!memcmp(a,b,n*4));assert(!memcmp(al,bl,n));
            assert(!memcmp(aw,bw,n*2));assert(!memcmp(as,bs,n*sizeof(*as)));
            /* Recording parallax changes no other plane and covers every world. */
            int16_t* parallax=malloc(n*sizeof(*parallax));assert(parallax);
            for(size_t i=0;i<n;++i)parallax[i]=0x7bcd;
            assert(vb_viewport_render_parallax(0,eye,width,b,bl,bw,bs,parallax));
            assert(!memcmp(a,b,n*4));assert(!memcmp(al,bl,n));
            assert(!memcmp(aw,bw,n*2));assert(!memcmp(as,bs,n*sizeof(*as)));
            for(size_t i=0;i<n;++i)assert((parallax[i]!=0x7bcd)==(aw[i]!=0));
            int16_t* scalar=malloc(n*sizeof(*scalar));assert(scalar);
            for(size_t i=0;i<n;++i)scalar[i]=0x7bcd;
            assert(ref_viewport_render_parallax(0,eye,width,b,bl,bw,bs,scalar));
            assert(!memcmp(parallax,scalar,n*sizeof(*scalar)));
            free(parallax);free(scalar);
            if(width==384) {
                VbVipRasterBank banks[28];unsigned count=0;
                for(int row=0;row<28;++row)assert(vb_viewport_raster_bank(0,row,banks+row));
                assert(vb_vip_raster_prepare(banks,eye,0,native_jobs,VB_VIP_RASTER_JOB_LIMIT,&count));
                assert(vb_vip_raster_cpu(banks,native_jobs,count,eye,0,native_levels));
                assert(!memcmp(native_levels,al,384*224));
            }
            const unsigned heights[]={75,1,224};
            for(unsigned h=0;h<(scene?1u:3u);++h) {
                unsigned height=heights[h];
                memset(b,0x51,n*4);memset(bl,0x52,n);memset(bw,0x53,n*2);memset(bs,0x54,n*sizeof(*bs));
                shaded_rows=0;
                assert(vb_viewport_render_sampled_local_pixels(0,eye,width,height,b,bl,bw,bs,shade,&shaded_rows));
                assert(shaded_rows==height);
                for(unsigned y=0;y<height;++y) {
                    size_t at=(size_t)(y*224/height)*width;
                    for(int x=0;x<width;++x)assert(b[at+x]==shade_value(a[at+x],al[at+x],aw[at+x],as+at+x));
                    assert(!memcmp(al+at,bl+at,width));assert(!memcmp(aw+at,bw+at,width*2));
                    assert(!memcmp(as+at,bs+at,width*sizeof(*as)));
                }
                for(unsigned y=0;y<224;++y) {
                    int selected=0;for(unsigned j=0;j<height;++j)if(j*224/height==y)selected=1;
                    if(!selected)for(int x=0;x<width;++x)assert(b[y*width+x]==0x51515151u && bl[y*width+x]==0x52 && bw[y*width+x]==0x5353);
                }
            }
            for(size_t i=0;i<n;++i)a[i]=shade_value(a[i],al[i],aw[i],as+i);
            memset(b,0x51,n*4);memset(bl,0x52,n);memset(bw,0x53,n*2);memset(bs,0x54,n*sizeof(*bs));
            shaded_rows=0;
            assert(vb_viewport_render_local_pixels(0,eye,width,b,bl,bw,bs,shade,&shaded_rows));
            assert(shaded_rows==224);
            assert(!memcmp(a,b,n*4));assert(!memcmp(al,bl,n));
            assert(!memcmp(aw,bw,n*2));assert(!memcmp(as,bs,n*sizeof(*as)));
        }
    }
    free(a);free(b);free(al);free(bl);free(aw);free(bw);free(as);free(bs);free(dram);free(chars);
    free(native_jobs);free(native_levels);
    puts("PASS: 386 scalar/job/streamed comparisons, both eyes and all output planes; mutations, wraps, flips, HBias, affine, outside callbacks and maximum width");
    puts("PASS: sampled preview rows equal independently shaded full-frame samples; 1/75/224 rows, both eyes, all metadata, untouched unrequested rows");
    return 0;
}
