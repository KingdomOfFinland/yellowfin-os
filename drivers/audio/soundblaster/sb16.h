#ifndef SB16_H
#define SB16_H

#include "pci.h"   /* only for the u8/u16/u32 typedefs */

int  sb16_init(void);                 /* 1 = SB16 found; safe to call twice */
u16  sb16_base(void);                 /* I/O base, 0 if none */
u8   sb16_dsp_major(void);
u8   sb16_dsp_minor(void);

/* Blocking playback of 8-bit unsigned mono PCM, len <= 65536, 4000..44100 Hz. */
int  sb16_play_u8(const u8 *pcm, u32 len, u32 rate);

/* Square-wave test tone. */
int  sb16_beep(u32 hz, u32 ms);

/* Streamed playback of a whole .wav that is already in RAM.
 * PCM 8/16-bit, mono/stereo, 5000..44100 Hz. Uses IRQ 5 + auto-init DMA.
 * Returns 0 on success, <0 on error (-1 no card, -2 not a wav, -3 unsupported
 * format, -4 card not on IRQ5/DMA5, -5 already playing). */
int  sb16_play_wav(const u8 *file, u32 size);
int  sb16_stream_active(void);      /* 1 while playing */
u32  sb16_stream_left(void);        /* source bytes not yet queued */
void sb16_stop(void);

#endif