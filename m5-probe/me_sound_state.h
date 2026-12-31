/* State of the Media Engine's mixer instance (me_sound.h), included by
   sound_bus.h in place of its own globals. One allocation of whole 64-byte
   lines: the ME writes it through its cache, and no main-CPU data shares a
   line with it. The output ring and its indices are uncached and shared. */
typedef struct {
    uint8_t regs[0x120];
    SndChannel ch[SND_CHANNELS];
    SndCapture cap[2];
    uint64_t time;
    uint32_t samples, starts, capture_starts, writes, capture_unsupported, block_steps;
} __attribute__((aligned(64))) MeSndState;
static MeSndState *me_st;
static int16_t *me_ring;
static MeSndShared *me_sh;
#define snd_regs (me_st->regs)
#define snd_ch (me_st->ch)
#define snd_cap (me_st->cap)
#define snd_time (me_st->time)
#define snd_samples (me_st->samples)
#define snd_starts (me_st->starts)
#define snd_capture_starts (me_st->capture_starts)
#define snd_writes (me_st->writes)
#define snd_capture_unsupported (me_st->capture_unsupported)
#define snd_block_steps (me_st->block_steps)
#define snd_ring (me_ring)
#define snd_ring_write (me_sh->ring_write)
#define snd_ring_read (me_sh->ring_read)
