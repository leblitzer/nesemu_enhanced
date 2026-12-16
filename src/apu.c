/* apu.c - 2 carrés, triangle, bruit, DMC, séquenceur de trames */
#include <string.h>
#include "nes.h"

APU apu;

#define BUF_SIZE 8192
static int16_t samples[BUF_SIZE];
static int nsamples;

static const uint8_t length_table[32] = {
    10,254,20,2,40,4,80,6,160,8,60,10,14,12,26,14,
    12,16,24,18,48,20,96,22,192,24,72,26,16,28,32,30 };
static const uint8_t duty_table[4][8] = {
    {0,1,0,0,0,0,0,0}, {0,1,1,0,0,0,0,0}, {0,1,1,1,1,0,0,0}, {1,0,0,1,1,1,1,1} };
static const uint8_t tri_table[32] = {
    15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15 };
static const uint16_t noise_table[16] = {
    4,8,16,32,64,96,128,160,202,254,380,508,762,1016,2034,4068 };
static const uint16_t dmc_table[16] = {
    428,380,340,320,286,254,226,214,190,160,142,128,106,84,72,54 };

void apu_reset(void)
{
    memset(&apu, 0, sizeof apu);
    apu.noise.shift = 1;
    apu.noise.period = noise_table[0];
    apu.dmc.period = dmc_table[0];
    apu.dmc.start = 0xC000;
    apu.dmc.len = 1;
    apu.dmc.silence = true;
    apu.dmc.bits = 8;
    nsamples = 0;
}

static void envelope(bool *start, uint8_t *div, uint8_t *decay, uint8_t vol, bool loop)
{
    if (*start) {
        *start = false;
        *decay = 15;
        *div = vol;
    } else if (*div == 0) {
        *div = vol;
        if (*decay) (*decay)--;
        else if (loop) *decay = 15;
    } else {
        (*div)--;
    }
}

static int sweep_target(const Pulse *p, int ch)
{
    int delta = p->period >> p->sweep_shift;
    if (p->sweep_neg) delta = -delta - (ch == 0);
    int t = p->period + delta;
    return t < 0 ? 0 : t;
}

static void quarter_frame(void)
{
    for (int i = 0; i < 2; i++) {
        Pulse *p = &apu.pulse[i];
        envelope(&p->env_start, &p->env_div, &p->env_decay, p->volume, p->halt);
    }
    Noise *n = &apu.noise;
    envelope(&n->env_start, &n->env_div, &n->env_decay, n->volume, n->halt);
    Triangle *t = &apu.tri;
    if (t->reload_flag) t->linear = t->linear_reload;
    else if (t->linear) t->linear--;
    if (!t->halt) t->reload_flag = false;
}

static void half_frame(void)
{
    for (int i = 0; i < 2; i++) {
        Pulse *p = &apu.pulse[i];
        if (p->length && !p->halt) p->length--;
        if (p->sweep_div == 0 && p->sweep_en && p->sweep_shift &&
            p->period >= 8 && sweep_target(p, i) <= 0x7FF)
            p->period = sweep_target(p, i);
        if (p->sweep_div == 0 || p->sweep_reload) {
            p->sweep_div = p->sweep_period;
            p->sweep_reload = false;
        } else {
            p->sweep_div--;
        }
    }
    if (apu.tri.length && !apu.tri.halt) apu.tri.length--;
    if (apu.noise.length && !apu.noise.halt) apu.noise.length--;
}

static void frame_sequencer(void)
{
    if (apu.reset_delay && --apu.reset_delay == 0) {
        apu.frame_cycle = 0;
        if (apu.five_step) { quarter_frame(); half_frame(); }
        return;
    }
    uint32_t c = ++apu.frame_cycle;
    if (c == 7457 || c == 22371) quarter_frame();
    else if (c == 14913) { quarter_frame(); half_frame(); }
    if (!apu.five_step) {
        if (c >= 29828 && !apu.irq_inhibit) apu.frame_irq = true;
        if (c == 29829) { quarter_frame(); half_frame(); }
        if (c >= 29830) apu.frame_cycle = 0;
    } else {
        if (c == 37281) { quarter_frame(); half_frame(); }
        if (c >= 37282) apu.frame_cycle = 0;
    }
}

static void dmc_fill(void)
{
    DMC *d = &apu.dmc;
    if (d->buffer_full || !d->remaining) return;
    d->buffer = bus_read(d->addr);
    bus.dmc_stall += 4;
    d->buffer_full = true;
    d->addr = d->addr == 0xFFFF ? 0x8000 : d->addr + 1;
    if (--d->remaining == 0) {
        if (d->loop) { d->addr = d->start; d->remaining = d->len; }
        else if (d->irq_en) d->irq_flag = true;
    }
}

static void dmc_tick(void)
{
    DMC *d = &apu.dmc;
    dmc_fill();
    if (d->timer) { d->timer--; return; }
    d->timer = d->period - 1;
    if (!d->silence) {
        if (d->shift & 1) { if (d->level <= 125) d->level += 2; }
        else if (d->level >= 2) d->level -= 2;
    }
    d->shift >>= 1;
    if (--d->bits == 0) {
        d->bits = 8;
        d->silence = !d->buffer_full;
        if (d->buffer_full) { d->shift = d->buffer; d->buffer_full = false; }
    }
}

static int pulse_out(const Pulse *p, int ch)
{
    if (!p->length || p->period < 8 || sweep_target(p, ch) > 0x7FF) return 0;
    if (!duty_table[p->duty][p->seq]) return 0;
    return p->constant ? p->volume : p->env_decay;
}

static double mix(void)
{
    int p = pulse_out(&apu.pulse[0], 0) + pulse_out(&apu.pulse[1], 1);
    int t = tri_table[apu.tri.seq];
    int n = 0;
    if (apu.noise.length && !(apu.noise.shift & 1))
        n = apu.noise.constant ? apu.noise.volume : apu.noise.env_decay;
    int d = apu.dmc.level;
    double out = 0;
    if (p) out += 95.88 / (8128.0 / p + 100);
    double tnd = t / 8227.0 + n / 12241.0 + d / 22638.0;
    if (tnd > 0) out += 159.79 / (1.0 / tnd + 100);
    return out;
}

void apu_tick(void)
{
    frame_sequencer();

    Triangle *t = &apu.tri;
    if (t->timer) t->timer--;
    else {
        t->timer = t->period;
        if (t->length && t->linear && t->period >= 2) t->seq = (t->seq + 1) & 31;
    }
    if (cpu.cycles & 1) {
        for (int i = 0; i < 2; i++) {
            Pulse *p = &apu.pulse[i];
            if (p->timer) p->timer--;
            else { p->timer = p->period; p->seq = (p->seq + 1) & 7; }
        }
    }
    Noise *n = &apu.noise;
    if (n->timer) n->timer--;
    else {
        n->timer = n->period - 1;
        int fb = (n->shift ^ (n->shift >> (n->mode ? 6 : 1))) & 1;
        n->shift = (n->shift >> 1) | (fb << 14);
    }
    dmc_tick();

    /* rééchantillonnage : moyenne puis filtres comme sur la console */
    apu.acc += mix();
    apu.acc_n++;
    apu.sample_clock += SAMPLE_RATE;
    if (apu.sample_clock >= CPU_HZ) {
        apu.sample_clock -= CPU_HZ;
        double s = apu.acc / apu.acc_n;
        apu.acc = 0;
        apu.acc_n = 0;
        apu.hp1_out = 0.996039 * (apu.hp1_out + s - apu.hp1_in);      /* 90 Hz */
        apu.hp1_in = s;
        apu.hp2_out = 0.940 * (apu.hp2_out + apu.hp1_out - apu.hp2_in); /* 440 Hz */
        apu.hp2_in = apu.hp1_out;
        apu.lp_out += 0.815 * (apu.hp2_out - apu.lp_out);              /* 14 kHz */
        double v = apu.lp_out * 40000;
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        if (nsamples < BUF_SIZE) samples[nsamples++] = (int16_t)v;
    }
}

int apu_drain(int16_t *out, int max)
{
    int n = nsamples < max ? nsamples : max;
    memcpy(out, samples, n * sizeof *out);
    nsamples = 0;
    return n;
}

uint8_t apu_read_status(void)
{
    uint8_t r = (apu.pulse[0].length > 0) | (apu.pulse[1].length > 0) << 1 |
                (apu.tri.length > 0) << 2 | (apu.noise.length > 0) << 3 |
                (apu.dmc.remaining > 0) << 4 | apu.frame_irq << 6 | apu.dmc.irq_flag << 7;
    apu.frame_irq = false;
    return r;
}

void apu_write(uint16_t addr, uint8_t v)
{
    Pulse *p = &apu.pulse[(addr >> 2) & 1];
    Triangle *t = &apu.tri;
    Noise *n = &apu.noise;
    DMC *d = &apu.dmc;
    switch (addr) {
    case 0x4000: case 0x4004:
        p->duty = v >> 6;
        p->halt = v & 0x20;
        p->constant = v & 0x10;
        p->volume = v & 15;
        break;
    case 0x4001: case 0x4005:
        p->sweep_en = v & 0x80;
        p->sweep_period = (v >> 4) & 7;
        p->sweep_neg = v & 8;
        p->sweep_shift = v & 7;
        p->sweep_reload = true;
        break;
    case 0x4002: case 0x4006: p->period = (p->period & 0x700) | v; break;
    case 0x4003: case 0x4007:
        p->period = (p->period & 0xFF) | ((v & 7) << 8);
        if (p->enabled) p->length = length_table[v >> 3];
        p->seq = 0;
        p->env_start = true;
        break;
    case 0x4008: t->halt = v & 0x80; t->linear_reload = v & 0x7F; break;
    case 0x400A: t->period = (t->period & 0x700) | v; break;
    case 0x400B:
        t->period = (t->period & 0xFF) | ((v & 7) << 8);
        if (t->enabled) t->length = length_table[v >> 3];
        t->reload_flag = true;
        break;
    case 0x400C: n->halt = v & 0x20; n->constant = v & 0x10; n->volume = v & 15; break;
    case 0x400E: n->mode = v & 0x80; n->period = noise_table[v & 15]; break;
    case 0x400F:
        if (n->enabled) n->length = length_table[v >> 3];
        n->env_start = true;
        break;
    case 0x4010:
        d->irq_en = v & 0x80;
        d->loop = v & 0x40;
        d->period = dmc_table[v & 15];
        if (!d->irq_en) d->irq_flag = false;
        break;
    case 0x4011: d->level = v & 0x7F; break;
    case 0x4012: d->start = 0xC000 + v * 64; break;
    case 0x4013: d->len = v * 16 + 1; break;
    case 0x4015:
        for (int i = 0; i < 2; i++) {
            apu.pulse[i].enabled = v & (1 << i);
            if (!apu.pulse[i].enabled) apu.pulse[i].length = 0;
        }
        t->enabled = v & 4;  if (!t->enabled) t->length = 0;
        n->enabled = v & 8;  if (!n->enabled) n->length = 0;
        d->irq_flag = false;
        if (!(v & 0x10)) d->remaining = 0;
        else if (!d->remaining) { d->addr = d->start; d->remaining = d->len; }
        break;
    case 0x4017:
        apu.five_step = v & 0x80;
        apu.irq_inhibit = v & 0x40;
        if (apu.irq_inhibit) apu.frame_irq = false;
        apu.reset_delay = (cpu.cycles & 1) ? 4 : 3;
        break;
    }
}
