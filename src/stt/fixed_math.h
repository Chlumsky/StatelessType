/* Private copies of FreeType integer arithmetic for the glyph interpreters. */
#define STT_FIXED_MATH
#undef FT_EXPORT_DEF
#undef FT_BASE_DEF
#undef FT_LOCAL_DEF
#define FT_EXPORT_DEF(t) static inline t
#define FT_BASE_DEF(t) static inline t
#define FT_LOCAL_DEF(t) static inline t
#define FT_Cos stt_tt_cos
#define FT_Sin stt_tt_sin
#define FT_Tan stt_tt_tan
#define FT_Atan2 stt_tt_atan2
#define FT_Vector_Unit stt_tt_unit
#define FT_Vector_Rotate stt_tt_rotate
#define FT_Vector_Length stt_tt_length
#define FT_Vector_Polarize stt_tt_polarize
#define FT_Vector_From_Polar stt_tt_from_polar
#define FT_Angle_Diff stt_tt_angle_diff
#define FT_RoundFix stt_tt_round
#define FT_CeilFix stt_tt_ceil
#define FT_FloorFix stt_tt_floor
#ifndef FT_MSB
#define FT_MSB stt_tt_msb
#endif
#define FT_Hypot stt_tt_hypot
#define FT_MulDiv stt_tt_muldiv
#define FT_MulDiv_No_Round stt_tt_muldiv_nr
#define FT_DivFix stt_tt_divfix
#define FT_Matrix_Multiply stt_tt_matmul
#define FT_Matrix_Invert stt_tt_invert
#define FT_Matrix_Multiply_Scaled stt_tt_matmul_scaled
#define FT_Matrix_Check stt_tt_matcheck
#define FT_Vector_Transform_Scaled stt_tt_transform
#define FT_Vector_NormLen stt_tt_norm
#define FT_SqrtFixed stt_tt_sqrt
#define ft_corner_orientation stt_tt_orientation
#define ft_corner_is_flat stt_tt_flat

static inline void stt_tt_unit(FT_Vector *, FT_Angle);
static inline FT_Fixed stt_tt_length(FT_Vector *vec);
#include "../base/ftcalc.c"
#include "../base/fttrigon.c"

