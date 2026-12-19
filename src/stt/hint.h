#ifndef STT_HINT_H
#define STT_HINT_H
#include "internal.h"

/* Opaque, private interpreter state. A session is exclusive to one top-level
   load, including its recursive components. */
typedef struct stt_session stt_session;
typedef struct {
    int64_t left, right;
    int32_t origin, advance, top, bottom;
} stt_phantoms;

size_t stt_program_bytes(const stt_face *face, stt_font_config cfg);
stt_status stt_program_init(stt_font *font, void *memory);
size_t stt_session_bytes(const stt_font *font, unsigned points);
stt_session *stt_session_init(const stt_font *font, void *memory, unsigned points);
stt_status stt_hint_points(stt_session *vm, stt_point *points, uint8_t *tags,
                           uint16_t *ends, unsigned n, unsigned contours,
                           unsigned base, stt_phantoms *pp, stt_bytes instructions,
                           int composite, const stt_point *scaled);
void stt_hint_finish(stt_session *vm, uint32_t id, unsigned *flags, stt_phantoms *pp);
int stt_round_x(const stt_session *vm);
#endif
