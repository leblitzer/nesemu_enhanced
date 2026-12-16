/* testrom.c - exécute les ROMs de test sans affichage.
 * Protocole blargg : $6000 = statut, $6004 = texte.
 * usage : testrom rom.nes [images] [capture.ppm] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nes.h"

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    char err[256];
    if (!cart_load(argv[1], err, sizeof err)) { printf("%s\n", err); return 2; }
    int max = argc > 2 ? atoi(argv[2]) : 3600, reset_in = 0, rc = 3;
    nes_power();
    for (int f = 0; f < max; f++) {
        nes_frame();
        if (reset_in && --reset_in == 0) nes_reset();
        uint8_t *r = cart.prg_ram;
        if (r[1] == 0xDE && r[2] == 0xB0 && r[3] == 0x61) {
            if (r[0] == 0x81) { if (!reset_in) reset_in = 8; }
            else if (r[0] < 0x80) {
                printf("code %d : %.600s\n", r[0], (char *)r + 4);
                rc = r[0] ? 1 : 0;
                break;
            }
        }
    }
    if (argc > 3) {
        FILE *o = fopen(argv[3], "wb");
        if (o) {
            fprintf(o, "P6 256 240 255\n");
            for (int i = 0; i < 256 * 240; i++) {
                uint32_t p = framebuffer[i];
                fputc(p >> 16, o); fputc(p >> 8, o); fputc(p, o);
            }
            fclose(o);
        }
    }
    return rc;
}
