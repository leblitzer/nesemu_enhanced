# nesemu - émulateur NES en C pour Linux

## Installation

    # Debian / Ubuntu / Mint
    sudo apt install build-essential libsdl2-dev
    # Fedora
    sudo dnf install gcc make SDL2-devel
    # Arch
    sudo pacman -S base-devel sdl2

    make
    ./nesemu jeu.nes

Options : `-s 1..8` (taille de la fenêtre), `-f` (plein écran), `-m` (muet).
Aucune ROM n'est fournie : il faut les vôtres, au format `.nes` (décompressées).

## Commandes (joueur 1)

| NES          | AZERTY            | QWERTY            | Manette      |
|--------------|-------------------|-------------------|--------------|
| Croix        | flèches           | flèches           | croix/stick  |
| A            | X                 | X                 | bouton droit |
| B            | W                 | Z                 | bouton bas   |
| A turbo      | S                 | S                 | bouton haut  |
| B turbo      | Q                 | A                 | bouton gauche|
| Start        | Entrée            | Entrée            | Start        |
| Select       | Maj droite / Retour arrière | idem    | Back         |

Le joueur 2 utilise une seconde manette.

| Touche | Action |
|--------|--------|
| F5 / F8 | sauvegarder / charger l'état (`jeu.nes.state`) |
| Tab (maintenu) | avance rapide |
| P / R | pause / reset |
| F9 | démarrer / arrêter l'enregistrement (MP4 + WAV) |
| F11 | plein écran |
| Échap | quitter |

La sauvegarde interne des cartouches à pile est écrite dans `jeu.nes.sav` à la fermeture.

## Enregistrement

Il faut ffmpeg (`sudo apt install ffmpeg`). F9 crée, à côté de la ROM, un `.mp4`
(768x720, avec le son) et un `.wav` (son seul). L'encodage tourne hors de la
boucle d'émulation ; sur une machine lente, des images sont répétées plutôt que
de ralentir le jeu. La pause n'est pas enregistrée.

## Contenu

- `src/cpu.c`  : 6502 précis au cycle, opcodes non officiels inclus
- `src/ppu.c`  : PPU rendue point par point
- `src/apu.c`  : 2 carrés, triangle, bruit, DMC
- `src/cart.c` : formats iNES / NES 2.0, mappers 0 (NROM), 1 (MMC1), 2 (UxROM),
  3 (CNROM), 4 (MMC3), 7 (AxROM), 11 (Color Dreams), 66 (GxROM)
- `src/nes.c`  : mémoire, DMA, manettes, sauvegardes d'état
- `src/main.c` : interface SDL2
- `src/rec.c`  : enregistrement vidéo et son

## Tests

Les ROMs de test sont sur https://github.com/christopherpow/nes-test-roms

    make nestest && ./nestest .../other/nestest.nes .../other/nestest.log
    make testrom && ./testrom .../instr_test-v5/all_instrs.nes

Réussis : nestest (8991 instructions), instr_test-v5, instr_timing, apu_test (8/8),
ppu_vbl_nmi (7/10), mmc3_test_2 (4/6), cpu_interrupts_v2 (4/5), collisions de sprite 0.

Échecs connus (précision au point ou au cycle près) : ppu_vbl_nmi 07, 08, 10 ;
mmc3_test_2 4 (timing) et 6 (variante MMC3A) ; cpu_interrupts 4 (IRQ pendant DMA) ;
sprite_overflow 3 et 4.

## Limites

- NTSC uniquement : les ROMs PAL tournent trop vite.
- Mappers non listés (MMC5, VRC, etc.) refusés avec un message.
- Pas de Famicom Disk System, Zapper ni puces audio d'extension.
- Les fichiers d'état ne sont pas compatibles d'une version compilée à une autre.
