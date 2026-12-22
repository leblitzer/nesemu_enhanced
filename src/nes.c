/* nes.c - carte mémoire, DMA, manettes, sauvegardes d'état */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nes.h"

Bus bus;

static uint8_t pad_read(int i)
{
    if (bus.strobe) return bus.pad[i] & 1;
    uint8_t r = bus.pad_shift[i] & 1;
    bus.pad_shift[i] = (bus.pad_shift[i] >> 1) | 0x80;
    return r;
}

uint8_t bus_read(uint16_t a)
{
    uint8_t v = bus.open_bus;
    if (a < 0x2000) v = bus.ram[a & 0x7FF];
    else if (a < 0x4000) v = ppu_reg_read(a & 7);
    else if (a == 0x4015) return apu_read_status() | (bus.open_bus & 0x20);
    else if (a == 0x4016 || a == 0x4017) v = (bus.open_bus & 0xE0) | pad_read(a & 1);
    else if (a >= 0x6000) v = cart_cpu_read(a);
    bus.open_bus = v;
    return v;
}

static void oam_dma(uint8_t page)
{
    cpu_read(cpu.pc);                       /* cycle d'arrêt */
    if (cpu.cycles & 1) cpu_read(cpu.pc);   /* alignement */
    for (int i = 0; i < 256; i++) {
        uint8_t v = cpu_read((page << 8) | i);
        cpu_write(0x2004, v);
    }
}

void bus_write(uint16_t a, uint8_t v)
{
    bus.open_bus = v;
    if (a < 0x2000) bus.ram[a & 0x7FF] = v;
    else if (a < 0x4000) ppu_reg_write(a & 7, v);
    else if (a == 0x4014) oam_dma(v);
    else if (a == 0x4016) {
        bus.strobe = v & 1;
        if (bus.strobe) { bus.pad_shift[0] = bus.pad[0]; bus.pad_shift[1] = bus.pad[1]; }
    } else if (a < 0x4018) apu_write(a, v);
    else if (a >= 0x6000) cart_cpu_write(a, v);
}

void nes_power(void)
{
    memset(&bus, 0, sizeof bus);
    memset(&ppu, 0, sizeof ppu);
    apu_reset();
    ppu_reset();
    cpu_power();
}

void nes_reset(void)
{
    ppu_reset();
    apu_write(0x4015, 0);
    cpu_reset();
}

/* Overclock : cycles CPU supplémentaires par image, exécutés PPU/APU figés,
 * juste avant le VBlank (ligne 240). Le jeu dispose de plus de temps pour sa
 * logique (beaucoup de sprites = beaucoup de code 6502) sans que la vidéo, le
 * son ou le timing des raster-effects ne changent. 0 = comportement exact. */
int nes_overclock_cycles = 0;

void nes_frame(void)
{
    ppu.frame_done = false;
    while (!ppu.frame_done) {
        cpu_step();
        if (ppu_post_render && nes_overclock_cycles > 0) {
            ppu_post_render = false;
            cpu_extra = true;
            uint64_t end = cpu.cycles + nes_overclock_cycles;
            while (cpu.cycles < end) cpu_step();
            cpu_extra = false;
        }
    }
    ppu_post_render = false;
}

/* Sauvegarde d'état : en-tête (magie + CRC de la ROM) puis les structures */
#define PARTS { {&cpu, sizeof cpu}, {&ppu, sizeof ppu}, {&apu, sizeof apu}, \
                {&cart, sizeof cart}, {&bus, sizeof bus} }

bool nes_save_state(const char *path)
{
    struct { void *p; size_t n; } parts[] = PARTS;
    uint32_t head[2] = { 0x3153454Eu, cart_crc() };
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(head, sizeof head, 1, f) == 1;
    for (int i = 0; i < 5; i++) ok = ok && fwrite(parts[i].p, parts[i].n, 1, f) == 1;
    return fclose(f) == 0 && ok;
}

bool nes_load_state(const char *path)
{
    struct { void *p; size_t n; } parts[] = PARTS;
    uint32_t head[2];
    size_t total = 0;
    for (int i = 0; i < 5; i++) total += parts[i].n;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    /* tout lire avant d'écraser quoi que ce soit */
    uint8_t *buf = malloc(total + 1);
    bool ok = buf && fread(head, sizeof head, 1, f) == 1 &&
              head[0] == 0x3153454Eu /* && head[1] == cart_crc()*/  &&  // ybo
              fread(buf, 1, total + 1, f) == total;
    fclose(f);
    if (ok) {
        size_t off = 0;
        for (int i = 0; i < 5; i++) { memcpy(parts[i].p, buf + off, parts[i].n); off += parts[i].n; }
    }
    free(buf);
    return ok;
}
