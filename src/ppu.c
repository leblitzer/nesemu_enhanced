/* ppu.c - PPU 2C02 rendue point par point */
#include <string.h>
#include "nes.h"

PPU ppu;
bool ppu_post_render;
uint32_t framebuffer[SCREEN_W * SCREEN_H];

static const uint32_t nes_palette[64] = {
    0x666666,0x002A88,0x1412A7,0x3B00A4,0x5C007E,0x6E0040,0x6C0600,0x561D00,
    0x333500,0x0B4800,0x005200,0x004F08,0x00404D,0x000000,0x000000,0x000000,
    0xADADAD,0x155FD9,0x4240FF,0x7527FE,0xA01ACC,0xB71E7B,0xB53120,0x994E00,
    0x6B6D00,0x388700,0x0C9300,0x008F32,0x007C8D,0x000000,0x000000,0x000000,
    0xFFFEFF,0x64B0FF,0x9290FF,0xC676FF,0xF36AFF,0xFE6ECC,0xFE8170,0xEA9E22,
    0xBCBE00,0x88D800,0x5CE430,0x45E082,0x48CDDE,0x4F4F4F,0x000000,0x000000,
    0xFFFEFF,0xC0DFFF,0xD3D2FF,0xE8C8FF,0xFBC2FF,0xFEC4EA,0xFECCC5,0xF7D8A5,
    0xE4E594,0xCFEF96,0xBDF4AB,0xB3F3CC,0xB5EBF2,0xB8B8B8,0x000000,0x000000,
};

static bool rendering(void) { return ppu.mask & 0x18; }

static uint16_t nt_mirror(uint16_t addr)
{
    int t = (addr >> 10) & 3, o = addr & 0x3FF;
    switch (cart.mirror) {
    case MIRROR_H: t >>= 1; break;
    case MIRROR_V: t &= 1; break;
    case MIRROR_A: t = 0; break;
    case MIRROR_B: t = 1; break;
    default: break;
    }
    return t * 0x400 + o;
}

static int pal_index(uint16_t addr)
{
    int i = addr & 0x1F;
    if ((i & 0x13) == 0x10) i &= 0x0F;
    return i;
}

static uint8_t vram_read(uint16_t addr)
{
    addr &= 0x3FFF;
    cart_ppu_addr(addr);
    if (addr < 0x2000) return cart_chr_read(addr);
    return ppu.nametable[nt_mirror(addr)];
}

static void vram_write(uint16_t addr, uint8_t v)
{
    addr &= 0x3FFF;
    cart_ppu_addr(addr);
    if (addr < 0x2000) cart_chr_write(addr, v);
    else if (addr < 0x3F00) ppu.nametable[nt_mirror(addr)] = v;
    else ppu.palette[pal_index(addr)] = v & 0x3F;
}

static void update_nmi(void)
{
    bool line = (ppu.ctrl & 0x80) && (ppu.status & 0x80);
    if (line && !cpu.nmi_line) cpu.nmi_pending = true;
    cpu.nmi_line = line;
}

void ppu_reset(void)
{
    ppu.ctrl = ppu.mask = 0;
    ppu.w = 0;
    ppu.read_buf = 0;
    ppu.dot = 0;
    ppu.scanline = 0;
    ppu.odd = false;
}

static void increment_v(void)
{
    if (rendering() && (ppu.scanline < 240 || ppu.scanline == 261)) return;
    ppu.v = (ppu.v + ((ppu.ctrl & 4) ? 32 : 1)) & 0x7FFF;
    cart_ppu_addr(ppu.v & 0x3FFF);
}

uint8_t ppu_reg_read(int reg)
{
    uint8_t r = ppu.bus;
    switch (reg) {
    case 2:
        r = (ppu.status & 0xE0) | (ppu.bus & 0x1F);
        ppu.status &= ~0x80;
        ppu.w = 0;
        /* lecture juste avant le VBlank : le drapeau est supprimé */
        if (ppu.scanline == 241 && ppu.dot == 0) ppu.nmi_suppress = true;
        update_nmi();
        if (ppu.scanline == 241 && ppu.dot >= 1 && ppu.dot <= 2) cpu.nmi_pending = false;
        break;
    case 4:
        r = ppu.oam[ppu.oam_addr];
        if ((ppu.oam_addr & 3) == 2) r &= 0xE3;
        break;
    case 7: {
        uint16_t a = ppu.v & 0x3FFF;
        if (a >= 0x3F00) {
            r = (ppu.palette[pal_index(a)] & ((ppu.mask & 1) ? 0x30 : 0x3F)) | (ppu.bus & 0xC0);
            ppu.read_buf = ppu.nametable[nt_mirror(a)];
        } else {
            r = ppu.read_buf;
            ppu.read_buf = vram_read(a);
        }
        increment_v();
    } break;
    }
    ppu.bus = r;
    return r;
}

void ppu_reg_write(int reg, uint8_t v)
{
    ppu.bus = v;
    switch (reg) {
    case 0:
        ppu.ctrl = v;
        ppu.t = (ppu.t & ~0x0C00) | ((v & 3) << 10);
        update_nmi();
        break;
    case 1: ppu.mask = v; break;
    case 3: ppu.oam_addr = v; break;
    case 4: ppu.oam[ppu.oam_addr++] = v; break;
    case 5:
        if (!ppu.w) {
            ppu.t = (ppu.t & ~0x001F) | (v >> 3);
            ppu.fine_x = v & 7;
        } else {
            ppu.t = (ppu.t & ~0x73E0) | ((v & 7) << 12) | ((v & 0xF8) << 2);
        }
        ppu.w ^= 1;
        break;
    case 6:
        if (!ppu.w) {
            ppu.t = (ppu.t & 0x00FF) | ((v & 0x3F) << 8);
        } else {
            ppu.t = (ppu.t & 0x7F00) | v;
            ppu.v = ppu.t;
            cart_ppu_addr(ppu.v & 0x3FFF);
        }
        ppu.w ^= 1;
        break;
    case 7:
        vram_write(ppu.v, v);
        increment_v();
        break;
    }
}

static void inc_x(void)
{
    if ((ppu.v & 0x1F) == 31) ppu.v = (ppu.v & ~0x1F) ^ 0x400;
    else ppu.v++;
}

static void inc_y(void)
{
    if ((ppu.v & 0x7000) != 0x7000) {
        ppu.v += 0x1000;
        return;
    }
    ppu.v &= ~0x7000;
    int y = (ppu.v >> 5) & 31;
    if (y == 29) { y = 0; ppu.v ^= 0x800; }
    else if (y == 31) y = 0;
    else y++;
    ppu.v = (ppu.v & ~0x03E0) | (y << 5);
}

static void bg_fetch(void)
{
    switch (ppu.dot & 7) {
    case 1:
        ppu.bg_lo |= ppu.pat_lo;
        ppu.bg_hi |= ppu.pat_hi;
        ppu.at_lo |= (ppu.at_byte & 1) ? 0xFF : 0;
        ppu.at_hi |= (ppu.at_byte & 2) ? 0xFF : 0;
        ppu.nt_byte = vram_read(0x2000 | (ppu.v & 0x0FFF));
        break;
    case 3: {
        uint8_t a = vram_read(0x23C0 | (ppu.v & 0x0C00) | ((ppu.v >> 4) & 0x38) | ((ppu.v >> 2) & 7));
        a >>= ((ppu.v >> 4) & 4) | (ppu.v & 2);
        ppu.at_byte = a & 3;
    } break;
    case 5:
        ppu.pat_lo = vram_read(((ppu.ctrl & 0x10) << 8) + ppu.nt_byte * 16 + (ppu.v >> 12));
        break;
    case 7:
        ppu.pat_hi = vram_read(((ppu.ctrl & 0x10) << 8) + ppu.nt_byte * 16 + (ppu.v >> 12) + 8);
        break;
    case 0:
        inc_x();
        break;
    }
}

static void evaluate_sprites(void)
{
    int h = (ppu.ctrl & 0x20) ? 16 : 8;
    ppu.sec_count = 0;
    ppu.sec_zero = false;
    memset(ppu.sec, 0xFF, sizeof ppu.sec);
    if (ppu.scanline >= 240) return;
    for (int i = 0; i < 64; i++) {
        int row = ppu.scanline - ppu.oam[i * 4];
        if (row < 0 || row >= h) continue;
        // ybo 16/12/2026
        // if (ppu.sec_count == 8) {
        //     ppu.status |= 0x20;
        //     break;
        // }
        if (ppu.sec_count >= 64) // ybo 16/12/2026
            break; // ybo 16/12/2026
        memcpy(&ppu.sec[ppu.sec_count * 4], &ppu.oam[i * 4], 4);
        if (i == 0) ppu.sec_zero = true;
        ppu.sec_count++;
    }
}

static uint8_t reverse_bits(uint8_t b)
{
    b = (b >> 4) | (b << 4);
    b = ((b & 0xCC) >> 2) | ((b & 0x33) << 2);
    return ((b & 0xAA) >> 1) | ((b & 0x55) << 1);
}

static void fetch_sprite(int i)
{
    int h = (ppu.ctrl & 0x20) ? 16 : 8;
    uint8_t y = ppu.sec[i * 4], tile = ppu.sec[i * 4 + 1], attr = ppu.sec[i * 4 + 2];
    int row = ppu.scanline - y;
    if (i >= ppu.sec_count) { row = 0; tile = 0xFF; attr = 0; }
    if (attr & 0x80) row = h - 1 - row;
    uint16_t addr;
    if (h == 16) {
        addr = ((tile & 1) << 12) | ((tile & 0xFE) << 4);
        if (row > 7) { addr += 16; row -= 8; }
    } else {
        addr = ((ppu.ctrl & 8) << 9) | (tile << 4);
    }
    addr += row & 7;
    uint8_t lo = vram_read(addr), hi = vram_read(addr + 8);
    if (i >= ppu.sec_count) return;
    if (attr & 0x40) { lo = reverse_bits(lo); hi = reverse_bits(hi); }
    ppu.spr[i] = (Sprite){ ppu.sec[i * 4 + 3], attr, lo, hi, i == 0 && ppu.sec_zero };
}

static void render_pixel(void)
{
    int x = ppu.dot - 1, y = ppu.scanline;
    int bg = 0, bg_pal = 0, sp = 0, sp_pal = 0;
    bool behind = false, zero = false;

    if ((ppu.mask & 0x08) && (x >= 8 || (ppu.mask & 0x02))) {
        int s = 15 - ppu.fine_x;
        bg = ((ppu.bg_lo >> s) & 1) | (((ppu.bg_hi >> s) & 1) << 1);
        bg_pal = ((ppu.at_lo >> s) & 1) | (((ppu.at_hi >> s) & 1) << 1);
    }
    if ((ppu.mask & 0x10) && (x >= 8 || (ppu.mask & 0x04))) {
        for (int i = 0; i < ppu.spr_count; i++) {
            int off = x - ppu.spr[i].x;
            if (off < 0 || off > 7) continue;
            int c = ((ppu.spr[i].lo >> (7 - off)) & 1) | (((ppu.spr[i].hi >> (7 - off)) & 1) << 1);
            if (!c) continue;
            sp = c;
            sp_pal = (ppu.spr[i].attr & 3) + 4;
            behind = ppu.spr[i].attr & 0x20;
            zero = ppu.spr[i].zero;
            break;
        }
    }
    if (zero && bg && sp && x != 255) ppu.status |= 0x40;

    int idx = 0;
    if (sp && (!bg || !behind)) idx = sp_pal * 4 + sp;
    else if (bg) idx = bg_pal * 4 + bg;
    /* rendu désactivé avec v dans la palette : cette couleur s'affiche */
    if (!rendering() && (ppu.v & 0x3F00) == 0x3F00) idx = ppu.v & 0x1F;

    uint8_t c = ppu.palette[pal_index(idx)];
    if (ppu.mask & 1) c &= 0x30;
    uint32_t rgb = nes_palette[c];
    if (ppu.mask & 0xE0) {   /* bits d'emphase */
        int r = rgb >> 16, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
        if (ppu.mask & 0x20) { g = g * 3 / 4; b = b * 3 / 4; }
        if (ppu.mask & 0x40) { r = r * 3 / 4; b = b * 3 / 4; }
        if (ppu.mask & 0x80) { r = r * 3 / 4; g = g * 3 / 4; }
        rgb = (r << 16) | (g << 8) | b;
    }
    framebuffer[y * SCREEN_W + x] = 0xFF000000u | rgb;
}

void ppu_tick(void)
{
    if (++ppu.dot > 340) {
        ppu.dot = 0;
        if (++ppu.scanline > 261) {
            ppu.scanline = 0;
            ppu.odd = !ppu.odd;
        }
    }
    int sl = ppu.scanline, d = ppu.dot;
    bool visible = sl < 240, pre = sl == 261;

    /* les registres à décalage avancent avant la sortie du pixel */
    if ((visible || pre) && rendering() &&
        ((d >= 2 && d <= 257) || (d >= 322 && d <= 337))) {
        ppu.bg_lo <<= 1; ppu.bg_hi <<= 1;
        ppu.at_lo <<= 1; ppu.at_hi <<= 1;
    }

    if (visible && d >= 1 && d <= 256) render_pixel();

    if ((visible || pre) && rendering()) {
        if ((d >= 1 && d <= 256) || (d >= 321 && d <= 336)) bg_fetch();
        if (d == 337 || d == 339) {
            if (d == 337) { ppu.bg_lo |= ppu.pat_lo; ppu.bg_hi |= ppu.pat_hi;
                            ppu.at_lo |= (ppu.at_byte & 1) ? 0xFF : 0;
                            ppu.at_hi |= (ppu.at_byte & 2) ? 0xFF : 0; }
            vram_read(0x2000 | (ppu.v & 0x0FFF));
        }
        if (d == 256) inc_y();
        // if (d == 257) {
        //     ppu.v = (ppu.v & ~0x041F) | (ppu.t & 0x041F);
        //     evaluate_sprites();
        //     ppu.spr_count = 0;
        // }
        // ybo 16/12/2026        
        if (d == 257) {
            ppu.v = (ppu.v & ~0x041F) | (ppu.t & 0x041F);
            evaluate_sprites();
            ppu.spr_count = 0;
            for (int i = 0; i < ppu.sec_count; i++) {
                fetch_sprite(i);
            }
            ppu.spr_count = ppu.sec_count;
        }
        // fin ybo 16/12/2026
        // if (d >= 261 && d <= 317 && (d - 261) % 8 == 0) {
        //     int i = (d - 261) / 8;
        //     fetch_sprite(i);
        //     if (i == 7) ppu.spr_count = ppu.sec_count;
        // }
        if (pre && d >= 280 && d <= 304)
            ppu.v = (ppu.v & ~0x7BE0) | (ppu.t & 0x7BE0);
        /* image impaire : un point de moins */
        if (pre && d == 339 && ppu.odd) ppu.dot = 340;
    }

    if (sl == 240 && d == 0) ppu_post_render = true;
    if (sl == 241 && d == 1) {
        if (!ppu.nmi_suppress) ppu.status |= 0x80;
        ppu.nmi_suppress = false;
        ppu.frame_done = true;
        update_nmi();
    }
    if (pre && d == 1) {
        ppu.status &= ~0xE0;
        ppu.spr_count = 0;
        update_nmi();
    }
}
