/* Compile the upstream integer math and TT instruction engine privately.
   The original FreeType target can coexist in the same process. */
#define STT_TT_CORE
#define FT2_BUILD_LIBRARY
#include <freetype/internal/ftobjs.h>
#include <freetype/internal/ftcalc.h>
#include <freetype/fttrigon.h>
#include <freetype/ftglyph.h>
#include "../truetype/ttinterp.h"

#include "fixed_math.h"

#define TT_Set_CodeRange stt_tt_set_code
#define TT_Clear_CodeRange stt_tt_clear_code
#define TT_Save_Context stt_tt_save
#define TT_Run_Context stt_tt_run
#define TT_RunIns stt_tt_execute
#define tt_default_graphics_state stt_tt_default_gs
#define tt_face_get_cleartype_policy stt_tt_policy
static inline void stt_tt_policy(TT_Face, FT_UInt, FT_Bool *, FT_Bool *);
#include "../truetype/ttinterp.c"
