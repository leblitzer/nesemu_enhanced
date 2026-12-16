/* cpu.c - 6502 sans mode décimal, précis au cycle : chaque accès bus = 1 cycle */
#include "nes.h"

CPU cpu;

enum { FC = 1, FZ = 2, FI = 4, FD = 8, FB = 16, FU = 32, FV = 64, FN = 128 };

/* Un cycle CPU = 3 points PPU + 1 cycle APU */
#ifndef PRE
#define PRE 2
#endif
bool cpu_extra;
static void tick_begin(void)
{
    cpu.cycles++;
    if (cpu_extra) return;
    for (int i = 0; i < PRE; i++) ppu_tick();
    apu_tick();
}
static void tick_end(void)
{
    if (cpu_extra) return;
    for (int i = PRE; i < 3; i++) ppu_tick();
}
static void tick(void) { tick_begin(); tick_end(); }

/* Échantillonnage des interruptions : la valeur retenue est celle
 * observée à l'avant-dernier cycle de l'instruction. */
static bool prev_nmi, prev_irq;
static void poll(void)
{
    cpu.do_nmi = prev_nmi;
    cpu.do_irq = prev_irq;
    prev_nmi = cpu.nmi_pending;
    prev_irq = (apu.frame_irq || apu.dmc.irq_flag || cart.irq_flag) && !(cpu.p & FI);
}

uint8_t cpu_read(uint16_t addr)
{
    while (bus.dmc_stall > 0) {   /* cycles volés par le DMA du canal DMC */
        bus.dmc_stall--;
        tick();
    }
    tick_begin();
    uint8_t v = bus_read(addr);
    tick_end();
    poll();
    return v;
}

void cpu_write(uint16_t addr, uint8_t v)
{
    tick_begin();
    bus_write(addr, v);
    tick_end();
    poll();
}

static uint8_t fetch(void) { return cpu_read(cpu.pc++); }
static uint16_t fetch16(void) { uint16_t l = fetch(); return l | (fetch() << 8); }
static void push(uint8_t v) { cpu_write(0x100 | cpu.sp--, v); }
static uint8_t pop(void) { return cpu_read(0x100 | ++cpu.sp); }

static void setzn(uint8_t v)
{
    cpu.p = (cpu.p & ~(FZ | FN)) | (v ? 0 : FZ) | (v & FN);
}
static void setf(int f, bool on) { cpu.p = on ? cpu.p | f : cpu.p & ~f; }

static void interrupt(bool brk)
{
    if (brk) {
        fetch();
    } else {
        cpu_read(cpu.pc);
        cpu_read(cpu.pc);
    }
    push(cpu.pc >> 8);
    push(cpu.pc & 0xFF);
    uint16_t vec = 0xFFFE;
    if (cpu.nmi_pending) {        /* une NMI détourne BRK/IRQ */
        cpu.nmi_pending = false;
        vec = 0xFFFA;
    }
    push((cpu.p & ~FB) | FU | (brk ? FB : 0));
    cpu.p |= FI;
    uint16_t lo = cpu_read(vec);
    cpu.pc = lo | (cpu_read(vec + 1) << 8);
    prev_nmi = cpu.do_nmi = false;
}

void cpu_power(void)
{
    cpu = (CPU){0};
    cpu.p = FI | FU;
    cpu.sp = 0;
    cpu_reset();
}

void cpu_reset(void)
{
    cpu.jammed = false;
    cpu.nmi_pending = false;
    bus.dmc_stall = 0;
    for (int i = 0; i < 5; i++) tick();
    cpu.sp -= 3;
    cpu.p |= FI;
    uint16_t lo = cpu_read(0xFFFC);
    cpu.pc = lo | (cpu_read(0xFFFD) << 8);
    prev_nmi = prev_irq = cpu.do_nmi = cpu.do_irq = false;
}

/* ---- modes d'adressage : renvoient l'adresse effective ---- */
static uint16_t zp(void)  { return fetch(); }
static uint16_t zpi(uint8_t i) { uint8_t a = fetch(); cpu_read(a); return (uint8_t)(a + i); }
static uint16_t ab(void)  { return fetch16(); }

/* indexé : "w" force le cycle factice (écritures et lecture-modification) */
static uint16_t indexed(uint16_t base, uint8_t i, bool w)
{
    uint16_t a = base + i;
    if (w || (a & 0xFF00) != (base & 0xFF00))
        cpu_read((base & 0xFF00) | (a & 0x00FF));
    return a;
}
static uint16_t izx(void)
{
    uint8_t z = fetch();
    cpu_read(z);
    z += cpu.x;
    uint16_t lo = cpu_read(z);
    return lo | (cpu_read((uint8_t)(z + 1)) << 8);
}
static uint16_t izy_base(void)
{
    uint8_t z = fetch();
    uint16_t lo = cpu_read(z);
    return lo | (cpu_read((uint8_t)(z + 1)) << 8);
}

/* ---- opérations ---- */
static void adc(uint8_t v)
{
    unsigned r = cpu.a + v + (cpu.p & FC);
    setf(FV, ~(cpu.a ^ v) & (cpu.a ^ r) & 0x80);
    setf(FC, r > 0xFF);
    cpu.a = r;
    setzn(cpu.a);
}
static void cmp(uint8_t reg, uint8_t v) { setf(FC, reg >= v); setzn(reg - v); }
static uint8_t asl(uint8_t v) { setf(FC, v & 0x80); v <<= 1; setzn(v); return v; }
static uint8_t lsr(uint8_t v) { setf(FC, v & 1); v >>= 1; setzn(v); return v; }
static uint8_t rol(uint8_t v)
{
    uint8_t c = cpu.p & FC;
    setf(FC, v & 0x80);
    v = (v << 1) | c;
    setzn(v);
    return v;
}
static uint8_t ror(uint8_t v)
{
    uint8_t c = cpu.p & FC;
    setf(FC, v & 1);
    v = (v >> 1) | (c << 7);
    setzn(v);
    return v;
}
static void bit(uint8_t v)
{
    cpu.p = (cpu.p & ~(FN | FV | FZ)) | (v & (FN | FV)) | ((v & cpu.a) ? 0 : FZ);
}

static void branch(bool cond)
{
    int8_t off = (int8_t)fetch();
    if (!cond) return;
    bool early_nmi = cpu.do_nmi, early_irq = cpu.do_irq;
    cpu_read(cpu.pc);
    uint16_t dst = cpu.pc + off;
    if ((dst & 0xFF00) != (cpu.pc & 0xFF00)) {
        cpu_read((cpu.pc & 0xFF00) | (dst & 0xFF));
    } else {
        /* branchement pris sans changement de page : pas de nouvelle scrutation */
        cpu.do_nmi = early_nmi;
        cpu.do_irq = early_irq;
    }
    cpu.pc = dst;
}

#define RMW(addr, expr) do { uint16_t a_ = (addr); uint8_t v = cpu_read(a_); \
    cpu_write(a_, v); v = (expr); cpu_write(a_, v); } while (0)

/* SHA/SHX/SHY/TAS : écritures "instables" */
static void sh_store(uint16_t base, uint8_t idx, uint8_t val)
{
    uint16_t a = base + idx;
    cpu_read((base & 0xFF00) | (a & 0xFF));
    val &= (base >> 8) + 1;
    if ((a ^ base) & 0xFF00) a = (a & 0xFF) | (val << 8);
    cpu_write(a, val);
}

/* Familles d'adressage communes ORA/AND/EOR/ADC/STA/LDA/CMP/SBC */
#define ALU(base, stmt) \
    case base+0x01: { uint8_t v = cpu_read(izx()); stmt; } break; \
    case base+0x05: { uint8_t v = cpu_read(zp()); stmt; } break; \
    case base+0x09: { uint8_t v = fetch(); stmt; } break; \
    case base+0x0D: { uint8_t v = cpu_read(ab()); stmt; } break; \
    case base+0x11: { uint16_t b = izy_base(); uint8_t v = cpu_read(indexed(b, cpu.y, false)); stmt; } break; \
    case base+0x15: { uint8_t v = cpu_read(zpi(cpu.x)); stmt; } break; \
    case base+0x19: { uint16_t b = ab(); uint8_t v = cpu_read(indexed(b, cpu.y, false)); stmt; } break; \
    case base+0x1D: { uint16_t b = ab(); uint8_t v = cpu_read(indexed(b, cpu.x, false)); stmt; } break;

/* Décalages / INC / DEC sur mémoire */
#define SHIFTS(base, fn) \
    case base+0x06: RMW(zp(), fn); break; \
    case base+0x0E: RMW(ab(), fn); break; \
    case base+0x16: RMW(zpi(cpu.x), fn); break; \
    case base+0x1E: { uint16_t b = ab(); RMW(indexed(b, cpu.x, true), fn); } break;

/* Opcodes non officiels combinés (SLO, RLA, SRE, RRA, DCP, ISC) */
#define COMBO(base, fn, then) \
    case base+0x03: { RMW(izx(), fn); then; } break; \
    case base+0x07: { RMW(zp(), fn); then; } break; \
    case base+0x0F: { RMW(ab(), fn); then; } break; \
    case base+0x13: { uint16_t b = izy_base(); RMW(indexed(b, cpu.y, true), fn); then; } break; \
    case base+0x17: { RMW(zpi(cpu.x), fn); then; } break; \
    case base+0x1B: { uint16_t b = ab(); RMW(indexed(b, cpu.y, true), fn); then; } break; \
    case base+0x1F: { uint16_t b = ab(); RMW(indexed(b, cpu.x, true), fn); then; } break;

#define MEM(mode) cpu_read(mode)
/* dernière valeur écrite par la macro RMW */
static uint8_t last;
static uint8_t keep(uint8_t v) { last = v; return v; }

void cpu_step(void)
{
    if (cpu.jammed) { tick(); return; }
    if (cpu.do_nmi || cpu.do_irq) {
        interrupt(false);
        return;
    }

    uint8_t op = fetch();
    switch (op) {
    ALU(0x00, cpu.a |= v; setzn(cpu.a))
    ALU(0x20, cpu.a &= v; setzn(cpu.a))
    ALU(0x40, cpu.a ^= v; setzn(cpu.a))
    ALU(0x60, adc(v))
    ALU(0xA0, cpu.a = v; setzn(v))
    ALU(0xC0, cmp(cpu.a, v))
    ALU(0xE0, adc(v ^ 0xFF))

    /* STA */
    case 0x81: cpu_write(izx(), cpu.a); break;
    case 0x85: cpu_write(zp(), cpu.a); break;
    case 0x8D: cpu_write(ab(), cpu.a); break;
    case 0x91: { uint16_t b = izy_base(); cpu_write(indexed(b, cpu.y, true), cpu.a); } break;
    case 0x95: cpu_write(zpi(cpu.x), cpu.a); break;
    case 0x99: { uint16_t b = ab(); cpu_write(indexed(b, cpu.y, true), cpu.a); } break;
    case 0x9D: { uint16_t b = ab(); cpu_write(indexed(b, cpu.x, true), cpu.a); } break;

    SHIFTS(0x00, asl(v))
    SHIFTS(0x20, rol(v))
    SHIFTS(0x40, lsr(v))
    SHIFTS(0x60, ror(v))
    SHIFTS(0xC0, (setzn(v - 1), v - 1))
    SHIFTS(0xE0, (setzn(v + 1), v + 1))
    case 0x0A: cpu_read(cpu.pc); cpu.a = asl(cpu.a); break;
    case 0x2A: cpu_read(cpu.pc); cpu.a = rol(cpu.a); break;
    case 0x4A: cpu_read(cpu.pc); cpu.a = lsr(cpu.a); break;
    case 0x6A: cpu_read(cpu.pc); cpu.a = ror(cpu.a); break;

    /* LDX / LDY / STX / STY */
    case 0xA2: cpu.x = fetch(); setzn(cpu.x); break;
    case 0xA6: cpu.x = MEM(zp()); setzn(cpu.x); break;
    case 0xAE: cpu.x = MEM(ab()); setzn(cpu.x); break;
    case 0xB6: cpu.x = MEM(zpi(cpu.y)); setzn(cpu.x); break;
    case 0xBE: { uint16_t b = ab(); cpu.x = MEM(indexed(b, cpu.y, false)); setzn(cpu.x); } break;
    case 0xA0: cpu.y = fetch(); setzn(cpu.y); break;
    case 0xA4: cpu.y = MEM(zp()); setzn(cpu.y); break;
    case 0xAC: cpu.y = MEM(ab()); setzn(cpu.y); break;
    case 0xB4: cpu.y = MEM(zpi(cpu.x)); setzn(cpu.y); break;
    case 0xBC: { uint16_t b = ab(); cpu.y = MEM(indexed(b, cpu.x, false)); setzn(cpu.y); } break;
    case 0x86: cpu_write(zp(), cpu.x); break;
    case 0x8E: cpu_write(ab(), cpu.x); break;
    case 0x96: cpu_write(zpi(cpu.y), cpu.x); break;
    case 0x84: cpu_write(zp(), cpu.y); break;
    case 0x8C: cpu_write(ab(), cpu.y); break;
    case 0x94: cpu_write(zpi(cpu.x), cpu.y); break;

    /* CPX / CPY / BIT */
    case 0xE0: cmp(cpu.x, fetch()); break;
    case 0xE4: cmp(cpu.x, MEM(zp())); break;
    case 0xEC: cmp(cpu.x, MEM(ab())); break;
    case 0xC0: cmp(cpu.y, fetch()); break;
    case 0xC4: cmp(cpu.y, MEM(zp())); break;
    case 0xCC: cmp(cpu.y, MEM(ab())); break;
    case 0x24: bit(MEM(zp())); break;
    case 0x2C: bit(MEM(ab())); break;

    /* branchements */
    case 0x10: branch(!(cpu.p & FN)); break;
    case 0x30: branch(cpu.p & FN); break;
    case 0x50: branch(!(cpu.p & FV)); break;
    case 0x70: branch(cpu.p & FV); break;
    case 0x90: branch(!(cpu.p & FC)); break;
    case 0xB0: branch(cpu.p & FC); break;
    case 0xD0: branch(!(cpu.p & FZ)); break;
    case 0xF0: branch(cpu.p & FZ); break;

    /* sauts et pile */
    case 0x00: interrupt(true); break;
    case 0x20: {
        uint16_t lo = fetch();
        cpu_read(0x100 | cpu.sp);
        push(cpu.pc >> 8);
        push(cpu.pc & 0xFF);
        cpu.pc = lo | (fetch() << 8);
    } break;
    case 0x40: {
        cpu_read(cpu.pc);
        cpu_read(0x100 | cpu.sp);
        cpu.p = (pop() & ~FB) | FU;
        /* RTI : le nouveau drapeau I prend effet immédiatement */
        uint16_t lo = pop();
        cpu.pc = lo | (pop() << 8);
    } break;
    case 0x60: {
        cpu_read(cpu.pc);
        cpu_read(0x100 | cpu.sp);
        uint16_t lo = pop();
        cpu.pc = lo | (pop() << 8);
        fetch();
    } break;
    case 0x4C: cpu.pc = fetch16(); break;
    case 0x6C: {
        uint16_t p = fetch16();
        uint16_t lo = cpu_read(p);
        cpu.pc = lo | (cpu_read((p & 0xFF00) | ((p + 1) & 0xFF)) << 8);
    } break;
    case 0x08: cpu_read(cpu.pc); push(cpu.p | FB | FU); break;
    case 0x28: cpu_read(cpu.pc); cpu_read(0x100 | cpu.sp); cpu.p = (pop() & ~FB) | FU; break;
    case 0x48: cpu_read(cpu.pc); push(cpu.a); break;
    case 0x68: cpu_read(cpu.pc); cpu_read(0x100 | cpu.sp); cpu.a = pop(); setzn(cpu.a); break;

    /* implicites */
    case 0x18: cpu_read(cpu.pc); cpu.p &= ~FC; break;
    case 0x38: cpu_read(cpu.pc); cpu.p |= FC; break;
    case 0x58: cpu_read(cpu.pc); cpu.p &= ~FI; break;
    case 0x78: cpu_read(cpu.pc); cpu.p |= FI; break;
    case 0xB8: cpu_read(cpu.pc); cpu.p &= ~FV; break;
    case 0xD8: cpu_read(cpu.pc); cpu.p &= ~FD; break;
    case 0xF8: cpu_read(cpu.pc); cpu.p |= FD; break;
    case 0xAA: cpu_read(cpu.pc); cpu.x = cpu.a; setzn(cpu.x); break;
    case 0x8A: cpu_read(cpu.pc); cpu.a = cpu.x; setzn(cpu.a); break;
    case 0xA8: cpu_read(cpu.pc); cpu.y = cpu.a; setzn(cpu.y); break;
    case 0x98: cpu_read(cpu.pc); cpu.a = cpu.y; setzn(cpu.a); break;
    case 0xBA: cpu_read(cpu.pc); cpu.x = cpu.sp; setzn(cpu.x); break;
    case 0x9A: cpu_read(cpu.pc); cpu.sp = cpu.x; break;
    case 0xCA: cpu_read(cpu.pc); setzn(--cpu.x); break;
    case 0x88: cpu_read(cpu.pc); setzn(--cpu.y); break;
    case 0xE8: cpu_read(cpu.pc); setzn(++cpu.x); break;
    case 0xC8: cpu_read(cpu.pc); setzn(++cpu.y); break;

    /* NOP officiel et non officiels */
    case 0xEA: case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA:
        cpu_read(cpu.pc); break;
    case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2: fetch(); break;
    case 0x04: case 0x44: case 0x64: cpu_read(zp()); break;
    case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4: cpu_read(zpi(cpu.x)); break;
    case 0x0C: cpu_read(ab()); break;
    case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC:
        { uint16_t b = ab(); cpu_read(indexed(b, cpu.x, false)); } break;

    /* non officiels */
    COMBO(0x00, keep(asl(v)), cpu.a |= last; setzn(cpu.a))
    COMBO(0x20, keep(rol(v)), cpu.a &= last; setzn(cpu.a))
    COMBO(0x40, keep(lsr(v)), cpu.a ^= last; setzn(cpu.a))
    COMBO(0x60, keep(ror(v)), adc(last))
    COMBO(0xC0, keep(v - 1), cmp(cpu.a, last))
    COMBO(0xE0, keep(v + 1), adc(last ^ 0xFF))
    case 0xEB: adc(fetch() ^ 0xFF); break;
    case 0x83: cpu_write(izx(), cpu.a & cpu.x); break;
    case 0x87: cpu_write(zp(), cpu.a & cpu.x); break;
    case 0x8F: cpu_write(ab(), cpu.a & cpu.x); break;
    case 0x97: cpu_write(zpi(cpu.y), cpu.a & cpu.x); break;
    case 0xA3: cpu.a = cpu.x = MEM(izx()); setzn(cpu.a); break;
    case 0xA7: cpu.a = cpu.x = MEM(zp()); setzn(cpu.a); break;
    case 0xAF: cpu.a = cpu.x = MEM(ab()); setzn(cpu.a); break;
    case 0xB3: { uint16_t b = izy_base(); cpu.a = cpu.x = MEM(indexed(b, cpu.y, false)); setzn(cpu.a); } break;
    case 0xB7: cpu.a = cpu.x = MEM(zpi(cpu.y)); setzn(cpu.a); break;
    case 0xBF: { uint16_t b = ab(); cpu.a = cpu.x = MEM(indexed(b, cpu.y, false)); setzn(cpu.a); } break;
    case 0x0B: case 0x2B: cpu.a &= fetch(); setzn(cpu.a); setf(FC, cpu.a & 0x80); break;
    case 0x4B: cpu.a &= fetch(); cpu.a = lsr(cpu.a); break;
    case 0x6B:
        cpu.a &= fetch();
        cpu.a = (cpu.a >> 1) | ((cpu.p & FC) << 7);
        setzn(cpu.a);
        setf(FC, cpu.a & 0x40);
        setf(FV, ((cpu.a >> 6) ^ (cpu.a >> 5)) & 1);
        break;
    case 0x8B: cpu.a = (cpu.a | 0xEE) & cpu.x & fetch(); setzn(cpu.a); break;
    case 0xAB: cpu.a = cpu.x = fetch(); setzn(cpu.a); break;
    case 0xCB: {
        uint8_t v = fetch(), r = cpu.a & cpu.x;
        setf(FC, r >= v);
        cpu.x = r - v;
        setzn(cpu.x);
    } break;
    case 0xBB: {
        uint16_t b = ab();
        cpu.a = cpu.x = cpu.sp = MEM(indexed(b, cpu.y, false)) & cpu.sp;
        setzn(cpu.a);
    } break;
    case 0x93: sh_store(izy_base(), cpu.y, cpu.a & cpu.x); break;
    case 0x9F: sh_store(ab(), cpu.y, cpu.a & cpu.x); break;
    case 0x9E: sh_store(ab(), cpu.y, cpu.x); break;
    case 0x9C: sh_store(ab(), cpu.x, cpu.y); break;
    case 0x9B: cpu.sp = cpu.a & cpu.x; sh_store(ab(), cpu.y, cpu.sp); break;

    default: /* KIL/JAM : le processeur se bloque */
        cpu.jammed = true;
        break;
    }
}
