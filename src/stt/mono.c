#include "raster.h"
#define STANDALONE_
#define STT_RASTER_CORE
#define FT_INT64 int64_t
typedef int64_t FT_Int64;
typedef long FT_F26Dot6;
typedef unsigned char FT_Byte;
typedef int FT_Error;
#include "../raster/ftraster.c"

size_t stt_mono_pool(unsigned extent)
{
    size_t words = (size_t)extent * 8 + 80 * sizeof(TProfile) / sizeof(Long);
    return sizeof(Long) * (words > FT_MAX_BLACK_POOL ? words : FT_MAX_BLACK_POOL);
}

stt_status stt_mono_render(stt_job *job)
{
    black_TWorker worker[1];
    ras.outline = job->outline;
    ras.bTop = (int)job->height - 1;
    ras.bRight = (int)job->width - 1;
    ras.bPitch = (ptrdiff_t)job->stride;
    ras.bOrigin = job->origin;
    ras.buff = job->pool;
    ras.sizeBuff = ras.buff + job->pool_bytes / sizeof(Long);
    int err = Render_Glyph(worker);
    if (err == Raster_Err_Raster_Overflow) return STT_SCRATCH_FULL;
    return err ? STT_BAD_GLYPH : STT_OK;
}
