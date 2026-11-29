/* Native Paula: the four DMA audio channels, mixed straight to SDL.
 * No chip emulation at register level beyond what the game programs: location/length/period/volume
 * per channel, DMA enable bits and the per-channel "block finished" interrupts. Sample playback is
 * driven by the emulated clock (see audio_run, called from rt_poll). */
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rt/rt.h"
#include "hw.h"

#define RATE 44100
#define CCPS 3546895.0                 /* PAL colour clocks per second: period units */
#define STEP (CCPS / RATE)

typedef struct {
    int active;
    uint32_t ptr, rem;                 /* current word address, words left in the block */
    int phase;                         /* 0 = high byte of the word, 1 = low byte */
    int cur;                           /* current signed sample */
    double pc;                         /* colour clocks left of the current sample */
} chan;

void ev(const char *fmt, ...);
static int ev_budget GSTATE = 4000;      /* audio lines in walker.log (bug reports) */
static chan ch[4] GSTATE;
static SDL_AudioDeviceID dev;
static int dev_started;
static FILE *wav;
static uint32_t wav_samples;
static double at GSTATE;                      /* audio clock, seconds */
int audio_volume = 100;                /* master volume 0..100 (walker.ini volume=, Ctrl+Up/Down) */
unsigned audio_underruns, audio_dropped;   /* for walker.log */
int audio_mute;                        /* set by main while fast-forwarding: no output */

static const int regbase[4] = { 0x0A0, 0x0B0, 0x0C0, 0x0D0 };
#define A_LCH(c) CR(regbase[c] + 0)
#define A_LCL(c) CR(regbase[c] + 2)
#define A_LEN(c) CR(regbase[c] + 4)
#define A_PER(c) CR(regbase[c] + 6)
#define A_VOL(c) CR(regbase[c] + 8)

static uint32_t lc(int c) { return (((uint32_t)A_LCH(c) << 16) | A_LCL(c)) & ADDR_MASK & ~1u; }
static uint32_t len_words(int c) { return A_LEN(c) ? A_LEN(c) : 65536u; }
static double period(int c) { unsigned p = A_PER(c); return p < 113 ? 113 : p; }

static void fetch(int c)
{
    ch[c].cur = (int8_t)MEM[(ch[c].ptr + ch[c].phase) & ADDR_MASK];
}

static void start(int c)
{
    ch[c].active = 1;
    ch[c].ptr = lc(c);
    ch[c].rem = len_words(c);
    ch[c].phase = 0;
    ch[c].pc = period(c);
    fetch(c);
    if (hw_trace) fprintf(stderr, "audio: t=%.2f ch%d start $%06X len %u per %u vol %u\n", (double)rt_cyc / 7093790.0, c, ch[c].ptr, (unsigned)ch[c].rem, A_PER(c), A_VOL(c));
    if (ev_budget > 0) { ev_budget--; ev("audio ch%d start $%06X len %u per %u vol %u", c, ch[c].ptr, (unsigned)ch[c].rem, A_PER(c), A_VOL(c)); }
    hw_request_irq(INT_AUD0 + c);      /* the first block was loaded: the player may queue the next one */
}

void audio_dmacon(uint16_t old, uint16_t now)
{
    for (int c = 0; c < 4; c++) {
        int was = (old & 0x200) && (old & (1 << c)), is = (now & 0x200) && (now & (1 << c));
        if (is && !was) start(c);
        else if (!is && was) { ch[c].active = 0; if (ev_budget > 0) { ev_budget--; ev("audio ch%d stopped", c); } if (hw_trace) fprintf(stderr, "audio: t=%.2f ch%d STOP (dma off)\n", (double)rt_cyc / 7093790.0, c); }
    }
}

static void advance(int c)
{
    chan *k = &ch[c];
    if (++k->phase == 2) {
        k->phase = 0;
        k->ptr = (k->ptr + 2) & ADDR_MASK;
        if (--k->rem == 0) {
            k->ptr = lc(c);
            k->rem = len_words(c);
            hw_request_irq(INT_AUD0 + c);
        }
    }
    fetch(c);
}

static int16_t outbuf[4096 * 2];
static int outn;

static void flush_out(void)
{
    if (!outn) return;
    if (wav) { fwrite(outbuf, 4, outn, wav); wav_samples += outn; }
    if (dev && !audio_mute) {
        Uint32 queued = SDL_GetQueuedAudioSize(dev);
        /* The mix is produced in step with the game clock, which follows the wall clock - so the device would
         * always be about to run dry. A cushion of silence (80 ms) in front of the sound absorbs the host's
         * scheduling jitter; it is put back whenever the device did run dry. */
        if (!dev_started || queued == 0) {
            if (dev_started) audio_underruns++;                            /* the device ran dry: an audible gap */
            static int16_t cushion[RATE / 12 * 2];
            SDL_QueueAudio(dev, cushion, sizeof cushion);
            queued += sizeof cushion;
        }
        if (queued < RATE * 4 / 5) SDL_QueueAudio(dev, outbuf, outn * 4);   /* <= 0.2 s queued */
        else audio_dropped++;
        if (!dev_started) { dev_started = 1; SDL_PauseAudioDevice(dev, 0); }
    }
    outn = 0;
}

void audio_run(double now)
{
    if (!dev && !wav) { at = now; return; }
    if (at == 0) at = now;
    double dt = now - at;
    if (dt < 0) { at = now; return; }
    long n = (long)(dt * RATE);
    if (n > RATE * 20L) n = RATE * 20L;       /* e.g. the host was suspended */
    for (long i = 0; i < n; i++) {
        int v[4];
        for (int c = 0; c < 4; c++) {
            chan *k = &ch[c];
            if (!k->active) { v[c] = 0; continue; }
            k->pc -= STEP;
            while (k->pc <= 0) { k->pc += period(c); advance(c); }
            unsigned vol = A_VOL(c) & 0x7F;
            v[c] = k->cur * (int)(vol > 64 ? 64 : vol);
        }
        /* Amiga panning: channels 0 and 3 left, 1 and 2 right; a little crossfeed for headphones */
        int l = v[0] + v[3], r = v[1] + v[2];
        int L = l * 3 / 4 + r / 4, R = r * 3 / 4 + l / 4;
        L = L * 3 / 2 * audio_volume / 100; R = R * 3 / 2 * audio_volume / 100;
        if (L > 32767) L = 32767;
        if (L < -32768) L = -32768;
        if (R > 32767) R = 32767;
        if (R < -32768) R = -32768;
        outbuf[outn * 2] = (int16_t)L; outbuf[outn * 2 + 1] = (int16_t)R;
        if (++outn == 4096) flush_out();
    }
    flush_out();
    at += (double)n / RATE;
}

static void wav_close(void)
{
    if (!wav) return;
    uint32_t data = wav_samples * 4, riff = 36 + data, rate = RATE, brate = RATE * 4;
    uint16_t fmt = 1, chn = 2, bits = 16, align = 4;
    uint32_t sixteen = 16;
    fseek(wav, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, wav); fwrite(&riff, 4, 1, wav); fwrite("WAVEfmt ", 1, 8, wav);
    fwrite(&sixteen, 4, 1, wav); fwrite(&fmt, 2, 1, wav); fwrite(&chn, 2, 1, wav);
    fwrite(&rate, 4, 1, wav); fwrite(&brate, 4, 1, wav); fwrite(&align, 2, 1, wav); fwrite(&bits, 2, 1, wav);
    fwrite("data", 1, 4, wav); fwrite(&data, 4, 1, wav);
    fclose(wav);
    wav = NULL;
}

/* open_device: play through SDL; wav_path: also (or only) write the mix to a WAV file (tests) */
void audio_init(int open_device, const char *wav_path)
{
    if (open_device && SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) {
        SDL_AudioSpec want, have;
        SDL_zero(want);
        want.freq = RATE; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
        dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (!dev) fprintf(stderr, "audio: %s\n", SDL_GetError());
    }
    if (wav_path) {
        wav = fopen(wav_path, "wb");
        if (wav) { char hdr[44] = { 0 }; fwrite(hdr, 1, 44, wav); atexit(wav_close); }
    }
}

/* after a load (state.c): drop what was queued for the abandoned timeline */
void audio_after_load(void)
{
    outn = 0;
    if (dev) SDL_ClearQueuedAudio(dev);
}

/* debugging: where the four channels are */
void audio_dump_state(void)
{
    for (int c = 0; c < 4; c++)
        fprintf(stderr, "audio ch%d: active %d ptr $%06X rem %u phase %d  regs LC $%06X LEN %u PER %u VOL %u\n", c, ch[c].active, ch[c].ptr,
                (unsigned)ch[c].rem, ch[c].phase, lc(c), (unsigned)A_LEN(c), A_PER(c), A_VOL(c));
}
