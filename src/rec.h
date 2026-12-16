/* rec.h - enregistrement MP4 + WAV (nécessite ffmpeg) */
#ifndef REC_H
#define REC_H
#include <stdbool.h>
#include <stdint.h>

bool rec_start(const char *rom, bool shorts);                 /* false si impossible */
void rec_push(const uint32_t *frame, const int16_t *audio, int n);
void rec_stop(void);                             /* non bloquant */
bool rec_active(void);
void rec_shutdown(void);                         /* termine les fichiers en cours */
#endif
