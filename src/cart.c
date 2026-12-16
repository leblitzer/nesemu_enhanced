/* cart.c - chargement iNES / NES 2.0 et mappers 0,1,2,3,4,7,11,66 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nes.h"

Cart cart;
static uint8_t *prg_rom, *chr_rom;
static uint32_t prg_size, chr_size, rom_crc;

uint32_t cart_crc(void) { return rom_crc; }

static uint32_t crc32_update(uint32_t c, const uint8_t *p, size_t n)
{
    c = ~c;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}

/* banques : un numéro négatif compte depuis la fin */
static void prg8(int slot, int bank)
{
    int n = prg_size / 0x2000;
    bank %= n;
    if (bank < 0) bank += n;
    cart.prg_off[slot] = bank * 0x2000u;
}
static void prg16(int slot, int bank) { prg8(slot * 2, bank * 2); prg8(slot * 2 + 1, bank * 2 + 1); }
static void prg32(int bank) { for (int i = 0; i < 4; i++) prg8(i, bank * 4 + i); }
static void chr1(int slot, int bank)
{
    int n = (cart.chr_is_ram ? sizeof cart.chr_ram : chr_size) / 0x400;
    cart.chr_off[slot] = (bank % n) * 0x400u;
}
static void chr4(int slot, int bank) { for (int i = 0; i < 4; i++) chr1(slot * 4 + i, bank * 4 + i); }
static void chr8(int bank) { chr4(0, bank * 2); chr4(1, bank * 2 + 1); }

static void mmc1_update(void)
{
    static const int mir[4] = { MIRROR_A, MIRROR_B, MIRROR_V, MIRROR_H };
    cart.mirror = mir[cart.ctrl & 3];
    int prg = cart.reg[2] & 0x0F;
    /* cartes SUROM 512 Ko : le bit 4 du registre CHR choisit la moitié */
    int hi = prg_size > 0x40000 ? (cart.reg[0] & 0x10) : 0;
    switch ((cart.ctrl >> 2) & 3) {
    case 0: case 1: prg32((hi | (prg & ~1)) >> 1); break;
    case 2: prg16(0, hi); prg16(1, hi | prg); break;
    default:
        prg16(0, hi | prg);
        prg16(1, prg_size > 0x40000 ? (hi | 15) : -1);
        break;
    }
    if (cart.ctrl & 0x10) { chr4(0, cart.reg[0]); chr4(1, cart.reg[1]); }
    else chr8(cart.reg[0] >> 1);
    cart.ram_enabled = !(cart.reg[2] & 0x10);
}

static void mmc3_update(void)
{
    int inv = (cart.bank_select & 0x80) ? 4 : 0;
    chr1(0 ^ inv, cart.reg[0] & ~1);
    chr1(1 ^ inv, cart.reg[0] | 1);
    chr1(2 ^ inv, cart.reg[1] & ~1);
    chr1(3 ^ inv, cart.reg[1] | 1);
    for (int i = 0; i < 4; i++) chr1((4 + i) ^ inv, cart.reg[2 + i]);
    if (cart.bank_select & 0x40) { prg8(0, -2); prg8(2, cart.reg[6]); }
    else { prg8(0, cart.reg[6]); prg8(2, -2); }
    prg8(1, cart.reg[7]);
    prg8(3, -1);
}

static void mapper_init(void)
{
    cart.ram_enabled = true;
    prg16(0, 0);
    prg16(1, -1);
    chr8(0);
    switch (cart.mapper) {
    case 1: cart.ctrl = 0x0C; mmc1_update(); break;
    case 4:
        cart.reg[6] = 0; cart.reg[7] = 1;
        cart.reg[1] = 2; cart.reg[2] = 4; cart.reg[3] = 5; cart.reg[4] = 6; cart.reg[5] = 7;
        mmc3_update();
        break;
    case 7: prg32(0); cart.mirror = MIRROR_A; break;
    case 11: case 66: prg32(0); break;
    }
}

bool cart_load(const char *path, char *err, size_t errlen)
{
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(err, errlen, "impossible d'ouvrir %s", path); return false; }
    uint8_t h[16];
    if (fread(h, 1, 16, f) != 16 || memcmp(h, "NES\x1a", 4)) {
        snprintf(err, errlen, "ce n'est pas une ROM iNES (.nes) ; si elle est zippée, décompressez-la");
        fclose(f);
        return false;
    }
    bool nes2 = (h[7] & 0x0C) == 0x08;
    int mapper = (h[6] >> 4) | (h[7] & 0xF0);
    /* vieux en-têtes "DiskDude!" : octet 7 invalide */
    if (!nes2 && (h[12] | h[13] | h[14] | h[15])) mapper &= 0x0F;
    if (nes2) mapper |= (h[8] & 0x0F) << 8;
    switch (mapper) {
    case 0: case 1: case 2: case 3: case 4: case 7: case 11: case 66: break;
    default:
        snprintf(err, errlen, "mapper %d non pris en charge", mapper);
        fclose(f);
        return false;
    }
    uint32_t ps = h[4] * 0x4000u, cs = h[5] * 0x2000u;
    if (nes2) { ps += (h[9] & 0x0F) * 256u * 0x4000u; cs += (h[9] >> 4) * 256u * 0x2000u; }
    if (!ps || ps > 8u << 20 || cs > 8u << 20) {
        snprintf(err, errlen, "tailles de ROM invalides");
        fclose(f);
        return false;
    }
    if (h[6] & 4) fseek(f, 512, SEEK_CUR); /* trainer ignoré */

    cart_free();
    prg_rom = malloc(ps);
    chr_rom = cs ? malloc(cs) : NULL;
    if (!prg_rom || (cs && !chr_rom) ||
        fread(prg_rom, 1, ps, f) != ps || (cs && fread(chr_rom, 1, cs, f) != cs)) {
        snprintf(err, errlen, "ROM tronquée ou mémoire insuffisante");
        fclose(f);
        cart_free();
        return false;
    }
    fclose(f);
    prg_size = ps;
    chr_size = cs;
    rom_crc = crc32_update(crc32_update(0, prg_rom, ps), chr_rom, cs);

    memset(&cart, 0, sizeof cart);
    cart.mapper = mapper;
    cart.battery = h[6] & 2;
    cart.chr_is_ram = cs == 0;
    cart.mirror = (h[6] & 8) ? MIRROR_4 : (h[6] & 1) ? MIRROR_V : MIRROR_H;
    mapper_init();
    return true;
}

void cart_free(void)
{
    free(prg_rom);
    free(chr_rom);
    prg_rom = chr_rom = NULL;
}

uint8_t cart_cpu_read(uint16_t addr)
{
    if (addr >= 0x8000)
        return prg_rom[cart.prg_off[(addr >> 13) & 3] + (addr & 0x1FFF)];
    if (addr >= 0x6000 && cart.ram_enabled) return cart.prg_ram[addr & 0x1FFF];
    return bus.open_bus;
}

void cart_cpu_write(uint16_t addr, uint8_t v)
{
    if (addr < 0x8000) {
        if (addr >= 0x6000 && cart.ram_enabled && !cart.ram_protect)
            cart.prg_ram[addr & 0x1FFF] = v;
        return;
    }
    switch (cart.mapper) {
    case 1: {
        /* les écritures sur deux cycles consécutifs sont ignorées */
        bool consecutive = cpu.cycles - cart.last_write_cycle < 2;
        cart.last_write_cycle = cpu.cycles;
        if (consecutive) return;
        if (v & 0x80) {
            cart.shift = cart.shift_count = 0;
            cart.ctrl |= 0x0C;
        } else {
            cart.shift |= (v & 1) << cart.shift_count;
            if (++cart.shift_count < 5) return;
            int r = (addr >> 13) & 3;
            if (r == 0) cart.ctrl = cart.shift;
            else cart.reg[r - 1] = cart.shift;
            cart.shift = cart.shift_count = 0;
        }
        mmc1_update();
    } break;
    case 2: prg16(0, v); break;
    case 3: chr8(v); break;
    case 4:
        switch (addr & 0xE001) {
        case 0x8000: cart.bank_select = v; mmc3_update(); break;
        case 0x8001: cart.reg[cart.bank_select & 7] = v; mmc3_update(); break;
        case 0xA000: if (cart.mirror != MIRROR_4) cart.mirror = (v & 1) ? MIRROR_H : MIRROR_V; break;
        case 0xA001: cart.ram_enabled = v & 0x80; cart.ram_protect = v & 0x40; break;
        case 0xC000: cart.irq_latch = v; break;
        case 0xC001: cart.irq_counter = 0; cart.irq_reload = true; break;
        case 0xE000: cart.irq_enabled = false; cart.irq_flag = false; break;
        case 0xE001: cart.irq_enabled = true; break;
        }
        break;
    case 7:
        prg32(v & 7);
        cart.mirror = (v & 0x10) ? MIRROR_B : MIRROR_A;
        break;
    case 11: prg32(v & 3); chr8(v >> 4); break;
    case 66: prg32((v >> 4) & 3); chr8(v & 3); break;
    }
}

uint8_t cart_chr_read(uint16_t addr)
{
    uint32_t o = cart.chr_off[addr >> 10] + (addr & 0x3FF);
    return cart.chr_is_ram ? cart.chr_ram[o] : chr_rom[o];
}

void cart_chr_write(uint16_t addr, uint8_t v)
{
    if (cart.chr_is_ram) cart.chr_ram[cart.chr_off[addr >> 10] + (addr & 0x3FF)] = v;
}

/* IRQ du MMC3 : compte les fronts montants filtrés de la ligne A12 */
void cart_ppu_addr(uint16_t addr)
{
    if (cart.mapper != 4) return;
    bool a12 = addr & 0x1000;
    if (a12 && !cart.a12) {
        if (cpu.cycles - cart.a12_low_since >= 3) {
            if (cart.irq_counter == 0 || cart.irq_reload) {
                cart.irq_counter = cart.irq_latch;
                cart.irq_reload = false;
            } else {
                cart.irq_counter--;
            }
            if (cart.irq_counter == 0 && cart.irq_enabled) cart.irq_flag = true;
        }
    } else if (!a12 && cart.a12) {
        cart.a12_low_since = cpu.cycles;
    }
    cart.a12 = a12;
}

bool cart_save_sram(const char *path)
{
    if (!cart.battery) return true;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(cart.prg_ram, 1, 0x2000, f) == 0x2000;
    return fclose(f) == 0 && ok;
}

bool cart_load_sram(const char *path)
{
    if (!cart.battery) return true;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    bool ok = fread(cart.prg_ram, 1, 0x2000, f) == 0x2000;
    fclose(f);
    return ok;
}
