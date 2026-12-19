/****************************************************************************
 *
 * cff_core.h
 *
 *   StatelessType adapter for the Adobe interpreter.
 *
 * Copyright 2013-2014 Adobe Systems Incorporated.
 *
 * This software, and all works of authorship, whether in source or
 * object code form as indicated by the copyright notice(s) included
 * herein (collectively, the "Work") is made available, and may only be
 * used, modified, and distributed under the FreeType Project License,
 * LICENSE.TXT.  Additionally, subject to the terms and conditions of the
 * FreeType Project License, each contributor to the Work hereby grants
 * to any individual or legal entity exercising permissions granted by
 * the FreeType Project License and this section (hereafter, "You" or
 * "Your") a perpetual, worldwide, non-exclusive, no-charge,
 * royalty-free, irrevocable (except as stated in this section) patent
 * license to make, have made, use, offer to sell, sell, import, and
 * otherwise transfer the Work, where such license applies only to those
 * patent claims licensable by such contributor that are necessarily
 * infringed by their contribution(s) alone or by combination of their
 * contribution(s) with the Work to which such contribution(s) was
 * submitted.  If You institute patent litigation against any entity
 * (including a cross-claim or counterclaim in a lawsuit) alleging that
 * the Work or a contribution incorporated within the Work constitutes
 * direct or contributory patent infringement, then any patent licenses
 * granted to You under this License for that Work shall terminate as of
 * the date such litigation is filed.
 *
 * By using, modifying, or distributing the Work you indicate that you
 * have read and understood the terms and conditions of the
 * FreeType Project License as well as those provided in this section,
 * and you accept them fully.
 *
 */

/* Stateless adapter for FreeType's Adobe CFF engine. Accessors adapted
   from src/psaux/psft.c, standard encodings from src/cff/cffload.c.
   Encoding data copyright (C) 1996-2026 by David Turner, Robert Wilhelm,
   and Werner Lemberg. See LICENSE.TXT. */
typedef struct {
    PS_Decoder decoder; /* first, for the interpreter callbacks */
    CF2_FontRec engine;
    CFF_SubFontRec sub;
    CFF_VStoreRec store;
    struct FT_MemoryRec_ memory;
    const stt_font *font;
    const subfont *dict;
    uint8_t *next;
    size_t left;
    int32_t weights[513];
    stt_point *points;
    uint8_t *tags;
    uint16_t *ends;
    unsigned n, contours, first, capacity;
    int full;
} cff_worker;

/* CF2's operand stack and growing hint arrays share one per-call arena.
   No pointer survives the call. A larger scratch block permits retry. */
static void *reserve(FT_Memory memory, FT_Long unit, FT_Long old_count,
                     FT_Long count, void *old, FT_Error *error)
{
    cff_worker *w = memory->user;
    /* Hint edges usually grow in place at the top of the arena. */
    size_t previous = ((size_t)unit * old_count + 7) & ~(size_t)7;
    int last = old && (uint8_t *)old + previous == w->next;
    size_t available = w->left + (last ? previous : 0);
    if (unit <= 0 || count < 0 || (size_t)count > available / (size_t)unit) {
        w->full = 1;
        *error = FT_Err_Out_Of_Memory;
        /* FT_QREALLOC assigns the returned pointer even on failure. */
        return old;
    }
    size_t bytes = (size_t)unit * count;
    size_t padded = (bytes + 7) & ~(size_t)7;
    if (last) {
        w->next = old;
        w->left = available;
        old = NULL;
    }
    void *block = w->next;
    w->next += padded;
    w->left -= padded;
    if (old) memcpy(block, old, (size_t)unit * (old_count < count ? old_count : count));
    *error = 0;
    return block;
}

#define ft_mem_qalloc(m, n, e) reserve(m, 1, 0, n, NULL, e)
#define ft_mem_qrealloc reserve
#define ft_mem_free(m, p) ((void)(m), (void)(p))

/* Type 1 branches in the shared interpreter are never selected. */
#define ft_hash_num_lookup(n, h) ((size_t *)NULL)
#define t1_lookup_glyph_by_stdcharcode_ps(d, n) ((void)(n), -1)
#define FT_GlyphLoader_CheckSubGlyphs(l, n) FT_Err_Unimplemented_Feature
#define FT_GlyphLoader_Prepare(l) ((void)0)
#define ps_builder_check_points(b, n) FT_Err_Unimplemented_Feature
static FT_UInt32 next_random(FT_UInt32 r)
{
    r ^= r << 13;
    r ^= r >> 17;
    return r ^ (r << 5);
}
#define cff_random next_random

#include "../psaux/psarrst.c"
#include "../psaux/psblues.c"
#include "../psaux/pserror.c"
#include "../psaux/psfont.c"
#include "../psaux/pshints.c"
#include "../psaux/psintrp.c"
#include "../psaux/psread.c"
#include "../psaux/psstack.c"

static inline CFF_SubFont cf2_getSubfont(PS_Decoder *d) { return d->current_subfont; }
static inline CFF_VStore cf2_getVStore(PS_Decoder *d) { return &((cff_worker *)d)->store; }
static inline FT_UInt cf2_getMaxstack(PS_Decoder *d) { (void)d; return 513; }
static inline CF2_Fixed cf2_getPpemY(PS_Decoder *d)
{
    const stt_font *font = ((cff_worker *)d)->font;
    return cf2_intToFixed((font->settings.ppem_y + 32) / 64);
}

static inline FT_Error cf2_getNormalizedVector(PS_Decoder *d, CF2_UInt *n, FT_Fixed **v)
{
    const stt_font *font = ((cff_worker *)d)->font;
    *n = font->varied ? font->face->axes : 0;
    *v = font->varied ? font->normalized : NULL;
    return 0;
}

/* The private dictionary is fully resolved at font setup. The only
   mutable blend vector belongs to the current charstring. */
static FT_Bool needs_vector(CFF_Blend b, FT_UInt index, FT_UInt n, FT_Fixed *v)
{
    (void)n;
    (void)v;
    return !b->builtBV || b->lastVsindex != index;
}

static FT_Error build_vector(CFF_Blend b, FT_UInt index, FT_UInt n, FT_Fixed *v)
{
    cff_worker *w = (cff_worker *)b->font;
    (void)n;
    (void)v;
    if (!blend_vector(w->font, index, w->weights, &b->lenBV)) return FT_Err_Invalid_Table;
    b->BV = w->weights;
    b->lastVsindex = index;
    b->builtBV = 1;
    return 0;
}

static const FT_Service_CFFLoadRec blend_service = {
    NULL, NULL, NULL, needs_vector, build_vector
};

static int region(cff_worker *w, const stt_index *idx, int number, CF2_Buffer buf)
{
    int bias = idx->count < 1240 ? 107 : idx->count < 33900 ? 1131 : 32768;
    stt_bytes bytes;
    if (!element(idx, (unsigned)number + (unsigned)bias, &bytes)) return 1;
    *buf = (CF2_BufferRec){&w->engine.error, bytes.data, (stt_ptr)bytes.data + bytes.bytes, bytes.data};
    return 0;
}

static inline CF2_Int cf2_initGlobalRegionBuffer(PS_Decoder *d, CF2_Int n, CF2_Buffer b)
{
    return region((cff_worker *)d, &((cff_worker *)d)->font->face->cff.globals, n, b);
}

static inline CF2_Int cf2_initLocalRegionBuffer(PS_Decoder *d, CF2_Int n, CF2_Buffer b)
{
    return region((cff_worker *)d, &((cff_worker *)d)->dict->locals, n, b);
}

static inline FT_Error cf2_getT1SeacComponent(PS_Decoder *d, FT_UInt id, CF2_Buffer b)
{
    (void)d; (void)id; (void)b;
    return FT_Err_Unimplemented_Feature;
}
static inline void cf2_freeT1SeacComponent(PS_Decoder *d, CF2_Buffer b) { (void)d; (void)b; }
static inline void cf2_freeSeacComponent(PS_Decoder *d, CF2_Buffer b) { (void)d; (void)b; }

  FT_LOCAL_DEF( CF2_Fixed )
  cf2_getStdVW( PS_Decoder*  decoder )
  {
    FT_ASSERT( decoder && decoder->current_subfont );

    return cf2_intToFixed(
             decoder->current_subfont->private_dict.standard_height );
  }


  FT_LOCAL_DEF( CF2_Fixed )
  cf2_getStdHW( PS_Decoder*  decoder )
  {
    FT_ASSERT( decoder && decoder->current_subfont );

    return cf2_intToFixed(
             decoder->current_subfont->private_dict.standard_width );
  }


  /* note: FreeType stores 1000 times the actual value for `BlueScale' */
  FT_LOCAL_DEF( void )
  cf2_getBlueMetrics( PS_Decoder*  decoder,
                      CF2_Fixed*   blueScale,
                      CF2_Fixed*   blueShift,
                      CF2_Fixed*   blueFuzz )
  {
    FT_ASSERT( decoder && decoder->current_subfont );

    *blueScale = FT_DivFix(
                   decoder->current_subfont->private_dict.blue_scale,
                   cf2_intToFixed( 1000 ) );
    *blueShift = cf2_intToFixed(
                   decoder->current_subfont->private_dict.blue_shift );
    *blueFuzz  = cf2_intToFixed(
                   decoder->current_subfont->private_dict.blue_fuzz );
  }


  /* get blue values counts and arrays; the FreeType parser has validated */
  /* the counts and verified that each is an even number                  */
  FT_LOCAL_DEF( void )
  cf2_getBlueValues( PS_Decoder*  decoder,
                     size_t*      count,
                     FT_Fixed*   *data )
  {
    FT_ASSERT( decoder && decoder->current_subfont );

    *count = decoder->current_subfont->private_dict.num_blue_values;
    *data  = (FT_Fixed*)
               &decoder->current_subfont->private_dict.blue_values;
  }


  FT_LOCAL_DEF( void )
  cf2_getOtherBlues( PS_Decoder*  decoder,
                     size_t*      count,
                     FT_Fixed*   *data )
  {
    FT_ASSERT( decoder && decoder->current_subfont );

    *count = decoder->current_subfont->private_dict.num_other_blues;
    *data  = (FT_Fixed*)
               &decoder->current_subfont->private_dict.other_blues;
  }


  FT_LOCAL_DEF( void )
  cf2_getFamilyBlues( PS_Decoder*  decoder,
                      size_t*      count,
                      FT_Fixed*   *data )
  {
    FT_ASSERT( decoder && decoder->current_subfont );

    *count = decoder->current_subfont->private_dict.num_family_blues;
    *data  = (FT_Fixed*)
               &decoder->current_subfont->private_dict.family_blues;
  }


  FT_LOCAL_DEF( void )
  cf2_getFamilyOtherBlues( PS_Decoder*  decoder,
                           size_t*      count,
                           FT_Fixed*   *data )
  {
    FT_ASSERT( decoder && decoder->current_subfont );

    *count = decoder->current_subfont->private_dict.num_family_other_blues;
    *data  = (FT_Fixed*)
               &decoder->current_subfont->private_dict.family_other_blues;
  }


  FT_LOCAL_DEF( CF2_Int )
  cf2_getLanguageGroup( PS_Decoder*  decoder )
  {
    FT_ASSERT( decoder && decoder->current_subfont );

    return decoder->current_subfont->private_dict.language_group;
  }
  FT_LOCAL_DEF( CF2_Fixed )
  cf2_getDefaultWidthX( PS_Decoder*  decoder )
  {
    FT_ASSERT( decoder && decoder->current_subfont );

    return cf2_intToFixed(
             decoder->current_subfont->private_dict.default_width );
  }


  FT_LOCAL_DEF( CF2_Fixed )
  cf2_getNominalWidthX( PS_Decoder*  decoder )
  {
    FT_ASSERT( decoder && decoder->current_subfont );

    return cf2_intToFixed(
             decoder->current_subfont->private_dict.nominal_width );
  }


  static const FT_UShort  cff_expert_charset[166] =
  {
      0,   1, 229, 230, 231, 232, 233, 234,
    235, 236, 237, 238,  13,  14,  15,  99,
    239, 240, 241, 242, 243, 244, 245, 246,
    247, 248,  27,  28, 249, 250, 251, 252,
    253, 254, 255, 256, 257, 258, 259, 260,
    261, 262, 263, 264, 265, 266, 109, 110,
    267, 268, 269, 270, 271, 272, 273, 274,
    275, 276, 277, 278, 279, 280, 281, 282,
    283, 284, 285, 286, 287, 288, 289, 290,
    291, 292, 293, 294, 295, 296, 297, 298,
    299, 300, 301, 302, 303, 304, 305, 306,
    307, 308, 309, 310, 311, 312, 313, 314,
    315, 316, 317, 318, 158, 155, 163, 319,
    320, 321, 322, 323, 324, 325, 326, 150,
    164, 169, 327, 328, 329, 330, 331, 332,
    333, 334, 335, 336, 337, 338, 339, 340,
    341, 342, 343, 344, 345, 346, 347, 348,
    349, 350, 351, 352, 353, 354, 355, 356,
    357, 358, 359, 360, 361, 362, 363, 364,
    365, 366, 367, 368, 369, 370, 371, 372,
    373, 374, 375, 376, 377, 378
  };

  static const FT_UShort  cff_expertsubset_charset[87] =
  {
      0,   1, 231, 232, 235, 236, 237, 238,
     13,  14,  15,  99, 239, 240, 241, 242,
    243, 244, 245, 246, 247, 248,  27,  28,
    249, 250, 251, 253, 254, 255, 256, 257,
    258, 259, 260, 261, 262, 263, 264, 265,
    266, 109, 110, 267, 268, 269, 270, 272,
    300, 301, 302, 305, 314, 315, 158, 155,
    163, 320, 321, 322, 323, 324, 325, 326,
    150, 164, 169, 327, 328, 329, 330, 331,
    332, 333, 334, 335, 336, 337, 338, 339,
    340, 341, 342, 343, 344, 345, 346
  };

  static const FT_UShort  cff_standard_encoding[256] =
  {
      0,   0,   0,   0,   0,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0,
      1,   2,   3,   4,   5,   6,   7,   8,
      9,  10,  11,  12,  13,  14,  15,  16,
     17,  18,  19,  20,  21,  22,  23,  24,
     25,  26,  27,  28,  29,  30,  31,  32,
     33,  34,  35,  36,  37,  38,  39,  40,
     41,  42,  43,  44,  45,  46,  47,  48,
     49,  50,  51,  52,  53,  54,  55,  56,
     57,  58,  59,  60,  61,  62,  63,  64,
     65,  66,  67,  68,  69,  70,  71,  72,
     73,  74,  75,  76,  77,  78,  79,  80,
     81,  82,  83,  84,  85,  86,  87,  88,
     89,  90,  91,  92,  93,  94,  95,   0,
      0,   0,   0,   0,   0,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0,
      0,  96,  97,  98,  99, 100, 101, 102,
    103, 104, 105, 106, 107, 108, 109, 110,
      0, 111, 112, 113, 114,   0, 115, 116,
    117, 118, 119, 120, 121, 122,   0, 123,
      0, 124, 125, 126, 127, 128, 129, 130,
    131,   0, 132, 133,   0, 134, 135, 136,
    137,   0,   0,   0,   0,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0,
      0, 138,   0, 139,   0,   0,   0,   0,
    140, 141, 142, 143,   0,   0,   0,   0,
      0, 144,   0,   0,   0, 145,   0,   0,
    146, 147, 148, 149,   0,   0,   0,   0
  };

/* Type 2 endchar may request two StandardEncoding components. */
static unsigned glyph_for_sid(const stt_cff *c, unsigned sid)
{
    if (!c->charset) return sid < 229 ? sid : 0;
    if (c->charset <= 2) {
        const FT_UShort *sids = c->charset == 1 ? cff_expert_charset : cff_expertsubset_charset;
        for (unsigned i = 1; i < (c->charset == 1 ? 166u : 87u); ++i)
            if (sids[i] == sid) return i;
        return 0;
    }
    size_t pos = c->charset;
    stt_ptr h = span(c->table, pos++, 1);
    if (!h || *h > 2) return 0;
    for (unsigned i = 1; i < c->chars.count;) {
        stt_ptr p = span(c->table, pos, 2u + *h);
        if (!p) break;
        unsigned count = offset_at(p + 2, *h) + 1;
        if (sid - u16(p) < count) return i + (sid - u16(p));
        i += count;
        pos += 2u + *h;
    }
    return 0;
}

static inline FT_Error cf2_getSeacComponent(PS_Decoder *d, CF2_Int code, CF2_Buffer b)
{
    cff_worker *w = (cff_worker *)d;
    const stt_cff *c = &w->font->face->cff;
    if ((unsigned)code > 255) return FT_Err_Invalid_Glyph_Format;
    unsigned id = glyph_for_sid(c, cff_standard_encoding[code]);
    stt_bytes bytes;
    if (!id || !element(&c->chars, id, &bytes)) return FT_Err_Invalid_Glyph_Format;
    *b = (CF2_BufferRec){&w->engine.error, bytes.data, (stt_ptr)bytes.data + bytes.bytes, bytes.data};
    return 0;
}

static inline void cf2_outline_reset(CF2_Outline outline)
{
    cff_worker *w = (cff_worker *)outline->decoder;
    w->first = w->n = w->contours = 0;
    outline->root.windingMomentum = 0;
}

static inline void cf2_outline_close(CF2_Outline outline)
{
    cff_worker *w = (cff_worker *)outline->decoder;
    if (w->first == w->n) return;
    stt_point a = w->points[w->first], b = w->points[w->n - 1];
    if (a.x == b.x && a.y == b.y && w->tags[w->n - 1] == STT_ON_CURVE) --w->n;
    if (w->n <= w->first + 1) w->n = w->first;
    else w->ends[w->contours++] = (uint16_t)(w->n - 1);
    w->first = w->n;
}

static void move_to(CF2_OutlineCallbacks cb, const CF2_CallbackParams params)
{
    (void)params;
    cf2_outline_close((CF2_Outline)cb);
}

static void point(cff_worker *w, FT_Vector v, uint8_t tag)
{
    w->points[w->n] = (stt_point){(int32_t)(v.x >> 10), (int32_t)(v.y >> 10)};
    w->tags[w->n++] = tag;
}

static void segment(CF2_OutlineCallbacks cb, const CF2_CallbackParams params)
{
    cff_worker *w = (cff_worker *)((CF2_Outline)cb)->decoder;
    unsigned cubic = params->op == CF2_PathOpCubeTo;
    if (w->capacity - w->n < 1u + 2 * cubic + (w->first == w->n)) {
        w->full = 1;
        *cb->error = FT_Err_Out_Of_Memory;
        return;
    }
    if (w->first == w->n) point(w, params->pt0, STT_ON_CURVE);
    if (cubic) {
        point(w, params->pt1, STT_CUBIC_CONTROL);
        point(w, params->pt2, STT_CUBIC_CONTROL);
        point(w, params->pt3, STT_ON_CURVE);
    } else point(w, params->pt1, STT_ON_CURVE);
}

