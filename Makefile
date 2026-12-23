CC      ?= gcc
CFLAGS  ?= -O2 -std=c11 -Wall -Wextra
CORE    = src/cpu.c src/ppu.c src/apu.c src/cart.c src/nes.c
SDL_CFLAGS = $(shell sdl2-config --cflags)
SDL_LIBS   = $(shell sdl2-config --libs)

all: nesemu

nesemu: $(CORE) src/main.c src/rec.c src/rec.h src/nes.h
	$(CC) $(CFLAGS) $(SDL_CFLAGS) $(CORE) src/main.c src/rec.c -o $@ $(SDL_LIBS)

testrom: $(CORE) tests/testrom.c src/nes.h
	$(CC) $(CFLAGS) -Isrc $(CORE) tests/testrom.c -o $@

nestest: $(CORE) tests/nestest.c src/nes.h
	$(CC) $(CFLAGS) -Isrc $(CORE) tests/nestest.c -o $@

clean:
	rm -f nesemu testrom nestest

gitpush:
	echo "commit: $(m)"
	git pull
	git add .
	git commit -m "$(m)" || echo "Nothing to commit"
	git push

run1:
	./nesemu "../rom/Legend of Zelda, The/Legend of Zelda, The (USA) (Rev 1).nes"

run2:
	./nesemu "../rom/Legend of Zelda, The/Zelda_NES_Sword_Beam_No_Heart_Requirement.nes"

run3:
	./nesemu "../rom/Zelda-enhanced-4-epees-4-boomerangs-collecte.nes" -s 1 -o 1000

run4:
	./nesemu "../rom/Zelda-enhanced-4-epees-4-boomerangs-4-bombes-rouges.nes" -s 1 -o 1000

run5:
	./nesemu "/home/ybouroga/projet_perso/nes/loz_asm/bin/Z.nes" -s 1 -o 1000


.PHONY: all clean
