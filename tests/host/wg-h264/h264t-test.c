/* Host harness for build/ntdll-unix/wg_transform_h264_ios.c with a stub
 * decoder (no VideoToolbox): run by tests/host/check-wg-h264.py. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include "wg_parser_backend_ios.h"
#include "mini.h"
#include "wg_transform_h264_ios.c"

/* stub backend: a "picture" is a struct with w,h and a fill byte; decode emits one per AU in decode order */
struct pic { int w, h; unsigned char y, u, v; unsigned char *yb, *uvb; };
static int opened, open_count, last_avcc_len; static unsigned char last_avcc[256];
static int decoded_len_sum; static unsigned char last_pack[4096]; static int last_pack_len;
static int st_supports(int c){ return c == MAV_BACKEND_H264; }
static void *st_open(int c, const uint8_t *x, uint32_t n, uint32_t w, uint32_t h, char *why, size_t ws){ open_count++; memcpy(last_avcc, x, n < 256 ? n : 256); last_avcc_len = n; opened = 1; return (void*)1; }
static int pic_w = 64, pic_h = 36; static unsigned char fill = 0;
static int st_decode(void *d, const uint8_t *data, uint32_t size, int64_t pts, int64_t dur, int key, mav_vframe_emit emit, void *ctx){
    struct pic *p = calloc(1, sizeof *p); int i;
    memcpy(last_pack, data, size < 4096 ? size : 4096); last_pack_len = size; decoded_len_sum += size;
    p->w = pic_w; p->h = pic_h; p->y = fill; p->u = fill + 1; p->v = fill + 2; fill += 10;
    p->yb = malloc(80 * pic_h); p->uvb = malloc(80 * ((pic_h+1)/2));
    memset(p->yb, p->y, 80 * pic_h);
    for (i = 0; i < 80 * ((pic_h+1)/2); i += 2) { p->uvb[i] = p->u; p->uvb[i+1] = p->v; }
    emit(ctx, p, pts, dur); return 0; }
static int st_map(void *f, struct mav_vplanes *pl){ struct pic *p = f; pl->y = p->yb; pl->uv = p->uvb; pl->y_stride = 80; pl->uv_stride = 80; pl->width = p->w; pl->height = p->h; pl->full_range = 0; return 0; }
static void st_unmap(void *f){}
static int released; static void st_release(void *f){ struct pic *p = f; free(p->yb); free(p->uvb); free(p); released++; }
static void st_flush(void *d){} static void st_close(void *d){ opened = 0; }
static const struct mav_video_backend stub = { "stub", st_supports, st_open, st_decode, st_map, st_unmap, st_release, st_flush, st_close };

static int fails;
#define CHECK(c, m) do { if (c) printf("ok   %s\n", m); else { printf("FAIL %s\n", m); fails++; } } while (0)

static wg_transform_t mk(int w, int h, const GUID *outsub, int sps_profile_unused)
{
    MFVIDEOFORMAT in = {0}, out = {0};
    struct wg_transform_create_params p = {0};
    in.dwSize = sizeof in; in.guidFormat = h264t_sub_H264; in.videoInfo.dwWidth = w; in.videoInfo.dwHeight = h;
    in.videoInfo.FramesPerSecond.Numerator = 30; in.videoInfo.FramesPerSecond.Denominator = 1;
    out = in; out.guidFormat = *outsub;
    p.input_type.major = h264t_MFMediaType_Video; p.input_type.format_size = sizeof in; p.input_type.u.video = &in;
    p.output_type.major = h264t_MFMediaType_Video; p.output_type.format_size = sizeof out; p.output_type.u.video = &out;
    CHECK(h264t_create(&p) == STATUS_SUCCESS && p.transform, "create H.264 -> output");
    return p.transform;
}

static HRESULT push(wg_transform_t t, const unsigned char *b, unsigned n, long long pts)
{
    struct wg_sample s = {0}; HRESULT hr = E_FAIL;
    s.data = (UINT64)(UINT_PTR)b; s.size = n; s.max_size = n; s.pts = pts; s.flags = WG_SAMPLE_FLAG_HAS_PTS;
    h264t_push_data(t, &s, &hr); return hr;
}
static HRESULT readf(wg_transform_t t, unsigned char *buf, unsigned max, unsigned stride, struct wg_sample *out)
{
    HRESULT hr = E_FAIL; NTSTATUS st;
    memset(out, 0, sizeof *out); out->data = (UINT64)(UINT_PTR)buf; out->max_size = max; out->stride = stride;
    st = h264t_read_data(t, out, &hr); if (st) return HRESULT_FROM_NT(st); return hr;
}

int main(void)
{
    /* SPS (main profile 77, level 30), PPS, IDR, with 4- and 3-byte start codes and an AUD */
    static const unsigned char idr[] = { 0,0,0,1, 0x09,0xf0, 0,0,0,1, 0x67,77,0x40,30,0xaa,0xbb, 0,0,1, 0x68,0xce,0x3c,0x80, 0,0,1, 0x65,0x88,0x84,0x21 };
    static const unsigned char pfr[] = { 0,0,0,1, 0x41,0x9a,0x11 };
    unsigned char buf[80 * 48 * 3 / 2 + 64];
    struct wg_sample o; HRESULT hr; MFVIDEOFORMAT got; struct wg_media_type mt;
    wg_transform_t t;
    h264t_backend_override = &stub;

    t = mk(64, 36, &h264t_sub_NV12, 0);
    CHECK(push(t, pfr, sizeof pfr, 0) == S_OK && !opened, "P frame before any SPS: dropped, no decoder");
    CHECK(push(t, idr, sizeof idr, 0) == S_OK && opened && open_count == 1, "SPS+PPS+IDR opens the decoder once");
    CHECK(last_avcc_len == 8 + 6 + 1 + 2 + 4 && last_avcc[0] == 1 && last_avcc[1] == 77 && last_avcc[3] == 30 &&
          last_avcc[4] == 0xff && last_avcc[5] == 0xe1 && last_avcc[8] == 0x67 && last_avcc[14] == 1 && last_avcc[17] == 0x68,
          "avcC built from the in-band SPS/PPS (4-byte lengths)");
    CHECK(last_pack_len == 4 + 4 && last_pack[3] == 4 && last_pack[4] == 0x65, "access unit re-packed: IDR only, length-prefixed (AUD/SPS/PPS dropped)");
    CHECK(readf(t, buf, sizeof buf, 0, &o) == MF_E_TRANSFORM_NEED_MORE_INPUT, "held for reordering (main profile, depth 4)");
    push(t, pfr, sizeof pfr, 3*333333); push(t, pfr, sizeof pfr, 1*333333); push(t, pfr, sizeof pfr, 2*333333);
    CHECK(open_count == 1, "same SPS/PPS later: decoder not reopened");
    push(t, pfr, sizeof pfr, 4*333333);
    hr = readf(t, buf, sizeof buf, 0, &o);
    CHECK(hr == MF_E_TRANSFORM_STREAM_CHANGE, "64x36 pictures vs a 64x36 type: 16-aligned 64x48 -> one STREAM_CHANGE");
    memset(&got, 0, sizeof got); mt.u.video = &got; mt.format_size = sizeof got;
    CHECK(h264t_get_output_type(t, &mt) == STATUS_SUCCESS && got.videoInfo.dwWidth == 64 && got.videoInfo.dwHeight == 48 &&
          got.videoInfo.MinimumDisplayAperture.Area.cx == 64 && got.videoInfo.MinimumDisplayAperture.Area.cy == 36 &&
          IsEqualGUID(&got.guidFormat, &h264t_sub_NV12), "output type: 64x48 with a 64x36 display aperture, NV12");
    memset(buf, 0x77, sizeof buf);
    hr = readf(t, buf, sizeof buf, 64, &o);
    CHECK(hr == S_OK && o.size == 64*48*3/2 && o.pts == 0 && (o.flags & WG_SAMPLE_FLAG_HAS_PTS), "first picture: NV12 at stride 64, pts 0");
    CHECK(buf[0] == 0 && buf[64*35] == 0 && buf[64*48] == 1 && buf[64*48+1] == 2 && buf[64*48+64*17] == 1, "Y and interleaved UV planes copied");
    hr = readf(t, buf, sizeof buf, 64, &o);
    CHECK(hr == MF_E_TRANSFORM_NEED_MORE_INPUT, "only one picture beyond the reorder depth is ready");
    h264t_drain(t);
    { long long p[4]; int i, okp = 1;
      for (i = 0; i < 4; i++) { if (readf(t, buf, sizeof buf, 64, &o) != S_OK) okp = 0; p[i] = o.pts; }
      CHECK(okp && p[0] == 333333 && p[1] == 666666 && p[2] == 999999 && p[3] == 1333332, "drain: the rest in presentation order"); }
    CHECK(readf(t, buf, sizeof buf, 64, &o) == MF_E_TRANSFORM_NEED_MORE_INPUT, "drained: need more input");
    CHECK(readf(t, buf, 100, 64, &o) == MF_E_TRANSFORM_NEED_MORE_INPUT, "nothing ready: no size error");
    h264t_destroy(t);
    CHECK(released == 5, "every picture released");

    /* I420 output, baseline (no reordering), changed SPS reopens */
    released = 0; open_count = 0; fill = 0;
    { static const unsigned char idr66[] = { 0,0,1, 0x67,66,0xc0,30,0x11, 0,0,1, 0x68,0xce,0x38,0x80, 0,0,1, 0x65,0x88 };
      static const unsigned char idr66b[] = { 0,0,1, 0x67,66,0xc0,31,0x22, 0,0,1, 0x68,0xce,0x38,0x80, 0,0,1, 0x65,0x99 };
      t = mk(64, 48, &h264t_sub_I420, 0);
      pic_h = 48;
      push(t, idr66, sizeof idr66, 10);
      hr = readf(t, buf, sizeof buf, 0, &o);
      CHECK(hr == S_OK && o.size == 64*48*3/2, "baseline: no holding, I420 out at the aligned width");
      CHECK(buf[64*48] == 1 && buf[64*48 + 32*24] == 2, "I420: U plane then V plane");
      push(t, idr66b, sizeof idr66b, 20);
      CHECK(open_count == 2, "new SPS: decoder reopened");
      CHECK(readf(t, buf, 10, 0, &o) == HRESULT_FROM_NT(STATUS_BUFFER_TOO_SMALL), "too-small output sample refused");
      h264t_flush(t);
      CHECK(readf(t, buf, sizeof buf, 0, &o) == MF_E_TRANSFORM_NEED_MORE_INPUT, "flush drops held pictures");
      h264t_destroy(t);
    }
    { MFVIDEOFORMAT in = {0}, out = {0}; struct wg_transform_create_params p = {0};
      in.guidFormat = h264t_sub_H264; out.guidFormat = h264t_sub_H264;
      p.input_type.major = h264t_MFMediaType_Video; p.input_type.format_size = sizeof in; p.input_type.u.video = &in;
      p.output_type.major = h264t_MFMediaType_Video; p.output_type.format_size = sizeof out; p.output_type.u.video = &out;
      CHECK(h264t_create(&p) == STATUS_NOT_SUPPORTED, "an output that is not raw video is refused");
      setenv("MADEIRA_WG_H264", "0", 1); out.guidFormat = h264t_sub_NV12;
      CHECK(h264t_create(&p) == STATUS_NOT_SUPPORTED, "MADEIRA_WG_H264=0 restores the refusal");
    }
    { /* the probe h264_decoder_create runs: zero-sized H.264 input, 1920x1080 I420 */
      MFVIDEOFORMAT in = {0}, out = {0}; struct wg_transform_create_params p = {0};
      static const GUID es = {0x3f40f4f0, 0x5622, 0x4ff8, {0xb6, 0xd8, 0xa1, 0x7a, 0x58, 0x4b, 0xee, 0x5e}};
      unsetenv("MADEIRA_WG_H264");
      in.dwSize = out.dwSize = sizeof in; in.guidFormat = h264t_sub_H264; out.guidFormat = h264t_sub_I420;
      out.videoInfo.dwWidth = 1920; out.videoInfo.dwHeight = 1080;
      p.input_type.major = h264t_MFMediaType_Video; p.input_type.format_size = sizeof in; p.input_type.u.video = &in;
      p.output_type.major = h264t_MFMediaType_Video; p.output_type.format_size = sizeof out; p.output_type.u.video = &out;
      CHECK(h264t_create(&p) == STATUS_SUCCESS, "support probe (no input size) accepted"); h264t_destroy(p.transform);
      in.guidFormat = es;
      CHECK(h264t_create(&p) == STATUS_SUCCESS, "MFVideoFormat_H264_ES accepted"); h264t_destroy(p.transform);
    }
    printf(fails ? "FAILED\n" : "PASS\n");
    return fails != 0;
}
