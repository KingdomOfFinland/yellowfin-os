/*
 * Sound Blaster 16 driver, step 1: detect + polled 8-bit mono playback.
 * No IRQ needed: completion is read from mixer register 0x82.
 */
#include "sb16.h"
#include "timer.h"

extern void idt_set_gate(int n, unsigned int handler);
void sb16_irq(void);
extern void sb16_irq5_stub(void);

/* IRQ 5 entry stub (same shape as irq0_stub in isr.asm). */
__asm__(
    ".text\n"
    ".globl sb16_irq5_stub\n"
    "sb16_irq5_stub:\n"
    "    pushal\n"
    "    cld\n"
    "    call sb16_irq\n"
    "    movb $0x20, %al\n"
    "    outb %al, $0x20\n"
    "    popal\n"
    "    iretl\n"
);

static inline void sb_outb(u16 p, u8 v)
{
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(p));
}

static inline u8 sb_inb(u16 p)
{
    u8 v;
    __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(p));
    return v;
}

static void sb_delay(void)
{
    int i;
    for (i = 0; i < 8; i++)
        sb_inb(0x80);                      /* ~1 us per read on ISA-timed port */
}

static u16 sb_base = 0;
static u8  sb_major = 0, sb_minor = 0;

/* 64 KB, 64K-aligned so a transfer never crosses an ISA DMA page.
 * It lives in the kernel .bss (far below 16 MB) and is cleared at boot. */
static u8 dma_buf[65536] __attribute__((aligned(65536)));

static int dsp_reset(u16 base)
{
    int i;
    u32 t;

    sb_outb(base + 6, 1);
    for (i = 0; i < 10; i++)
        sb_delay();
    sb_outb(base + 6, 0);

    for (t = 0; t < 100000; t++) {
        if (sb_inb(base + 0xE) & 0x80)
            return sb_inb(base + 0xA) == 0xAA;
    }
    return 0;
}

static int dsp_write(u8 v)
{
    u32 t;
    for (t = 0; t < 100000; t++) {
        if (!(sb_inb(sb_base + 0xC) & 0x80)) {
            sb_outb(sb_base + 0xC, v);
            return 1;
        }
    }
    return 0;
}

static int dsp_read(void)
{
    u32 t;
    for (t = 0; t < 100000; t++) {
        if (sb_inb(sb_base + 0xE) & 0x80)
            return sb_inb(sb_base + 0xA);
    }
    return -1;
}

static void mixer_write(u8 reg, u8 val)
{
    sb_outb(sb_base + 4, reg);
    sb_outb(sb_base + 5, val);
}

static u8 mixer_read(u8 reg)
{
    sb_outb(sb_base + 4, reg);
    return sb_inb(sb_base + 5);
}

int sb16_init(void)
{
    u32 a = (u32)dma_buf;
    u16 base;

    if (sb_base)
        return 1;

    /* ISA DMA needs a 64K-aligned buffer below 16 MB. */
    if ((a & 0xFFFFu) || a + sizeof(dma_buf) > 0x1000000u)
        return 0;

    for (base = 0x220; base <= 0x280; base += 0x10) {
        int major, minor;

        if (!dsp_reset(base))
            continue;

        sb_base = base;
        if (!dsp_write(0xE1)) {
            sb_base = 0;
            continue;
        }

        major = dsp_read();
        minor = dsp_read();
        if (major < 4) {                   /* not an SB16 */
            sb_base = 0;
            continue;
        }

        sb_major = (u8)major;
        sb_minor = (u8)minor;

        mixer_write(0x22, 0xFF);           /* master volume */
        mixer_write(0x04, 0xFF);           /* voice volume  */
        dsp_write(0xD1);                   /* speaker on    */
        return 1;
    }
    return 0;
}

u16 sb16_base(void)      { return sb_base; }
u8  sb16_dsp_major(void) { return sb_major; }
u8  sb16_dsp_minor(void) { return sb_minor; }

/* Play len bytes already in dma_buf on 8-bit DMA channel 1. */
static volatile int sb_streaming = 0;

static int start_dma(u32 len, u32 rate)
{
    if (sb_streaming)
        return 0;

    u32 phys = (u32)dma_buf;
    u32 n = len - 1;
    u32 limit;

    sb_outb(0x0A, 0x05);                   /* mask channel 1        */
    sb_outb(0x0C, 0x00);                   /* clear flip-flop       */
    sb_outb(0x0B, 0x49);                   /* single, mem->dev, ch1 */
    sb_outb(0x02, (u8)(phys & 0xFF));
    sb_outb(0x02, (u8)((phys >> 8) & 0xFF));
    sb_outb(0x83, (u8)((phys >> 16) & 0xFF));
    sb_outb(0x03, (u8)(n & 0xFF));
    sb_outb(0x03, (u8)((n >> 8) & 0xFF));
    sb_outb(0x0A, 0x01);                   /* unmask channel 1      */

    dsp_write(0x41);                       /* output sample rate    */
    dsp_write((u8)(rate >> 8));
    dsp_write((u8)(rate & 0xFF));
    dsp_write(0x14);                       /* 8-bit single-cycle    */
    dsp_write((u8)(n & 0xFF));
    dsp_write((u8)((n >> 8) & 0xFF));

    /* 100 Hz ticks: clip duration + 0.5 s slack */
    limit = timer_ticks() + (len * 100u) / rate + 50u;

    while ((int)(timer_ticks() - limit) < 0) {
        if (mixer_read(0x82) & 1) {        /* 8-bit IRQ pending */
            sb_inb(sb_base + 0xE);         /* acknowledge */
            return 1;
        }
    }
    return 0;                              /* timed out */
}

int sb16_play_u8(const u8 *pcm, u32 len, u32 rate)
{
    u32 i;

    if (!sb_base || !pcm || !len || len > sizeof(dma_buf) ||
        rate < 4000 || rate > 44100)
        return 0;

    for (i = 0; i < len; i++)
        dma_buf[i] = pcm[i];

    return start_dma(len, rate);
}

int sb16_beep(u32 hz, u32 ms)
{
    const u32 rate = 22050;
    u32 len, half, i;

    if (!sb_base || hz < 50 || hz > 8000)
        return 0;

    len = rate * ms / 1000;
    if (len > sizeof(dma_buf))
        len = sizeof(dma_buf);
    if (!len)
        return 0;

    half = rate / hz / 2;
    if (!half)
        half = 1;

    for (i = 0; i < len; i++)
        dma_buf[i] = ((i / half) & 1) ? 0xA0 : 0x60;

    return start_dma(len, rate);
}


/* ------------------------------------------------------------------ */
/* Streamed .wav playback: 16-bit stereo auto-init DMA, ch5, IRQ 5     */
/* ------------------------------------------------------------------ */

#define HALF_WORDS   8192u                 /* 16-bit words per half = 16 KB */
#define HALF_FRAMES  (HALF_WORDS / 2)      /* stereo frames per half        */

static const u8 *volatile s_data;
static volatile u32 s_left;
static u32 s_fsz;                          /* source bytes per frame */
static u32 s_ch, s_bits;
static volatile u32 s_irq, s_tail;

static u32 rd16(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8); }
static u32 rd32(const u8 *p) { return rd16(p) | (rd16(p + 2) << 16); }

static int wav_parse(const u8 *f, u32 size, const u8 **pcm, u32 *pcm_len,
                     u32 *ch, u32 *bits, u32 *rate)
{
    u32 pos = 12;
    int have_fmt = 0;

    if (size < 44 || f[0] != 'R' || f[1] != 'I' || f[2] != 'F' || f[3] != 'F' ||
        f[8] != 'W' || f[9] != 'A' || f[10] != 'V' || f[11] != 'E')
        return -2;

    while (pos + 8 <= size) {
        u32 csz = rd32(f + pos + 4);
        const u8 *c = f + pos + 8;
        u32 avail = size - (pos + 8);

        if (f[pos] == 'f' && f[pos+1] == 'm' && f[pos+2] == 't' && f[pos+3] == ' ') {
            u32 tag;
            if (csz < 16 || avail < 16)
                return -2;
            tag = rd16(c);
            if (tag != 1 && tag != 0xFFFE)  /* PCM or extensible */
                return -3;
            *ch   = rd16(c + 2);
            *rate = rd32(c + 4);
            *bits = rd16(c + 14);
            have_fmt = 1;
        } else if (f[pos] == 'd' && f[pos+1] == 'a' && f[pos+2] == 't' && f[pos+3] == 'a') {
            if (!have_fmt)
                return -2;
            *pcm = c;
            *pcm_len = (csz > avail) ? avail : csz;   /* tolerate bad sizes */
            if ((*ch != 1 && *ch != 2) || (*bits != 8 && *bits != 16) ||
                *rate < 5000 || *rate > 44100)
                return -3;
            return 0;
        }

        if (csz > size)                    /* corrupt chunk size */
            return -2;
        pos += 8 + csz + (csz & 1);
    }
    return -2;
}

/* Convert the next HALF_FRAMES frames to 16-bit stereo; pad with silence. */
static void fill_half(short *dst)
{
    u32 f;
    for (f = 0; f < HALF_FRAMES; f++) {
        short l = 0, r = 0;

        if (s_left >= s_fsz) {
            const u8 *p = s_data;
            if (s_bits == 16) {
                l = (short)(u16)rd16(p);
                r = (s_ch == 2) ? (short)(u16)rd16(p + 2) : l;
            } else {
                l = (short)(((int)p[0] - 128) << 8);
                r = (s_ch == 2) ? (short)(((int)p[1] - 128) << 8) : l;
            }
            s_data = p + s_fsz;
            s_left -= s_fsz;
        } else {
            s_left = 0;
        }
        dst[2 * f]     = l;
        dst[2 * f + 1] = r;
    }
}

/* Called from the IRQ 5 stub; EOI is sent by the stub. */
void sb16_irq(void)
{
    u8 st = mixer_read(0x82);

    if (st & 2) sb_inb(sb_base + 0xF);     /* ack 16-bit */
    if (st & 1) sb_inb(sb_base + 0xE);     /* ack 8-bit  */

    if (!sb_streaming || !(st & 3))
        return;

    if (s_left == 0) {
        if (++s_tail >= 2) {               /* last real data has been played */
            dsp_write(0xD5);               /* pause 16-bit DMA */
            sb_outb(0xD4, 0x05);           /* mask DMA ch5 */
            sb_streaming = 0;
            return;
        }
    }

    fill_half((short *)dma_buf + (s_irq & 1) * HALF_WORDS);
    s_irq++;
}

int sb16_stream_active(void) { return sb_streaming; }
u32  sb16_stream_left(void)  { return s_left; }

void sb16_stop(void)
{
    if (!sb_base)
        return;

    sb_streaming = 0;
    sb_outb(0xD4, 0x05);                   /* mask DMA ch5 */
    dsp_reset(sb_base);                    /* halts any DSP transfer */
    dsp_write(0xD1);                       /* speaker back on */
    sb_outb(0x21, (u8)(sb_inb(0x21) | 0x20));   /* mask IRQ 5 */
}

int sb16_play_wav(const u8 *file, u32 size)
{
    const u8 *pcm;
    u32 pcm_len = 0, ch = 0, bits = 0, rate = 0, phys, words;
    int r;

    if (!sb_base)
        return -1;
    if (sb_streaming)
        return -5;

    r = wav_parse(file, size, &pcm, &pcm_len, &ch, &bits, &rate);
    if (r < 0)
        return r;

    /* we program IRQ 5 and 16-bit DMA 5 only */
    if (!(mixer_read(0x80) & 0x02) || !(mixer_read(0x81) & 0x20))
        return -4;

    s_data = pcm;
    s_left = pcm_len;
    s_ch = ch;
    s_bits = bits;
    s_fsz = ch * (bits / 8);
    s_irq = 0;
    s_tail = 0;

    fill_half((short *)dma_buf);
    fill_half((short *)dma_buf + HALF_WORDS);

    idt_set_gate(37, (unsigned int)sb16_irq5_stub);   /* PIC base 0x20 + 5 */

    phys  = (u32)dma_buf;
    words = 2 * HALF_WORDS;

    sb_streaming = 1;

    sb_outb(0xD4, 0x05);                   /* mask ch5            */
    sb_outb(0xD8, 0x00);                   /* clear flip-flop     */
    sb_outb(0xD6, 0x59);                   /* single, auto-init, mem->dev, ch5 */
    sb_outb(0xC4, (u8)((phys >> 1) & 0xFF));
    sb_outb(0xC4, (u8)((phys >> 9) & 0xFF));
    sb_outb(0x8B, (u8)((phys >> 16) & 0xFE));
    sb_outb(0xC6, (u8)((words - 1) & 0xFF));
    sb_outb(0xC6, (u8)(((words - 1) >> 8) & 0xFF));
    sb_outb(0xD4, 0x01);                   /* unmask ch5          */

    sb_inb(sb_base + 0xF);                 /* clear any stale IRQ */
    sb_outb(0x21, (u8)(sb_inb(0x21) & ~0x20));  /* unmask IRQ 5   */

    dsp_write(0x41);                       /* output sample rate  */
    dsp_write((u8)(rate >> 8));
    dsp_write((u8)(rate & 0xFF));
    dsp_write(0xB6);                       /* 16-bit out, auto-init, FIFO */
    dsp_write(0x30);                       /* stereo, signed      */
    dsp_write((u8)((HALF_WORDS - 1) & 0xFF));
    dsp_write((u8)(((HALF_WORDS - 1) >> 8) & 0xFF));
    return 0;
}