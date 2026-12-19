/* Private inflate core already shipped with FreeType. PNG and SVG use
   caller scratch. WOFF uses one stack-local inflate state. */
#include "internal.h"
#include <limits.h>
#include <string.h>
#define ft_memcpy memcpy
#define ft_memcmp memcmp
#define ft_memset memset
#define MY_ZCALLOC
#define ZEXPORT
#define ZEXTERN static
#define HAVE_MEMCPY 1
#define Z_SOLO 1
#define Z_FREETYPE 1
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable:4244)
#endif
#include "../gzip/zutil.c"
#include "../gzip/inffast.c"
#include "../gzip/inflate.c"
#include "../gzip/inftrees.c"
#include "../gzip/adler32.c"
#include "../gzip/crc32.c"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#define POOL_BYTES 49152u
static void *take(void *opaque, unsigned n, unsigned unit)
{
    stt_memory *pool = opaque;
    if (!unit || n > pool->bytes / unit) return NULL;
    size_t bytes = ((size_t)n * unit + 7) & ~(size_t)7;
    void *p = pool->data;
    pool->data = (uint8_t *)p + bytes;
    pool->bytes -= bytes;
    return p;
}
static void release(void *opaque, void *p) { (void)opaque; (void)p; }

static stt_status start(z_stream *z, stt_memory *pool, stt_memory scratch,
                        stt_memory output, int bits)
{
    if (!scratch.data || scratch.bytes < POOL_BYTES) return STT_SCRATCH_FULL;
    if ((uintptr_t)scratch.data % sizeof(void *)) return STT_MISALIGNED;
    if (!output.data || !output.bytes || output.bytes > UINT_MAX) return STT_INVALID_ARGUMENT;
    *pool = (stt_memory){scratch.data,POOL_BYTES};
    *z = (z_stream){0};
    z->opaque = pool;
    z->zalloc = take;
    z->zfree = release;
    z->next_out = output.data;
    z->avail_out = (unsigned)output.bytes;
    return inflateInit2(z,bits) == Z_OK ? STT_OK : STT_SCRATCH_FULL;
}

/* With the entire table available in one Z_FINISH call, the output itself
   supplies the history window. Deny any subsequent allocation. */
static void *table_state(void *opaque, unsigned n, unsigned unit)
{
    struct inflate_state **state = opaque;
    if (n != 1 || unit != sizeof(**state)) return NULL;
    void *result = *state;
    *state = NULL;
    return result;
}

int stt_inflate_table(uint8_t *dst, unsigned bytes, stt_ptr data, unsigned packed)
{
    struct inflate_state state, *available = &state;
    z_stream z = {0};
    z.opaque = &available;
    z.zalloc = table_state;
    z.zfree = release;
    z.next_in = (Bytef *)data;
    z.avail_in = packed;
    z.next_out = dst;
    z.avail_out = bytes;
    if (inflateInit2(&z, 15) != Z_OK) return 0;
    int err = inflate(&z, Z_FINISH);
    inflateEnd(&z);
    return err == Z_STREAM_END && !z.avail_out && !z.avail_in;
}

size_t stt_svg_scratch_bytes(void) { return POOL_BYTES; }

stt_status stt_svg_unpack(stt_memory dst, const stt_svg *doc, stt_memory scratch, size_t *written)
{
    if (!doc || !doc->data.data || !written || !dst.data) return STT_INVALID_ARGUMENT;
    *written = 0;
    if (!doc->gzip) {
        if (dst.bytes < doc->data.bytes) return STT_TARGET_TOO_SMALL;
        memcpy(dst.data,doc->data.data,doc->data.bytes);
        *written = doc->data.bytes;
        return STT_OK;
    }
    if (doc->data.bytes > UINT_MAX) return STT_OVERFLOW;
    z_stream z;
    stt_memory pool;
    stt_status rc = start(&z,&pool,scratch,dst,31);
    if (rc) return rc;
    z.next_in = (Bytef *)doc->data.data;
    z.avail_in = (unsigned)doc->data.bytes;
    int err = inflate(&z,Z_FINISH);
    inflateEnd(&z);
    if (err != Z_STREAM_END) return !z.avail_out ? STT_TARGET_TOO_SMALL : STT_INVALID_FONT;
    *written = z.total_out;
    return STT_OK;
}

typedef struct {
    unsigned width, height, bits, type, channels, interlace;
    stt_bytes palette, alpha;
    size_t raw;
} png_info;

static const unsigned passes[8][4] = {
    {0,0,1,1}, {0,0,8,8}, {4,0,8,8}, {0,4,4,8}, {2,0,4,4},
    {0,2,2,4}, {1,0,2,2}, {0,1,1,2}
};

static unsigned pass_bytes(const png_info *info, const unsigned *pass)
{
    unsigned width = (info->width + pass[2]-1-pass[0])/pass[2];
    return (width * info->bits * info->channels + 7)/8;
}

static stt_status header(const stt_strike_image *im, png_info *info)
{
    if (!im || !im->data.data || im->encoding != STT_PNG) return STT_INVALID_ARGUMENT;
    stt_ptr p = span(im->data,0,33);
    if (!p || memcmp(p,"\211PNG\r\n\032\n",8) || u32(p+8)!=13 || memcmp(p+12,"IHDR",4))
        return STT_INVALID_FONT;
    *info = (png_info){0};
    info->width = u32(p+16);
    info->height = u32(p+20);
    if (!im->width || !im->height || im->width > 65535 || im->height > 65535 ||
        info->width != im->width || info->height != im->height) return STT_INVALID_FONT;
    unsigned b = info->bits = p[24], t = info->type = p[25];
    if (p[26] || p[27] || p[28]>1 || (t!=0 && t!=2 && t!=3 && t!=4 && t!=6) ||
        (b!=1 && b!=2 && b!=4 && b!=8 && b!=16) || (b<8 && t!=0 && t!=3) ||
        (t==3 && b==16)) return STT_INVALID_FONT;
    info->interlace = p[28];
    info->channels = t==6 ? 4 : t==2 ? 3 : t==4 ? 2 : 1;
    uint64_t raw = 0;
    for (unsigned i=info->interlace; i <= 7*info->interlace; ++i) {
        const unsigned *pass = passes[i];
        unsigned row = pass_bytes(info,pass);
        if (row) raw += (uint64_t)(1+row)*((im->height+pass[3]-1-pass[1])/pass[3]);
    }
    if (raw >= UINT_MAX-POOL_BYTES) return STT_OVERFLOW;
    info->raw = (size_t)raw;
    return STT_OK;
}

size_t stt_png_scratch_bytes(const stt_strike_image *im)
{
    png_info info;
    return header(im,&info) ? 0 : POOL_BYTES + info.raw + 1;
}

static stt_status chunks(const stt_strike_image *im, png_info *info, z_stream *z)
{
    size_t off = 8;
    int ended = 0;
    while (off < im->data.bytes) {
        stt_ptr p = span(im->data,off,12);
        if (!p) return STT_INVALID_FONT;
        unsigned n = u32(p);
        if (n > INT32_MAX || n > im->data.bytes-off-12 ||
            crc32(0,p+4,n+4) != u32(p+8+n)) return STT_INVALID_FONT;
        unsigned tag = u32(p+4);
        p += 8;
        switch (tag) {
        case STT_TAG('I','H','D','R'):
            if (off != 8) return STT_INVALID_FONT;
            break;
        case STT_TAG('P','L','T','E'):
            if (n%3 || n>768) return STT_INVALID_FONT;
            info->palette = (stt_bytes){p,n};
            break;
        case STT_TAG('t','R','N','S'):
            info->alpha = (stt_bytes){p,n};
            break;
        case STT_TAG('I','D','A','T'):
            if (!n) break;
            if (ended) return STT_INVALID_FONT;
            z->next_in = (Bytef *)p;
            z->avail_in = n;
            while (z->avail_in) {
                unsigned previous = z->avail_in;
                int rc = inflate(z,Z_NO_FLUSH);
                if (rc == Z_STREAM_END && !z->avail_in) { ended = 1; break; }
                if (rc != Z_OK || !z->avail_out || previous == z->avail_in) return STT_INVALID_FONT;
            }
            break;
        case STT_TAG('I','E','N','D'):
            return !n && ended && z->total_out == info->raw ? STT_OK : STT_INVALID_FONT;
        default:
            if (!(tag & 0x20000000)) return STT_UNSUPPORTED;
        }
        off += 12u+n;
    }
    return STT_INVALID_FONT;
}

static int paeth(int a, int b, int c)
{
    int x=b-c, y=a-c, z=x+y;
    if (x<0) x=-x;
    if (y<0) y=-y;
    if (z<0) z=-z;
    return x<=y && x<=z ? a : y<=z ? b : c;
}

static uint8_t premul(unsigned color, unsigned a)
{
    unsigned t = color*a+128;
    return (uint8_t)((t+(t>>8))>>8);
}

static stt_status paint(const png_info *info, stt_ptr row, unsigned i, uint8_t *d)
{
    unsigned b=info->bits, t=info->type, v[4]={0}, a=255;
    for (unsigned c=0; c<info->channels; ++c) {
        unsigned k=i*info->channels+c;
        if (b==16) v[c]=u16(row+2*k);
        else v[c]=(row[k*b/8] >> (8-b-(k*b%8))) & ((1u<<b)-1);
    }
    stt_ptr alpha=info->alpha.data;
    if (t==3) {
        unsigned index=v[0];
        stt_ptr rgb=span(info->palette,3*index,3);
        if (!rgb) return STT_INVALID_FONT;
        if (index<info->alpha.bytes) a=alpha[index];
        for (unsigned k=0; k<3; ++k) v[k]=rgb[k];
    } else {
        if (t==0 && info->alpha.bytes==2 && u16(alpha)==v[0]) a=0;
        if (t==2 && info->alpha.bytes==6 && u16(alpha)==v[0] &&
            u16(alpha+2)==v[1] && u16(alpha+4)==v[2]) a=0;
        if (b==16) for (unsigned k=0; k<4; ++k) v[k] >>= 8;
        if (b<8) v[0] *= 255/((1u<<b)-1);
        if (t==4 || t==6) a=v[info->channels-1];
        if (t==0 || t==4) v[1]=v[2]=v[0];
    }
    d[0]=premul(v[2],a); d[1]=premul(v[1],a); d[2]=premul(v[0],a); d[3]=(uint8_t)a;
    return STT_OK;
}

stt_status stt_png_decode(stt_bitmap dst, const stt_strike_image *im, stt_memory scratch)
{
    png_info info;
    stt_status rc=header(im,&info);
    if (rc) return rc;
    if (scratch.bytes < POOL_BYTES + info.raw + 1 || !scratch.data) return STT_SCRATCH_FULL;
    size_t width=4*im->width;
    if (!dst.data || dst.stride<width || dst.bytes<width ||
        im->height-1 > (dst.bytes-width)/dst.stride) return STT_TARGET_TOO_SMALL;
    uint8_t *next=(uint8_t *)scratch.data+POOL_BYTES;
    z_stream z;
    stt_memory pool;
    rc=start(&z,&pool,scratch,(stt_memory){next,info.raw+1},15);
    if (rc) return rc;
    rc=chunks(im,&info,&z);
    inflateEnd(&z);
    if (rc) return rc;
    unsigned step=(info.bits*info.channels+7)/8;
    for (unsigned j=info.interlace; j<=7*info.interlace; ++j) {
        const unsigned *pass=passes[j];
        unsigned n=pass_bytes(&info,pass);
        if (!n) continue;
        uint8_t *prev=NULL;
        for (unsigned y=pass[1]; y<im->height; y+=pass[3]) {
            int method=*next++;
            if (method>4) return STT_INVALID_FONT;
            for (unsigned k=0; k<n && method; ++k) {
                int a=k>=step ? next[k-step] : 0;
                int b=prev ? prev[k] : 0;
                int c=prev && k>=step ? prev[k-step] : 0;
                next[k] += method==1 ? a : method==2 ? b : method==3 ? (a+b)/2 : paeth(a,b,c);
            }
            for (unsigned x=pass[0], i=0; x<im->width; x+=pass[2],++i) {
                unsigned col=im->flipped ? im->width-1-x : x;
                rc=paint(&info,next,i,dst.data+y*dst.stride+4*col);
                if (rc) return rc;
            }
            prev=next;
            next+=n;
        }
    }
    return STT_OK;
}
