#include "bcsoft.h"
#include "controller_tips.h"
#include "mk8_romfs_paths.h"
#include <mbedtls/sha256.h>
#include <pthread.h>
#include <math.h>
#include <string.h>

// MK8D 4.0.1, turbo_messageFontOutline_50 U+E042..E04B. Only read the
// bottom half of sheet 3, once, when P1 actually requests a remote prompt.
static uint8_t remote_icons[10][10][160];
static bool remote_icons_ready;

static void load_remote_icons(void) {
    static const uint8_t expected[32]={
        0xbf,0xfe,0x72,0x49,0x71,0xba,0x18,0x7e,0xac,0x82,0x3c,0x32,0x02,0x5f,0x96,0x8b,
        0x17,0xa5,0xd1,0xef,0x20,0x5a,0x51,0xf4,0x83,0x87,0x85,0xfe,0x47,0xfb,0x42,0xaa};
    char path[4096];
    if (!g_romfs_dir) return;
    int n=snprintf(path,sizeof path,"%s/UI/USen/font.sarc",g_romfs_dir);
    if (n<0 || n>=(int)sizeof path) return;
    FILE *file=mk8_romfs_input(path);
    if (!file) return;
    enum { SIZE=256*128*8 };
    uint8_t hash[32], *data=malloc(2*SIZE);
    bool ok=data && !fseek(file,0x642000,SEEK_SET) && fread(data,1,SIZE,file)==SIZE;
    fclose(file);
    if (!ok || mbedtls_sha256(data,SIZE,hash,0) || memcmp(hash,expected,32)) {
        free(data);
        return;
    }
    tegra_deswizzle(data,data+SIZE,256,128,1,8,4,0);
    for (unsigned icon=0;icon<sizeof remote_icons/sizeof *remote_icons;icon++) {
        // Font cells are 62x77, bottom-up. Decode the aligned 64x64 region around the button.
        unsigned cell=47+icon, cx=62*(cell%16)+31, cy=512-77*(cell/16)-40;
        unsigned x0=(cx-30)&~3u, y0=(cy-30)&~3u;
        uint8_t tile[64*64*4], blocks[16*16*8];
        for (unsigned r=0;r<16;r++)
            memcpy(blocks+r*128,data+SIZE+((y0/4+r)*256+x0/4)*8,128);
        bcsoft_decode(BCSOFT_BC4,blocks,64,64,1,tile);
        for (unsigned by=0;by<40;by+=4) for (unsigned bx=0;bx<40;bx+=4) {
            uint64_t bc[2]={255,255};
            for (unsigned i=0;i<16;i++) {
                float x=cx-x0-0.5f+(bx+i%4-19.5f)*1.4f, y=cy-y0-0.5f-(by+i/4-19.5f)*1.4f;
                const uint8_t *p=tile+4*((int)y*64+(int)x);
                float u=x-(int)x, v=y-(int)y;
                float a=(1-v)*((1-u)*p[0]+u*p[4])+v*((1-u)*p[256]+u*p[260]);
                // The font packs outline and fill together. BC5 uses separate ink and opacity.
                for (int c=0;c<2;c++) {
                    float level=(a-(c ? 0 : 128))/127;
                    int q=(int)(7*fminf(1,fmaxf(0,level))+.5f);
                    bc[c]|=(uint64_t)(q==7?0:q==0?1:8-q)<<(16+3*i);
                }
            }
            memcpy(remote_icons[icon][by/4]+bx*4,bc,16);
        }
    }
    free(data);
    remote_icons_ready=true;
}

int texpatch_identify(const NvnTexture *t) {
    return t->format==0x4b && t->target==1 && t->depth==1 && t->samples<=1 &&
           t->height==40 && (t->width==40 || t->width==56) ? 0 : -1;
}

// Coordinates on an 8 by 8 grid. Spaces start a new stroke.
static const char *stroke(char c) {
    switch (c) {
    case 'A': return "084088 2666";
    case 'B': return "0800507182735404 547586775808";
    case 'C': return "802001071888";
    case 'Z': return "00800888";
    case 'X': return "0088 8008";
    case 'Y': return "004480 4448";
    case 'L': return "000888";
    case 'R': return "0800507182735404 4488";
    case 'T': return "0080 4048";
    case '1': return "124048 1878";
    case '2': return "02206081830888";
    case '-': return "0484";
    case 'S': return "0080880800";
    case '^': return "08408808";
    default: return NULL;
    }
}

static float ink(int c, float x, float y, float width, float height) {
    if (c=='O') return fabsf(sqrtf(x*x+y*y)-9);
    const char *s=stroke(c);
    float best=100;
    while (s && *s) {
        if (*s==' ') { ++s; continue; }
        if (s[2] && s[2]!=' ') {
            float dx=x-(s[0]-'4')*width, dy=y-(s[1]-'4')*height;
            float u=(s[2]-s[0])*width, v=(s[3]-s[1])*height;
            float t=fminf(1,fmaxf(0,(dx*u+dy*v)/(u*u+v*v)));
            dx-=t*u; dy-=t*v;
            best=fminf(best,dx*dx+dy*dy);
        }
        s+=2;
    }
    return sqrtf(best);
}

void texpatch_apply(int id, uint32_t lv, uint8_t *blocks, uint32_t w, uint32_t h, uint32_t row) {
    if (id || lv || h!=40 || (w!=40 && w!=56) || row<w*4) return;
    // 4.0.1 common.sarc, NXBtnIcon A/B/X/Y/L/R/ZL/ZR. Leave custom artwork alone.
    static const uint64_t icons[]={
        0x5bb87a83aa3d3d06ULL,0x58656d6d1e337b0eULL,0x64e55c892940d623ULL,0x2eafda1dedb6d997ULL,
        0x416538e48f7abe07ULL,0xd595e55e0f62f9e0ULL,0xbf552d03ca8745e9ULL,0xd4997d2fe6a3e8f7ULL
    };
    uint64_t hash=14695981039346656037ULL;
    for (unsigned y=0;y<h/4;y++)
        for (unsigned x=0;x<w*4;x++) hash=(hash^blocks[y*row+x])*1099511628211ULL;
    unsigned index=0;
    while (index<8 && icons[index]!=hash) ++index;
    if (index==8) return;
    bool remote;
    const char *label=mk8_prompt_label(index,&remote);
    if (!label) return;
    unsigned glyph=remote ? mk8_remote_glyph(label) : 0;
    if (glyph) {
        static pthread_once_t once=PTHREAD_ONCE_INIT;
        pthread_once(&once,load_remote_icons);
        if (remote_icons_ready) {
            for (unsigned y=0;y<10;y++) {
                memset(blocks+y*row,0,w*4);
                memcpy(blocks+y*row+(w-40)*2,remote_icons[glyph-0xe042][y],160);
            }
            return;
        }
    }
    if (!strcmp(label,"Cross")) label="X";
    if (!strcmp(label,"Circle")) label="O";
    if (!strcmp(label,"Square")) label="S";
    if (!strcmp(label,"Triangle")) label="^";
    if (!strcmp(label,"Minus")) label="-";
    if (!label[0] || (label[1] ? (label[2] || !strchr("LR",label[0]) || !strchr("BT12",label[1]))
                              : !strchr("ABCXYZOS^12-",label[0]))) return;

    // BC5 stores ink in red and opacity in green. Keep the original silhouette and border.
    const unsigned margin=w==40?8:12;
    for (unsigned by=8;by<32;by+=4) for (unsigned bx=margin;bx<w-margin;bx+=4) {
        uint8_t *block=blocks+by/4*row+bx*4;
        uint8_t original[64];
        bcsoft_decode(BCSOFT_BC4,block,4,4,1,original);
        uint64_t bits=255;
        for (unsigned i=0;i<16;i++) {
            float x=bx+i%4+0.5f-w/2, y=by+i/4+0.5f-(w==40?19:21);
            int q;
            if (fabsf(x)<(w==40?11:13) && fabsf(y)<11) {
                float d=label[1] ? fminf(ink(label[0],x+6,y,1,1.85f),ink(label[1],x-6,y,1,1.85f))
                                 : ink(label[0],x,y,2,2.15f);
                q=(int)(7*fminf(1,fmaxf(0,(label[1]?1.65f:1.95f)-d))+0.5f);
            } else {
                q=(original[4*i]*7+127)/255;
            }
            bits|=(uint64_t)(q==7?0:q==0?1:8-q)<<(16+3*i);
        }
        memcpy(block,&bits,8);
    }
}
