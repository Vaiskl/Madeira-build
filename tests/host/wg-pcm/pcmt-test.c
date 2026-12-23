/* Host harness for build/ntdll-unix/wg_transform_pcm_ios.c (pcmt). */
#include "mini.h"
#include "helpers.inc"            /* winegstreamer's audio helpers, extracted by check-wg-pcm.py */
#include "wg_transform_pcm_ios.c"
#include <math.h>

static int fails;
#define CHECK(c, ...) do { if (c) { printf("ok   "); } else { printf("FAIL "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static WAVEFORMATEXTENSIBLE mk( UINT tag, UINT ch, UINT rate, UINT bits, BOOL ext, UINT32 mask, UINT32 *size )
{
    WAVEFORMATEXTENSIBLE w; memset( &w, 0, sizeof(w) );
    w.Format.wFormatTag = ext ? WAVE_FORMAT_EXTENSIBLE : tag;
    w.Format.nChannels = ch; w.Format.nSamplesPerSec = rate; w.Format.wBitsPerSample = bits;
    w.Format.nBlockAlign = ch * bits / 8; w.Format.nAvgBytesPerSec = rate * w.Format.nBlockAlign;
    if (ext)
    {
        GUID sub = { tag, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
        w.Format.cbSize = 22; w.Samples.wValidBitsPerSample = bits; w.dwChannelMask = mask; w.SubFormat = sub;
        *size = sizeof(WAVEFORMATEXTENSIBLE);
    }
    else *size = sizeof(WAVEFORMATEX);
    return w;
}

static wg_transform_t create( WAVEFORMATEXTENSIBLE *in, UINT32 isz, WAVEFORMATEXTENSIBLE *out, UINT32 osz, NTSTATUS *st )
{
    struct wg_transform_create_params p; memset( &p, 0, sizeof(p) );
    p.input_type.major = madeira_MFMediaType_Audio; p.input_type.format_size = isz; p.input_type.u.format = in;
    p.output_type.major = madeira_MFMediaType_Audio; p.output_type.format_size = osz; p.output_type.u.format = out;
    *st = pcmt_create( &p );
    return p.transform;
}

/* push everything, drain, read everything; returns output byte count */
static size_t run( wg_transform_t h, const BYTE *src, size_t n, size_t chunk, BYTE *dst, size_t cap, UINT32 read_max, INT64 *first_pts, BOOL *pts_monotonic )
{
    size_t got = 0, off = 0; HRESULT r; INT64 last = INT64_MIN; BOOL first = TRUE;
    *pts_monotonic = TRUE;
    while (off < n || 1)
    {
        struct wg_sample s; memset( &s, 0, sizeof(s) );
        if (off < n)
        {
            size_t take = n - off < chunk ? n - off : chunk;
            s.data = (UINT64)(UINT_PTR)(src + off); s.size = take; s.max_size = take;
            if (off == 0) { s.pts = 1000000; s.flags = WG_SAMPLE_FLAG_HAS_PTS; }
            pcmt_push_data( h, &s, &r );
            if (r == MF_E_NOTACCEPTING) { fprintf( stderr, "not accepting with output drained\n" ); return 0; }
            off += take;
        }
        else pcmt_drain( h );
        for (;;)
        {
            struct wg_sample o; memset( &o, 0, sizeof(o) );
            o.data = (UINT64)(UINT_PTR)(dst + got); o.max_size = read_max < cap - got ? read_max : (UINT32)(cap - got);
            pcmt_read_data( h, &o, &r );
            if (r != S_OK || !o.size) break;
            if (o.flags & WG_SAMPLE_FLAG_HAS_PTS)
            {
                if (first) { *first_pts = o.pts; first = FALSE; }
                if (o.pts < last) *pts_monotonic = FALSE;
                last = o.pts;
            }
            got += o.size;
        }
        if (off >= n) break;
    }
    return got;
}

int main( void )
{
    UINT32 isz, osz; NTSTATUS st; wg_transform_t h; INT64 fp = 0; BOOL mono;
    enum { N = 4800 };
    static float sine[N * 2]; static BYTE out[1 << 20];
    int i;
    for (i = 0; i < N; i++) sine[2 * i] = sine[2 * i + 1] = 0.5f * sinf( 2 * 3.14159265f * 440 * i / 48000.0f );

    /* 1. float 48k stereo -> s16 44.1k stereo (the classic AAC -> mix format) */
    {
        WAVEFORMATEXTENSIBLE in = mk( WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 32, FALSE, 0, &isz );
        WAVEFORMATEXTENSIBLE o = mk( WAVE_FORMAT_PCM, 2, 44100, 16, FALSE, 0, &osz );
        size_t got; double peak = 0; INT16 *s16 = (INT16 *)out;
        h = create( &in, isz, &o, osz, &st );
        CHECK( st == 0 && h, "f32 48k 2ch -> s16 44.1k 2ch created" );
        got = run( h, (BYTE *)sine, sizeof(sine), 3840, out, sizeof(out), 4096, &fp, &mono );
        CHECK( got % 4 == 0, "output whole frames (%zu bytes)", got );
        CHECK( got / 4 >= 4400 - 64 && got / 4 <= 4410 + 64, "about 4410 frames out for 4800 in (%zu)", got / 4 );
        for (i = 200; i < (int)(got / 2) - 200; i++) if (fabs( s16[i] / 32768.0 ) > peak) peak = fabs( s16[i] / 32768.0 );
        CHECK( peak > 0.45 && peak < 0.55, "amplitude kept (peak %.3f)", peak );
        CHECK( fp == 1000000 && mono, "pts from the first input, increasing (first %lld)", (long long)fp );
        pcmt_destroy( h );
    }
    /* 2. s16 stereo -> float 5.1 extensible, and 24-bit both ways */
    {
        static INT16 s16in[N * 2];
        WAVEFORMATEXTENSIBLE in = mk( WAVE_FORMAT_PCM, 2, 48000, 16, FALSE, 0, &isz );
        WAVEFORMATEXTENSIBLE o = mk( WAVE_FORMAT_IEEE_FLOAT, 6, 48000, 32, TRUE, 0x3f, &osz );
        size_t got;
        for (i = 0; i < N * 2; i++) s16in[i] = (INT16)(sine[i] * 32767);
        h = create( &in, isz, &o, osz, &st );
        CHECK( st == 0 && h, "s16 2ch -> f32 5.1 (extensible) created" );
        got = run( h, (BYTE *)s16in, sizeof(s16in), 1000, out, sizeof(out), 1 << 16, &fp, &mono );
        CHECK( got == (size_t)N * 6 * 4, "same rate: exactly %d frames of 24 bytes (%zu bytes)", N, got );
        pcmt_destroy( h );
    }
    {
        static BYTE s24[N * 2 * 3]; BYTE back[N * 2 * 3 + 64];
        WAVEFORMATEXTENSIBLE a = mk( WAVE_FORMAT_PCM, 2, 48000, 24, TRUE, 3, &isz );
        WAVEFORMATEXTENSIBLE b = mk( WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 32, FALSE, 0, &osz );
        size_t got; int bad = 0;
        for (i = 0; i < N * 2; i++) { INT32 v = (INT32)(sine[i] * 8388607); s24[3*i] = v; s24[3*i+1] = v >> 8; s24[3*i+2] = v >> 16; }
        h = create( &a, isz, &b, osz, &st );
        got = run( h, s24, sizeof(s24), 999 * 6, out, sizeof(out), 1 << 16, &fp, &mono );
        for (i = 0; i < N * 2 && (size_t)i * 4 < got; i++) if (fabsf( ((float *)out)[i] - sine[i] ) > 1e-4f) bad++;
        CHECK( st == 0 && got == sizeof(sine) && !bad, "s24 -> f32 exact (%zu bytes, %d off)", got, bad );
        pcmt_destroy( h );
        h = create( &b, osz, &a, isz, &st );
        got = run( h, (BYTE *)sine, sizeof(sine), 4096, back, sizeof(back), 1 << 16, &fp, &mono );
        bad = 0;
        for (i = 0; i < N * 2; i++)
        {
            INT32 v = (INT32)((UINT32)back[3*i] << 8 | (UINT32)back[3*i+1] << 16 | (UINT32)back[3*i+2] << 24) >> 8;
            INT32 w = (INT32)((UINT32)s24[3*i] << 8 | (UINT32)s24[3*i+1] << 16 | (UINT32)s24[3*i+2] << 24) >> 8;
            if (abs( v - w ) > 2) bad++;
        }
        CHECK( st == 0 && got == sizeof(s24) && !bad, "f32 -> s24 round trip (%zu bytes, %d off)", got, bad );
        pcmt_destroy( h );
    }
    /* 3. protocol: not accepting while output waits; small reads; flush; output type */
    {
        WAVEFORMATEXTENSIBLE in = mk( WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 32, FALSE, 0, &isz );
        WAVEFORMATEXTENSIBLE o = mk( WAVE_FORMAT_PCM, 2, 48000, 16, FALSE, 0, &osz );
        struct wg_sample s; HRESULT r; UINT32 acc; BYTE small[6]; WAVEFORMATEXTENSIBLE got_t; struct wg_media_type mt;
        h = create( &in, isz, &o, osz, &st );
        memset( &s, 0, sizeof(s) ); s.data = (UINT64)(UINT_PTR)sine; s.size = s.max_size = 4096;
        pcmt_push_data( h, &s, &r );
        pcmt_get_status( h, &acc );
        CHECK( r == S_OK && !acc, "output waiting: accepts_input = 0" );
        pcmt_push_data( h, &s, &r );
        CHECK( r == MF_E_NOTACCEPTING, "second push refused while output waits" );
        memset( &s, 0, sizeof(s) ); s.data = (UINT64)(UINT_PTR)small; s.max_size = 6;
        pcmt_read_data( h, &s, &r );
        CHECK( r == S_OK && s.size == 4, "6-byte read takes one 4-byte frame (%u)", s.size );
        s.max_size = 3; s.size = 0;
        st = pcmt_read_data( h, &s, &r );
        CHECK( st == STATUS_BUFFER_TOO_SMALL, "a read smaller than a frame is too small" );
        pcmt_flush( h );
        pcmt_get_status( h, &acc );
        CHECK( acc, "flush empties the output" );
        memset( &mt, 0, sizeof(mt) ); mt.u.format = &got_t; mt.format_size = sizeof(got_t);
        st = pcmt_get_output_type( h, &mt );
        CHECK( st == 0 && got_t.Format.wBitsPerSample == 16 && got_t.Format.nSamplesPerSec == 48000, "output type reported" );
        o = mk( WAVE_FORMAT_IEEE_FLOAT, 1, 22050, 32, FALSE, 0, &osz );
        mt.u.format = &o; mt.format_size = osz; mt.major = madeira_MFMediaType_Audio;
        st = pcmt_set_output_type( h, &mt );
        CHECK( st == 0 && h && pcmt_get( h )->out.channels == 1 && pcmt_get( h )->out.rate == 22050, "output type changed to f32 mono 22.05k" );
        pcmt_destroy( h );
    }
    /* 4. refusals */
    {
        WAVEFORMATEXTENSIBLE in = mk( 0x161, 2, 44100, 16, FALSE, 0, &isz );   /* WMA */
        WAVEFORMATEXTENSIBLE o = mk( WAVE_FORMAT_PCM, 2, 44100, 16, FALSE, 0, &osz );
        h = create( &in, isz, &o, osz, &st );
        CHECK( st == STATUS_NOT_SUPPORTED && !h, "WMA input is not this transform's" );
        in = mk( WAVE_FORMAT_PCM, 2, 44100, 12, FALSE, 0, &isz );
        h = create( &in, isz, &o, osz, &st );
        CHECK( st == STATUS_NOT_SUPPORTED, "12-bit PCM refused" );
        in = mk( WAVE_FORMAT_PCM, 2, 44100, 16, FALSE, 0, &isz );
        setenv( "MADEIRA_WG_PCM", "0", 1 );
        h = create( &in, isz, &o, osz, &st );
        CHECK( st == STATUS_NOT_SUPPORTED && !h, "MADEIRA_WG_PCM=0 refuses" );
        unsetenv( "MADEIRA_WG_PCM" );
        CHECK( pcmt_get( 0 ) == NULL && pcmt_destroy( 0 ) == STATUS_INVALID_HANDLE, "bad handle" );
    }
    if (!fails) printf( "PASS\n" );
    return fails != 0;
}
