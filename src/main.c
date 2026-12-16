/* main.c - interface SDL2 : vidéo, son, clavier, manettes */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include "nes.h"
#include "rec.h"

static SDL_GameController *pads[2];

static void open_pads(void)
{
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (!SDL_IsGameController(i)) continue;
        SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(i);
        if (SDL_GameControllerFromInstanceID(id)) continue;
        for (int p = 0; p < 2; p++)
            if (!pads[p]) { pads[p] = SDL_GameControllerOpen(i); break; }
    }
}

static uint8_t read_input(int player, bool turbo_phase)
{
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    uint8_t b = 0;
    if (player == 0) {
        /* codes physiques : la même disposition en AZERTY et QWERTY */
        if (k[SDL_SCANCODE_X]) b |= 1;
        if (k[SDL_SCANCODE_Z]) b |= 2;
        if (k[SDL_SCANCODE_S] && turbo_phase) b |= 1;
        if (k[SDL_SCANCODE_A] && turbo_phase) b |= 2;
        if (k[SDL_SCANCODE_RSHIFT] || k[SDL_SCANCODE_BACKSPACE]) b |= 4;
        if (k[SDL_SCANCODE_RETURN]) b |= 8;
        if (k[SDL_SCANCODE_UP]) b |= 16;
        if (k[SDL_SCANCODE_DOWN]) b |= 32;
        if (k[SDL_SCANCODE_LEFT]) b |= 64;
        if (k[SDL_SCANCODE_RIGHT]) b |= 128;
    }
    SDL_GameController *c = pads[player];
    if (c) {
#define BTN(x) SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_##x)
        if (BTN(B)) b |= 1;
        if (BTN(A)) b |= 2;
        if (BTN(Y) && turbo_phase) b |= 1;
        if (BTN(X) && turbo_phase) b |= 2;
        if (BTN(BACK)) b |= 4;
        if (BTN(START)) b |= 8;
        int x = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX);
        int y = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY);
        if (BTN(DPAD_UP) || y < -16000) b |= 16;
        if (BTN(DPAD_DOWN) || y > 16000) b |= 32;
        if (BTN(DPAD_LEFT) || x < -16000) b |= 64;
        if (BTN(DPAD_RIGHT) || x > 16000) b |= 128;
    }
    /* directions opposées impossibles sur une vraie manette */
    if ((b & 0x30) == 0x30) b &= ~0x30;
    if ((b & 0xC0) == 0xC0) b &= ~0xC0;
    return b;
}

static void usage(const char *p)
{
    fprintf(stderr,
        "usage : %s [options] jeu.nes\n"
        "  -s N   échelle de la fenêtre (1-8, défaut 3)\n"
        "  -f     plein écran\n"
        "  -m     sans son\n"
        "  -o N   overclock CPU : +N %% de temps de calcul par image (défaut 0)\n", p);
}

int main(int argc, char **argv)
{
    int scale = 3;
    bool fullscreen = false, mute = false;
    const char *rom = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-s") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-f")) fullscreen = true;
        else if (!strcmp(argv[i], "-m")) mute = true;
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) {
            int pct = atoi(argv[++i]);
            if (pct < 0) pct = 0;
            if (pct > 1000) pct = 1000;
            nes_overclock_cycles = 29781 * pct / 100;
        }
        else if (argv[i][0] != '-') rom = argv[i];
        else { usage(argv[0]); return 1; }
    }
    if (!rom) { usage(argv[0]); return 1; }
    if (scale < 1 || scale > 8) scale = 3;

    char err[256];
    if (!cart_load(rom, err, sizeof err)) { fprintf(stderr, "erreur : %s\n", err); return 1; }

    char sav[4096], state[4096];
    snprintf(sav, sizeof sav, "%s.sav", rom);
    snprintf(state, sizeof state, "%s.state", rom);
    cart_load_sram(sav);
    nes_power();

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL : %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    SDL_Window *win = SDL_CreateWindow("nesemu", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        SCREEN_W * scale, SCREEN_H * scale,
        SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED) : NULL;
    if (win && !ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    SDL_Texture *tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H) : NULL;
    if (!tex) { fprintf(stderr, "SDL : %s\n", SDL_GetError()); SDL_Quit(); return 1; }
    SDL_RenderSetLogicalSize(ren, SCREEN_W, SCREEN_H);

    SDL_AudioDeviceID audio = 0;
    if (!mute && SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) {
        SDL_AudioSpec want = { .freq = SAMPLE_RATE, .format = AUDIO_S16SYS,
                               .channels = 1, .samples = 512 };
        audio = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
        if (audio) SDL_PauseAudioDevice(audio, 0);
    }
    if (!audio && !mute) fprintf(stderr, "audio indisponible : %s\n", SDL_GetError());
    open_pads();

    const double freq = (double)SDL_GetPerformanceFrequency();
    const double frame_time = 1.0 / 60.0988;
    double next = SDL_GetPerformanceCounter() / freq;
    bool running = true, paused = false;
    unsigned frame = 0;
    int16_t buf[4096];

    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = false;
            else if (e.type == SDL_CONTROLLERDEVICEADDED) open_pads();
            else if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
                for (int p = 0; p < 2; p++)
                    if (pads[p] && !SDL_GameControllerGetAttached(pads[p])) {
                        SDL_GameControllerClose(pads[p]);
                        pads[p] = NULL;
                    }
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                switch (e.key.keysym.sym) {
                case SDLK_ESCAPE: running = false; break;
                case SDLK_p: paused = !paused; break;
                case SDLK_r: nes_reset(); break;
                case SDLK_F5:
                    fprintf(stderr, nes_save_state(state) ? "état sauvegardé\n" : "échec de la sauvegarde\n");
                    break;
                case SDLK_F8:
                    fprintf(stderr, nes_load_state(state) ? "état chargé\n" : "aucun état valide\n");
                    break;
                case SDLK_F9:
                    if (rec_active()) rec_stop();
                    else rec_start(rom, false);
                    SDL_SetWindowTitle(win, rec_active() ? "nesemu - REC" : "nesemu");
                    break;
                case SDLK_F10:
                    if (rec_active()) rec_stop();
                    else rec_start(rom, true);
                    SDL_SetWindowTitle(win, rec_active() ? "nesemu - REC" : "nesemu");
                    break;
                case SDLK_F11:
                    fullscreen = !fullscreen;
                    SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                    break;
                }
            }
        }
        bool fast = SDL_GetKeyboardState(NULL)[SDL_SCANCODE_TAB];

        if (!paused) {
            bus.pad[0] = read_input(0, frame & 2);
            bus.pad[1] = read_input(1, frame & 2);
            nes_frame();
            frame++;
            int n = apu_drain(buf, 4096);
            rec_push(framebuffer, buf, n);
            /* on jette le son si la file dépasse ~100 ms (avance rapide) */
            if (audio && !fast && SDL_GetQueuedAudioSize(audio) < SAMPLE_RATE / 10 * sizeof *buf)
                SDL_QueueAudio(audio, buf, n * sizeof *buf);
        }

        SDL_UpdateTexture(tex, NULL, framebuffer, SCREEN_W * sizeof *framebuffer);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);

        /* cadence à 60,0988 images/s, indépendante de l'écran */
        double now = SDL_GetPerformanceCounter() / freq;
        next += frame_time;
        if (fast || now > next + 0.1) next = now;
        else if (next > now) SDL_Delay((Uint32)((next - now) * 1000));
    }

    rec_shutdown();
    if (!cart_save_sram(sav)) fprintf(stderr, "impossible d'écrire %s\n", sav);
    for (int p = 0; p < 2; p++) if (pads[p]) SDL_GameControllerClose(pads[p]);
    if (audio) SDL_CloseAudioDevice(audio);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    cart_free();
    return 0;
}
