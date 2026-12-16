
/* rec.c - F9 classique / F10 YouTube Shorts.
 * La vidéo part vers ffmpeg depuis un thread séparé.
 * Le son est écrit en WAV ; à l'arrêt les deux sont réunis dans le MP4.
 */

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <SDL.h>
#include "nes.h"
#include "rec.h"

extern char **environ;

#define QUEUE 64

typedef struct {
    uint32_t px[SCREEN_W * SCREEN_H];
    int repeat;
} Frame;

static Frame queue[QUEUE];

static int head, count, skipped;
static bool recording, stopping;
static bool shorts_mode;

static SDL_atomic_t busy;
static SDL_mutex *lock;
static SDL_cond *cond;
static SDL_Thread *thread;

static FILE *wav;
static uint32_t wav_bytes;

static int video_fd = -1;
static pid_t video_pid;

static char out_mp4[4096], out_wav[4096], tmp_mp4[4096];
/* Préfixe file: pour les chemins transmis à FFmpeg. */
static char url_mp4[4104], url_wav[4104], url_tmp[4104];

static void put32(FILE *f, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        fputc(v >> (8 * i), f);
}

static void put16(FILE *f, uint16_t v)
{
    fputc(v & 0xFF, f);
    fputc(v >> 8, f);
}

static void wav_header(FILE *f, uint32_t bytes)
{
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + bytes);

    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);

    put16(f, 1);                 /* PCM */
    put16(f, 1);                 /* Mono */
    put32(f, SAMPLE_RATE);
    put32(f, SAMPLE_RATE * 2);
    put16(f, 2);
    put16(f, 16);

    fwrite("data", 1, 4, f);
    put32(f, bytes);
}

/* Lance FFmpeg sans passer par le shell. */
static bool spawn(pid_t *pid, char *const argv[], int stdin_fd)
{
    posix_spawn_file_actions_t fa;

    if (posix_spawn_file_actions_init(&fa) != 0)
        return false;

    if (stdin_fd >= 0)
        posix_spawn_file_actions_adddup2(&fa, stdin_fd, 0);
    else
        posix_spawn_file_actions_addopen(
            &fa, 0, "/dev/null", O_RDONLY, 0
        );

    int err = posix_spawnp(pid, "ffmpeg", &fa, NULL, argv, environ);

    posix_spawn_file_actions_destroy(&fa);

    return err == 0;
}

static bool wait_ok(pid_t pid)
{
    int st;

    while (waitpid(pid, &st, 0) < 0) {
        if (errno != EINTR)
            return false;
    }

    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static bool write_all(int fd, const void *p, size_t n)
{
    const char *c = p;

    while (n) {
        ssize_t w = write(fd, c, n);

        if (w < 0 && errno == EINTR)
            continue;

        if (w <= 0)
            return false;

        c += w;
        n -= w;
    }

    return true;
}

/* Thread qui écrit les images puis fusionne vidéo et audio. */
static int writer(void *unused)
{
    (void)unused;

    bool ok = true;

    for (;;) {
        SDL_LockMutex(lock);

        while (!count && !stopping)
            SDL_CondWait(cond, lock);

        if (!count) {
            SDL_UnlockMutex(lock);
            break;
        }

        Frame *f = &queue[head];

        SDL_UnlockMutex(lock);

        for (int i = 0; ok && i < f->repeat; i++)
            ok = write_all(video_fd, f->px, sizeof f->px);

        SDL_LockMutex(lock);

        head = (head + 1) % QUEUE;
        count--;

        SDL_UnlockMutex(lock);
    }

    close(video_fd);
    ok = wait_ok(video_pid) && ok;

    /* Fusion audio WAV et vidéo MP4. */
    pid_t pid;

    char *mux[] = {
        "ffmpeg", "-y", "-loglevel", "error",
        "-i", url_tmp,
        "-i", url_wav,
        "-c:v", "copy",
        "-c:a", "aac",
        "-b:a", "128k",
        "-movflags", "+faststart",
        url_mp4,
        NULL
    };

    ok = ok && spawn(&pid, mux, -1) && wait_ok(pid);

    if (ok) {
        unlink(tmp_mp4);
        fprintf(stderr, "vidéo enregistrée : %s\n", out_mp4);
    } else {
        fprintf(stderr,
                "échec de FFmpeg ; son conservé dans %s\n",
                out_wav);
    }

    SDL_AtomicSet(&busy, 0);

    return 0;
}

bool rec_active(void)
{
    return recording;
}

/*
 * shorts = false : enregistrement classique
 * shorts = true  : YouTube Shorts vertical
 */
bool rec_start(const char *rom, bool shorts)
{
    if (recording)
        return true;

    if (SDL_AtomicGet(&busy)) {
        fprintf(stderr,
                "le fichier précédent est en cours de finalisation\n");
        return false;
    }

    if (thread) {
        SDL_WaitThread(thread, NULL);
        thread = NULL;
    }

    if (!lock) {
        lock = SDL_CreateMutex();
        cond = SDL_CreateCond();

        if (!lock || !cond) {
            fprintf(stderr, "erreur création mutex SDL\n");
            return false;
        }

        signal(SIGPIPE, SIG_IGN);
    }

    shorts_mode = shorts;

    char stamp[32];

    time_t t = time(NULL);
    struct tm *tm_info = localtime(&t);

    if (!tm_info) {
        fprintf(stderr, "erreur date/heure\n");
        return false;
    }

    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", tm_info);

    static int serial;
    serial++;

    snprintf(out_mp4, sizeof out_mp4,
             "%s-%s-%d.mp4", rom, stamp, serial);

    snprintf(out_wav, sizeof out_wav,
             "%s-%s-%d.wav", rom, stamp, serial);

    snprintf(tmp_mp4, sizeof tmp_mp4,
             "%s-%s-%d.video.mp4", rom, stamp, serial);

    snprintf(url_mp4, sizeof url_mp4, "file:%s", out_mp4);
    snprintf(url_wav, sizeof url_wav, "file:%s", out_wav);
    snprintf(url_tmp, sizeof url_tmp, "file:%s", tmp_mp4);

    wav = fopen(out_wav, "wb");

    if (!wav) {
        fprintf(stderr, "impossible d'écrire %s\n", out_wav);
        return false;
    }

    fcntl(fileno(wav), F_SETFD, FD_CLOEXEC);

    wav_bytes = 0;
    wav_header(wav, 0);

    int p[2];

    if (pipe(p) != 0) {
        fclose(wav);
        unlink(out_wav);
        return false;
    }

    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    fcntl(p[1], F_SETFD, FD_CLOEXEC);

    /*
     * Cadence NTSC :
     * 39375000 / 655171 = environ 60,0988 images/s.
     */

    char *video_classic[] = {
        "ffmpeg", "-y", "-loglevel", "error",
        "-f", "rawvideo",
        "-pixel_format", "bgra",
        "-video_size", "256x240",
        "-framerate", "39375000/655171",
        "-i", "pipe:0",
        "-vf", "scale=768:720:flags=neighbor",
        "-c:v", "libx264",
        "-preset", "veryfast",
        "-crf", "18",
        "-pix_fmt", "yuv420p",
        "-threads", "2",
        url_tmp,
        NULL
    };

    /*
     * Shorts :
     * - arrière-plan agrandi et flouté ;
     * - gameplay net au centre ;
     * - sortie verticale 1080x1920.
     */
    char *video_shorts[] = {
        "ffmpeg", "-y", "-loglevel", "error",
        "-f", "rawvideo",
        "-pixel_format", "bgra",
        "-video_size", "256x240",
        "-framerate", "39375000/655171",
        "-i", "pipe:0",

        "-vf",
        "split=2[bg][fg];"
        "[bg]scale=1080:1920:"
        "force_original_aspect_ratio=increase:flags=bilinear,"
        "crop=1080:1920,"
        "boxblur=24:2[bgblur];"
        "[fg]scale=1080:-2:flags=neighbor[game];"
        "[bgblur][game]overlay=(W-w)/2:(H-h)/2,"
        "setsar=1,format=yuv420p",

        "-c:v", "libx264",
        "-preset", "veryfast",
        "-crf", "18",
        "-pix_fmt", "yuv420p",
        "-threads", "2",
        "-movflags", "+faststart",
        url_tmp,
        NULL
    };

    bool started = spawn(
        &video_pid,
        shorts_mode ? video_shorts : video_classic,
        p[0]
    );

    close(p[0]);

    if (!started) {
        fprintf(stderr,
                "FFmpeg introuvable : installez-le avec sudo apt install ffmpeg\n");

        close(p[1]);
        fclose(wav);
        unlink(out_wav);

        return false;
    }

    video_fd = p[1];

    head = count = skipped = 0;
    stopping = false;

    SDL_AtomicSet(&busy, 1);

    thread = SDL_CreateThread(writer, "rec", NULL);

    if (!thread) {
        close(video_fd);
        wait_ok(video_pid);

        fclose(wav);
        unlink(out_wav);

        SDL_AtomicSet(&busy, 0);

        return false;
    }

    recording = true;

    fprintf(stderr, "enregistrement démarré : %s\n",
            shorts_mode ? "SHORTS (F10 pour arrêter)"
                        : "CLASSIQUE (F9 pour arrêter)");

    return true;
}

/* Le format BGRA suppose une machine petit-boutiste. */
void rec_push(const uint32_t *frame, const int16_t *audio, int n)
{
    if (!recording)
        return;

    wav_bytes += 2 * fwrite(audio, 2, n, wav);

    SDL_LockMutex(lock);

    if (count == QUEUE) {
        skipped++;
    } else {
        Frame *f = &queue[(head + count) % QUEUE];

        memcpy(f->px, frame, sizeof f->px);

        f->repeat = 1 + skipped;
        skipped = 0;

        count++;

        SDL_CondSignal(cond);
    }

    SDL_UnlockMutex(lock);
}

void rec_stop(void)
{
    if (!recording)
        return;

    recording = false;

    fseek(wav, 0, SEEK_SET);
    wav_header(wav, wav_bytes);
    fclose(wav);

    SDL_LockMutex(lock);

    stopping = true;
    SDL_CondSignal(cond);

    SDL_UnlockMutex(lock);

    fprintf(stderr, "enregistrement arrêté, finalisation...\n");
}

void rec_shutdown(void)
{
    rec_stop();

    if (thread) {
        SDL_WaitThread(thread, NULL);
        thread = NULL;
    }
}
