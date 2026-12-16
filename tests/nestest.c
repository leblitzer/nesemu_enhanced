/* nestest.c - compare la trace CPU au journal de référence nestest.log
 * usage : nestest nestest.nes nestest.log */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nes.h"

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    char err[256], line[256];
    if (!cart_load(argv[1], err, sizeof err)) return 2;
    FILE *f = fopen(argv[2], "r");
    if (!f) return 2;
    nes_power();
    cpu.pc = 0xC000;
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned pc = strtoul(line, 0, 16), a, x, y, p, sp;
        const char *s = strstr(line, "A:"), *c = strstr(line, "CYC:");
        if (!s || !c || sscanf(s, "A:%x X:%x Y:%x P:%x SP:%x", &a, &x, &y, &p, &sp) != 5) break;
        unsigned long long cyc = strtoull(c + 4, 0, 10);
        if (cpu.pc != pc || cpu.a != a || cpu.x != x || cpu.y != y || cpu.p != p ||
            cpu.sp != sp || cpu.cycles != cyc) {
            printf("divergence ligne %d : PC=%04X A=%02X X=%02X Y=%02X P=%02X SP=%02X CYC=%llu\n%s",
                   n + 1, cpu.pc, cpu.a, cpu.x, cpu.y, cpu.p, cpu.sp,
                   (unsigned long long)cpu.cycles, line);
            return 1;
        }
        cpu_step();
        n++;
    }
    printf("nestest : %d instructions identiques au journal de référence\n", n);
    return 0;
}
