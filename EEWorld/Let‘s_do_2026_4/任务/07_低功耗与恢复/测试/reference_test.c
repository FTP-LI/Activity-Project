/* Portable unit tests only, no HAL, USB enumeration or sleep instrumentation. */
#include <assert.h>
#include <stdio.h>
#include "bringup_ref.h"
#include "mic_pcm.h"
#include "uac1_mic.h"
#include "rate_ref.h"
#include "gain_ref.h"
#include "stream_ref.h"

static void descriptors(bool dual, bool controls)
{
    uint8_t b[UAC_MAX_CONFIG];
    size_t n=uac_config(b,sizeof b,dual,controls,0x80,50);
    assert(n==(size_t)(100 + 3*dual + 9*controls) && n==b[2] && b[3]==0 && b[4]==2);
    assert(uac_config(b,n-1,dual,controls,0x80,50)==0);
    assert(b[23]==(controls ? 39 : 30));
    size_t offset=0;
    unsigned seen=0;
    uint8_t iface=0xff;
    while (offset<n) {
        const uint8_t *d=b+offset;
        assert(d[0]>=2 && offset+d[0]<=n);
        if (d[1]==4) {
            iface=d[2];
            if (iface==1 && d[3]==0) { assert(d[4]==0); seen|=1; }
            if (iface==1 && d[3]==1) { assert(d[4]==1); seen|=2; }
        } else if (d[1]==0x24 && iface==0 && d[2]==6) {
            assert(controls && d[3]==2 && d[4]==1 && d[6]==3); seen|=4;
        } else if (d[1]==0x24 && iface==0 && d[2]==3) {
            assert(d[3]==3 && d[7]==(controls ? 2 : 1)); seen|=8;
        } else if (d[1]==0x24 && iface==1 && d[2]==2) {
            assert(d[4]==1 && d[5]==2 && d[6]==16 && d[7]==(dual ? 2 : 1));
            uint32_t rate=0;
            assert(rate_decode(d+8,3,&rate) && rate==16000);
            if (dual) assert(rate_decode(d+11,3,&rate) && rate==48000);
            seen|=16;
        } else if (d[1]==5) {
            assert(d[2]==0x81 && d[3]==5 && d[4]==(dual ? 98 : 34) && !d[5] && d[6]==1); seen|=32;
        } else if (d[1]==0x25) { assert(d[3]==(uint8_t)dual); seen|=64; }
        offset+=d[0];
    }
    assert(offset==n && seen==(controls ? 127u : 123u));
}

int main(void)
{
    uint32_t last=0xfffffff0u;
    assert(!led_due(483,&last) && led_due(484,&last));
    assert(sizeof greeting-1==32);
    uint32_t slots[]={0x7fffff00,0xabcdef00,0x80000000,0,0xffffff00,0};
    assert(mic_unpack(slots[0])==8388607 && mic_unpack(slots[2])==-8388608);
    assert(mic_unpack(slots[4])==-1 && mic_unpack(0)==0);
    assert(mic_s16(8388607)==32767 && mic_s16(-8388608)==-32768);
    puts("PASS B1/B2 tick wrap, greeting length, signed 24-bit conversion");

    MicFifo f={0};
    int32_t src[MIC_FIFO_CAP],dst[MIC_FIFO_CAP];
    for (int i=0;i<MIC_FIFO_CAP;++i) src[i]=i;
    assert(mic_push(&f,src,MIC_FIFO_CAP)==MIC_FIFO_CAP && mic_push(&f,src,1)==0);
    assert(mic_pop(&f,dst,800)==800 && mic_push(&f,src,800)==800);
    assert(mic_pop(&f,dst,MIC_FIFO_CAP)==MIC_FIFO_CAP && mic_pop(&f,dst,1)==0);
    for (int i=0;i<MIC_FIFO_CAP;++i) assert(dst[i]==(i+800)%MIC_FIFO_CAP);
    mic_clear(&f); assert(!f.head && !f.used);
    descriptors(false,false); descriptors(true,false); descriptors(true,true); descriptors(false,true);
    puts("PASS B3 FIFO and four UAC1 descriptor layouts");

    uint32_t hz=16000;
    uint8_t p[3];
    rate_encode(48000,p);
    assert(rate_decode(p,3,&hz) && hz==48000);
    rate_encode(44100,p);
    assert(!rate_decode(p,3,&hz) && !rate_decode(p,2,&hz) && hz==48000);
    rate_encode(16000,p);
    assert(rate_decode(p,3,&hz) && hz==16000);
    MicLevel s=level_default();
    assert(level_apply(&s,2560000)==10000);
    uint8_t minus6[]={0,0xfa}, on=1, off=0, bad[]={0,1};
    assert(level_set(&s,2,minus6,2) && level_apply(&s,2560000)==5012);
    assert(!level_set(&s,2,bad,2) && !level_set(&s,2,minus6,1));
    assert(level_set(&s,1,&on,1) && level_apply(&s,2560000)==0);
    assert(level_set(&s,1,&off,1) && level_apply(&s,-2560000)==-5012);
    assert(level_get(&s,2,0x81,p)==2 && p[0]==0 && p[1]==0xfa);
    assert(level_get(&s,2,0x82,p)==2 && p[1]==0xd0);
    assert(level_get(&s,2,0x83,p)==2 && p[1]==0);
    assert(level_get(&s,2,0x84,p)==2 && p[1]==1);
    puts("PASS A2/A3 rate, range, level and mute");

    StreamState st={.configured=true,.wanted_hz=16000};
    assert(stream_next(&st)==STREAM_IDLE);
    st.alt1=true; assert(stream_next(&st)==STREAM_START);
    st.running=true; st.actual_hz=16000; assert(stream_next(&st)==STREAM_KEEP);
    st.wanted_hz=48000; assert(stream_next(&st)==STREAM_STOP);
    st.running=false; assert(stream_next(&st)==STREAM_START);
    st.running=true; st.actual_hz=48000;
    st.suspended=true; assert(stream_next(&st)==STREAM_STOP);
    st.running=false; assert(stream_next(&st)==STREAM_IDLE);
    st.suspended=false; assert(stream_next(&st)==STREAM_START);
    st.alt1=false; st.suspended=true; assert(stream_next(&st)==STREAM_IDLE);
    st.suspended=false; assert(stream_next(&st)==STREAM_IDLE);
    st.alt1=true; st.configured=false; assert(stream_next(&st)==STREAM_IDLE);
    st.fault=true; assert(stream_next(&st)==STREAM_FAULT);
    puts("PASS A1 state transitions (simulation)");
    return 0;
}
