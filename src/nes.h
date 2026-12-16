/* nes.h - déclarations partagées de l'émulateur NES (NTSC) */
#ifndef NES_H
#define NES_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define SCREEN_W 256
#define SCREEN_H 240
#define CPU_HZ 1789773
#define SAMPLE_RATE 44100

/* ---------- CPU 6502 (2A03) ---------- */
typedef struct {
    uint16_t pc;
    uint8_t a, x, y, sp, p;
    uint64_t cycles;
    bool nmi_line, nmi_pending, do_nmi, do_irq;
    bool jammed;
} CPU;

/* ---------- PPU (2C02) ---------- */
typedef struct {
    uint8_t x, attr, lo, hi;
    bool zero;
} Sprite;

typedef struct {
    uint8_t ctrl, mask, status, oam_addr;
    uint16_t v, t;
    uint8_t fine_x, w, read_buf, bus;
    uint8_t nametable[4096];
    uint8_t palette[32];
    uint8_t oam[256];
    int dot, scanline;
    bool odd, frame_done, nmi_suppress;
    uint8_t nt_byte, at_byte, pat_lo, pat_hi;
    uint16_t bg_lo, bg_hi, at_lo, at_hi;
    Sprite spr[8*8]; // ybo 16/12/2026
    int spr_count;
    uint8_t sec[32*8]; // ybo 16/12/2026
    int sec_count;
    bool sec_zero;
} PPU;

/* ---------- APU ---------- */
typedef struct {
    bool enabled, halt, constant, env_start, sweep_en, sweep_neg, sweep_reload;
    uint8_t volume, env_div, env_decay, length, duty, seq;
    uint8_t sweep_period, sweep_shift, sweep_div;
    uint16_t period, timer;
} Pulse;

typedef struct {
    bool enabled, halt, reload_flag;
    uint8_t length, linear, linear_reload, seq;
    uint16_t period, timer;
} Triangle;

typedef struct {
    bool enabled, halt, constant, env_start, mode;
    uint8_t volume, env_div, env_decay, length;
    uint16_t period, timer, shift;
} Noise;

typedef struct {
    bool irq_en, loop, irq_flag, buffer_full, silence;
    uint16_t period, timer, start, addr, len, remaining;
    uint8_t buffer, shift, bits, level;
} DMC;

typedef struct {
    Pulse pulse[2];
    Triangle tri;
    Noise noise;
    DMC dmc;
    uint32_t frame_cycle;
    bool five_step, irq_inhibit, frame_irq;
    int reset_delay;
    double acc, sample_clock;
    int acc_n;
    double hp1_in, hp1_out, hp2_in, hp2_out, lp_out;
} APU;

/* ---------- Cartouche ---------- */
enum { MIRROR_H, MIRROR_V, MIRROR_A, MIRROR_B, MIRROR_4 };

typedef struct {
    int mapper, mirror;
    bool battery, chr_is_ram, ram_enabled, ram_protect;
    uint8_t prg_ram[0x8000];
    uint8_t chr_ram[0x8000];
    uint32_t prg_off[4];  /* 4 banques de 8 Ko */
    uint32_t chr_off[8];  /* 8 banques de 1 Ko */
    /* registres des mappers */
    uint8_t shift, shift_count, ctrl, reg[8], bank_select;
    uint8_t irq_latch, irq_counter;
    bool irq_reload, irq_enabled, irq_flag, a12;
    uint64_t a12_low_since, last_write_cycle;
} Cart;

typedef struct {
    uint8_t ram[2048];
    uint8_t pad[2];       /* boutons : A B Select Start Haut Bas Gauche Droite */
    uint8_t pad_shift[2];
    bool strobe;
    uint8_t open_bus;
    int dmc_stall;
} Bus;

extern CPU cpu;
extern PPU ppu;
extern APU apu;
extern Cart cart;
extern Bus bus;
extern uint32_t framebuffer[SCREEN_W * SCREEN_H];

/* cpu.c */
void cpu_power(void);
void cpu_reset(void);
void cpu_step(void);
uint8_t cpu_read(uint16_t addr);
void cpu_write(uint16_t addr, uint8_t v);

/* nes.c */
uint8_t bus_read(uint16_t addr);
void bus_write(uint16_t addr, uint8_t v);
void nes_power(void);
void nes_reset(void);
void nes_frame(void);
extern int nes_overclock_cycles;   /* cycles CPU bonus par image (0 = exact) */
extern bool cpu_extra;            /* vrai pendant les cycles bonus : PPU/APU figés */
extern bool ppu_post_render;      /* passe à vrai en début de ligne 240 */
bool nes_save_state(const char *path);
bool nes_load_state(const char *path);

/* ppu.c */
void ppu_reset(void);
void ppu_tick(void);
uint8_t ppu_reg_read(int reg);
void ppu_reg_write(int reg, uint8_t v);

/* apu.c */
void apu_reset(void);
void apu_tick(void);
uint8_t apu_read_status(void);
void apu_write(uint16_t addr, uint8_t v);
int apu_drain(int16_t *out, int max);

/* cart.c */
bool cart_load(const char *path, char *err, size_t errlen);
void cart_free(void);
uint32_t cart_crc(void);
uint8_t cart_cpu_read(uint16_t addr);
void cart_cpu_write(uint16_t addr, uint8_t v);
uint8_t cart_chr_read(uint16_t addr);
void cart_chr_write(uint16_t addr, uint8_t v);
void cart_ppu_addr(uint16_t addr);
bool cart_save_sram(const char *path);
bool cart_load_sram(const char *path);
#endif
