/* H.264 wg_transform on VideoToolbox.                        (MADEIRA h264t)
 *
 * #included by winegstreamer_unixlib_ios.c after the WMA transform; it uses
 * that file's Wine headers and the wg_parser's decoder backend contract
 * (wg_parser_backend_ios.h, mav_apple_video_backend in wg_parser_apple_ios.c).
 *
 * WHY: Unreal Engine 5's media player (ElectraPlayer) does not open an MP4
 * through Media Foundation's source resolver. It parses the file itself and
 * feeds the H.264 access units to the system decoder MFT, CLSID_CMSH264DecoderMFT
 * (msmpeg2vdec.dll, which creates winegstreamer's wg_h264_decoder: its
 * video_decoder.c probes and then drives a wg_transform). This
 * port's wg_transform refused anything but WMA, and msmpeg2vdec.dll was not in
 * the farm, so every video surface stayed white (The Complex: Expedition:
 * intro, cutscenes, the Options menu background; the white labels on the
 * white video were the "missing text").
 *
 * WHAT: an input H.264 Annex-B byte stream (the MFT's input: start codes,
 * SPS/PPS in-band before key frames), output NV12, I420/IYUV or YV12 in the
 * caller's sample, in PRESENTATION order:
 *
 *   push_data   split the sample into NAL units; SPS/PPS (7/8) update the
 *               parameter sets and, when they change, reopen the decoder from
 *               an avcC built from them; AUD (9) and filler (12) are dropped;
 *               the rest of the access unit is re-packed with 4-byte length
 *               prefixes and decoded (VideoToolbox, hardware, decode order).
 *   reorder     decoded pictures wait in a PTS-sorted queue until more than
 *               `depth` of them are held (0 for Baseline profile, else 4), or
 *               a drain releases them all.
 *   read_data   MF_E_TRANSFORM_NEED_MORE_INPUT with nothing ready;
 *               MF_E_TRANSFORM_STREAM_CHANGE once when the picture size
 *               differs from the output type's (the type then reports the
 *               16-aligned size with the real one as the display aperture,
 *               as the Windows decoder does); else one picture, copied at the
 *               sample's stride (16-aligned width if 0) with 16-aligned plane
 *               heights, the layout MFCalculateImageSize assumes.
 *
 * MADEIRA_WG_H264=0 restores the refusal (wg_transform_create returns
 * STATUS_NOT_SUPPORTED for video, as before).
 */

#define H264T_MAGIC 0x34363248  /* 'H264' */
#define H264T_MAX_NALS 256
#define H264T_MAX_PPS 16
#define H264T_MAX_HELD 16
#define H264T_LOG_MAX 48

static unsigned int h264t_log_count;
#define H264T_LOG( fmt, ... )                                                        \
    do {                                                                             \
        unsigned int _n = __atomic_add_fetch( &h264t_log_count, 1, __ATOMIC_RELAXED ); \
        if (_n <= H264T_LOG_MAX)                                                     \
            dprintf( 2, "[h264t] " fmt, ## __VA_ARGS__ );                            \
    } while (0)

static const GUID h264t_MFMediaType_Video =
    {0x73646976, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
#define H264T_FOURCC_GUID(fcc) {fcc, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}}
static const GUID h264t_sub_H264 = H264T_FOURCC_GUID(0x34363248);  /* 'H264' */
/* MFVideoFormat_H264_ES: the decoder MFT accepts it too, same Annex-B bytes */
static const GUID h264t_sub_H264_ES = {0x3f40f4f0, 0x5622, 0x4ff8, {0xb6, 0xd8, 0xa1, 0x7a, 0x58, 0x4b, 0xee, 0x5e}};
static const GUID h264t_sub_NV12 = H264T_FOURCC_GUID(0x3231564e);  /* 'NV12' */
static const GUID h264t_sub_I420 = H264T_FOURCC_GUID(0x30323449);  /* 'I420' */
static const GUID h264t_sub_IYUV = H264T_FOURCC_GUID(0x56555949);  /* 'IYUV' */
static const GUID h264t_sub_YV12 = H264T_FOURCC_GUID(0x32315659);  /* 'YV12' */

enum h264t_out { H264T_OUT_NV12 = 1, H264T_OUT_I420 = 2, H264T_OUT_YV12 = 3 };

struct h264t_frame
{
    void *pic;            /* the backend's picture */
    INT64 pts;
    INT64 duration;
};

struct h264t_transform
{
    UINT32 magic;
    pthread_mutex_t lock;
    const struct mav_video_backend *be;
    void *dec;

    /* parameter sets, last seen */
    BYTE *sps; UINT32 sps_len;
    BYTE *pps[H264T_MAX_PPS]; UINT32 pps_len[H264T_MAX_PPS]; UINT32 npps;
    BOOL params_dirty;
    UINT32 depth;         /* pictures held back for presentation order */

    /* decoded pictures, PTS order */
    struct h264t_frame held[H264T_MAX_HELD];
    UINT32 nheld;
    BOOL draining;

    /* output */
    MFVIDEOFORMAT *out_fmt; UINT32 out_fmt_size;    /* what get_output_type reports */
    enum h264t_out out_kind;
    UINT32 cfg_w, cfg_h;  /* frame size of the output type the caller set */
    UINT32 pic_w, pic_h;  /* last decoded picture */
    BOOL change_pending;

    /* timing */
    INT64 next_pts;
    INT64 frame_dur;      /* 100 ns, from the input type's frame rate */

    /* repacking scratch */
    BYTE *pack; UINT32 pack_cap;
    UINT32 pushes, pictures, outputs, decode_errors;
};

static const struct mav_video_backend *h264t_backend_override;   /* host test */

static BOOL h264t_enabled(void)
{
    const char *e = getenv( "MADEIRA_WG_H264" );
    return !(e && e[0] == '0');
}

static struct h264t_transform *h264t_get( wg_transform_t handle )
{
    struct h264t_transform *t = (struct h264t_transform *)(UINT_PTR)handle;
    if (!t || t->magic != H264T_MAGIC) return NULL;
    return t;
}

static const MFVIDEOFORMAT *h264t_video_format( const struct wg_media_type *type )
{
    if (!IsEqualGUID( &type->major, &h264t_MFMediaType_Video )) return NULL;
    if (!type->u.video || type->format_size < sizeof(MFVIDEOFORMAT)) return NULL;
    return type->u.video;
}

static enum h264t_out h264t_out_kind( const GUID *sub )
{
    if (IsEqualGUID( sub, &h264t_sub_NV12 )) return H264T_OUT_NV12;
    if (IsEqualGUID( sub, &h264t_sub_I420 ) || IsEqualGUID( sub, &h264t_sub_IYUV )) return H264T_OUT_I420;
    if (IsEqualGUID( sub, &h264t_sub_YV12 )) return H264T_OUT_YV12;
    return 0;
}

static UINT32 h264t_align16( UINT32 v ) { return (v + 15) & ~15u; }

/* Annex-B: the NAL units of one buffer, start codes removed. */
static UINT32 h264t_split( const BYTE *p, UINT32 n, const BYTE **nal, UINT32 *len, UINT32 max )
{
    UINT32 i = 0, count = 0, start = ~0u;

    while (i + 3 <= n)
    {
        if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1)
        {
            if (start != ~0u && count < max)
            {
                UINT32 end = i;
                while (end > start && p[end - 1] == 0) end--;   /* the 4-byte start code's leading zero, trailing_zero_8bits */
                if (end > start) { nal[count] = p + start; len[count] = end - start; count++; }
            }
            i += 3;
            start = i;
            continue;
        }
        i++;
    }
    if (start == ~0u)
    {
        /* No start code at all: one NAL unit, as some muxers hand single units. */
        if (n && max) { nal[0] = p; len[0] = n; return 1; }
        return 0;
    }
    if (start < n && count < max) { nal[count] = p + start; len[count] = n - start; count++; }
    return count;
}

static BOOL h264t_set_bytes( BYTE **dst, UINT32 *dst_len, const BYTE *src, UINT32 len )
{
    BYTE *copy;
    if (*dst && *dst_len == len && !memcmp( *dst, src, len )) return FALSE;
    if (!(copy = malloc( len ))) return FALSE;
    memcpy( copy, src, len );
    free( *dst );
    *dst = copy;
    *dst_len = len;
    return TRUE;
}

static void h264t_note_pps( struct h264t_transform *t, const BYTE *p, UINT32 len )
{
    UINT32 i;
    for (i = 0; i < t->npps; i++)
        if (t->pps_len[i] == len && !memcmp( t->pps[i], p, len )) return;
    if (t->npps == H264T_MAX_PPS)
    {
        free( t->pps[0] );
        memmove( t->pps, t->pps + 1, (H264T_MAX_PPS - 1) * sizeof(t->pps[0]) );
        memmove( t->pps_len, t->pps_len + 1, (H264T_MAX_PPS - 1) * sizeof(t->pps_len[0]) );
        t->npps--;
    }
    t->pps[t->npps] = NULL; t->pps_len[t->npps] = 0;
    if (h264t_set_bytes( &t->pps[t->npps], &t->pps_len[t->npps], p, len ))
    {
        t->npps++;
        t->params_dirty = TRUE;
    }
}

static void h264t_release_held( struct h264t_transform *t )
{
    UINT32 i;
    for (i = 0; i < t->nheld; i++)
        if (t->held[i].pic && t->be) t->be->release( t->held[i].pic );
    t->nheld = 0;
}

static void h264t_close_decoder( struct h264t_transform *t )
{
    h264t_release_held( t );
    if (t->dec && t->be) t->be->close( t->dec );
    t->dec = NULL;
}

/* avcC from the current SPS and PPS set, 4-byte NAL lengths. */
static BOOL h264t_open_decoder( struct h264t_transform *t )
{
    UINT32 size = 7 + 2 + t->sps_len + 1, i, pos;
    char why[256] = "";
    BYTE *avcc;

    if (!t->sps || !t->npps || t->sps_len < 4 || !t->be) return FALSE;
    for (i = 0; i < t->npps; i++) size += 2 + t->pps_len[i];
    if (!(avcc = malloc( size ))) return FALSE;
    avcc[0] = 1;
    avcc[1] = t->sps[1]; avcc[2] = t->sps[2]; avcc[3] = t->sps[3];
    avcc[4] = 0xff;                       /* 4-byte NAL lengths */
    avcc[5] = 0xe1;                       /* one SPS */
    avcc[6] = (BYTE)(t->sps_len >> 8); avcc[7] = (BYTE)t->sps_len;
    memcpy( avcc + 8, t->sps, t->sps_len );
    pos = 8 + t->sps_len;
    avcc[pos++] = (BYTE)t->npps;
    for (i = 0; i < t->npps; i++)
    {
        avcc[pos++] = (BYTE)(t->pps_len[i] >> 8); avcc[pos++] = (BYTE)t->pps_len[i];
        memcpy( avcc + pos, t->pps[i], t->pps_len[i] );
        pos += t->pps_len[i];
    }

    h264t_close_decoder( t );
    t->dec = t->be->open( MAV_BACKEND_H264, avcc, pos, t->cfg_w, t->cfg_h, why, sizeof(why) );
    free( avcc );
    /* Baseline (66) has no B pictures: decode order is presentation order. */
    t->depth = (t->sps[1] == 66) ? 0 : 4;
    t->params_dirty = FALSE;
    H264T_LOG( "decoder %s: profile %u level %u, %u PPS, reorder depth %u%s%s (transform %p)\n",
               t->dec ? "opened" : "NOT opened", t->sps[1], t->sps[3], t->npps, t->depth,
               t->dec ? "" : ": ", t->dec ? "" : why, t );
    return t->dec != NULL;
}

struct h264t_emit_ctx { struct h264t_transform *t; };

static void h264t_emit( void *ctx, void *pic, int64_t pts, int64_t duration )
{
    struct h264t_transform *t = ((struct h264t_emit_ctx *)ctx)->t;
    UINT32 i;

    if (t->nheld == H264T_MAX_HELD)
    {
        /* Should not happen (depth <= 4); never grow without bound. */
        t->be->release( pic );
        return;
    }
    i = t->nheld;
    while (i > 0 && t->held[i - 1].pts > pts) { t->held[i] = t->held[i - 1]; i--; }
    t->held[i].pic = pic;
    t->held[i].pts = pts;
    t->held[i].duration = duration;
    t->nheld++;
    t->pictures++;
}

static UINT32 h264t_ready( const struct h264t_transform *t )
{
    if (t->draining) return t->nheld;
    return t->nheld > t->depth ? t->nheld - t->depth : 0;
}

/***********************************************************************
 *           create / destroy / types
 */
static void h264t_fill_output_format( struct h264t_transform *t, UINT32 w, UINT32 h )
{
    MFVIDEOFORMAT *f = t->out_fmt;

    f->dwSize = sizeof(*f);
    f->videoInfo.dwWidth = h264t_align16( w );
    f->videoInfo.dwHeight = h264t_align16( h );
    memset( &f->videoInfo.MinimumDisplayAperture, 0, sizeof(f->videoInfo.MinimumDisplayAperture) );
    memset( &f->videoInfo.GeometricAperture, 0, sizeof(f->videoInfo.GeometricAperture) );
    if (f->videoInfo.dwWidth != w || f->videoInfo.dwHeight != h)
    {
        f->videoInfo.MinimumDisplayAperture.Area.cx = w;
        f->videoInfo.MinimumDisplayAperture.Area.cy = h;
        f->videoInfo.GeometricAperture = f->videoInfo.MinimumDisplayAperture;
    }
    if (!f->videoInfo.PixelAspectRatio.Numerator || !f->videoInfo.PixelAspectRatio.Denominator)
    {
        f->videoInfo.PixelAspectRatio.Numerator = 1;
        f->videoInfo.PixelAspectRatio.Denominator = 1;
    }
    f->videoInfo.InterlaceMode = MFVideoInterlace_Progressive;
    f->videoInfo.VideoFlags = 0;
}

static NTSTATUS h264t_create( struct wg_transform_create_params *params )
{
    const MFVIDEOFORMAT *in = h264t_video_format( &params->input_type );
    const MFVIDEOFORMAT *out = h264t_video_format( &params->output_type );
    struct h264t_transform *t;
    enum h264t_out kind;

    params->transform = 0;
    if (!in || (!IsEqualGUID( &in->guidFormat, &h264t_sub_H264 ) && !IsEqualGUID( &in->guidFormat, &h264t_sub_H264_ES )))
        return STATUS_NOT_SUPPORTED;
    if (!h264t_enabled())
    {
        H264T_LOG( "H.264 transform refused: MADEIRA_WG_H264=0\n" );
        return STATUS_NOT_SUPPORTED;
    }
    if (!out || !(kind = h264t_out_kind( &out->guidFormat )))
    {
        H264T_LOG( "H.264 transform refused: output %s is not NV12/I420/IYUV/YV12\n",
                   out ? "subtype" : "type" );
        return STATUS_NOT_SUPPORTED;
    }
    if (!(t = calloc( 1, sizeof(*t) ))) return STATUS_NO_MEMORY;
    t->magic = H264T_MAGIC;
    pthread_mutex_init( &t->lock, NULL );
#ifdef __APPLE__
    t->be = h264t_backend_override ? h264t_backend_override : &mav_apple_video_backend;
#else
    t->be = h264t_backend_override;
#endif
    t->out_kind = kind;
    t->out_fmt_size = sizeof(MFVIDEOFORMAT);
    if (!(t->out_fmt = calloc( 1, t->out_fmt_size ))) { free( t ); return STATUS_NO_MEMORY; }
    memcpy( t->out_fmt, out, sizeof(MFVIDEOFORMAT) );
    if (!t->out_fmt->videoInfo.FramesPerSecond.Numerator)
        t->out_fmt->videoInfo.FramesPerSecond = in->videoInfo.FramesPerSecond;
    t->cfg_w = out->videoInfo.dwWidth ? out->videoInfo.dwWidth : in->videoInfo.dwWidth;
    t->cfg_h = out->videoInfo.dwHeight ? out->videoInfo.dwHeight : in->videoInfo.dwHeight;
    h264t_fill_output_format( t, t->cfg_w, t->cfg_h );
    t->out_fmt->guidFormat = out->guidFormat;
    t->out_fmt->surfaceInfo.Format = out->guidFormat.Data1;
    if (in->videoInfo.FramesPerSecond.Numerator && in->videoInfo.FramesPerSecond.Denominator)
        t->frame_dur = (INT64)10000000 * in->videoInfo.FramesPerSecond.Denominator / in->videoInfo.FramesPerSecond.Numerator;
    else
        t->frame_dur = 333667;
    t->depth = 4;
    params->transform = (wg_transform_t)(UINT_PTR)t;
    H264T_LOG( "created: %ux%u, output %s, %u/%u fps, decoder %s (transform %p)\n",
               t->cfg_w, t->cfg_h, kind == H264T_OUT_NV12 ? "NV12" : kind == H264T_OUT_I420 ? "I420" : "YV12",
               (UINT)in->videoInfo.FramesPerSecond.Numerator, (UINT)in->videoInfo.FramesPerSecond.Denominator,
               t->be ? t->be->name : "(none)", t );
    return STATUS_SUCCESS;
}

static NTSTATUS h264t_destroy( wg_transform_t handle )
{
    struct h264t_transform *t = h264t_get( handle );
    UINT32 i;

    if (!t) return STATUS_INVALID_HANDLE;
    H264T_LOG( "destroyed after %u pushes, %u pictures, %u outputs, %u decode errors (transform %p)\n",
               t->pushes, t->pictures, t->outputs, t->decode_errors, t );
    h264t_close_decoder( t );
    free( t->sps );
    for (i = 0; i < t->npps; i++) free( t->pps[i] );
    free( t->out_fmt );
    free( t->pack );
    t->magic = 0;
    pthread_mutex_destroy( &t->lock );
    free( t );
    return STATUS_SUCCESS;
}

static NTSTATUS h264t_get_output_type( wg_transform_t handle, struct wg_media_type *type )
{
    struct h264t_transform *t = h264t_get( handle );

    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    type->major = h264t_MFMediaType_Video;
    if (!type->u.format || type->format_size < t->out_fmt_size)
    {
        type->format_size = t->out_fmt_size;
        pthread_mutex_unlock( &t->lock );
        return STATUS_BUFFER_TOO_SMALL;
    }
    memcpy( type->u.format, t->out_fmt, t->out_fmt_size );
    type->format_size = t->out_fmt_size;
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

static NTSTATUS h264t_set_output_type( wg_transform_t handle, const struct wg_media_type *type )
{
    struct h264t_transform *t = h264t_get( handle );
    const MFVIDEOFORMAT *out = h264t_video_format( type );
    enum h264t_out kind;

    if (!t) return STATUS_INVALID_HANDLE;
    if (!out || !(kind = h264t_out_kind( &out->guidFormat ))) return STATUS_NOT_SUPPORTED;
    pthread_mutex_lock( &t->lock );
    t->out_kind = kind;
    t->out_fmt->guidFormat = out->guidFormat;
    t->out_fmt->surfaceInfo.Format = out->guidFormat.Data1;
    if (out->videoInfo.dwWidth && out->videoInfo.dwHeight)
    {
        t->cfg_w = out->videoInfo.dwWidth;
        t->cfg_h = out->videoInfo.dwHeight;
    }
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

/***********************************************************************
 *           push / read
 */
static NTSTATUS h264t_push_data( wg_transform_t handle, struct wg_sample *sample, HRESULT *result )
{
    struct h264t_transform *t = h264t_get( handle );
    const BYTE *data = (const BYTE *)(UINT_PTR)sample->data;
    const BYTE *nal[H264T_MAX_NALS];
    UINT32 len[H264T_MAX_NALS], n, i, total = 0, pos = 0;
    BOOL key = FALSE;
    struct h264t_emit_ctx ctx;
    INT64 pts, duration;
    int rc;

    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    t->pushes++;
    t->draining = FALSE;   /* new input after a drain: back to normal holding */
    n = h264t_split( data, sample->size, nal, len, H264T_MAX_NALS );

    for (i = 0; i < n; i++)
    {
        UINT32 type = nal[i][0] & 0x1f;
        if (type == 7) { if (h264t_set_bytes( &t->sps, &t->sps_len, nal[i], len[i] )) t->params_dirty = TRUE; }
        else if (type == 8) h264t_note_pps( t, nal[i], len[i] );
        else if (type == 9 || type == 12) continue;
        else
        {
            if (type == 5) key = TRUE;
            total += 4 + len[i];
        }
    }
    if ((t->params_dirty || !t->dec) && t->sps && t->npps)
    {
        h264t_open_decoder( t );
        if (t->dec && !key) H264T_LOG( "decoder reopened without a key picture in the same sample\n" );
    }

    *result = S_OK;
    if (!total || !t->dec)
    {
        if (total && !t->dec && t->pushes <= 4)
            H264T_LOG( "no decoder yet (SPS %s, %u PPS): access unit of %u bytes dropped\n",
                       t->sps ? "seen" : "missing", t->npps, sample->size );
        pthread_mutex_unlock( &t->lock );
        return STATUS_SUCCESS;
    }
    if (total > t->pack_cap)
    {
        BYTE *p = realloc( t->pack, total );
        if (!p) { pthread_mutex_unlock( &t->lock ); return STATUS_NO_MEMORY; }
        t->pack = p; t->pack_cap = total;
    }
    for (i = 0; i < n; i++)
    {
        UINT32 type = nal[i][0] & 0x1f;
        if (type == 7 || type == 8 || type == 9 || type == 12) continue;
        t->pack[pos] = (BYTE)(len[i] >> 24); t->pack[pos + 1] = (BYTE)(len[i] >> 16);
        t->pack[pos + 2] = (BYTE)(len[i] >> 8); t->pack[pos + 3] = (BYTE)len[i];
        memcpy( t->pack + pos + 4, nal[i], len[i] );
        pos += 4 + len[i];
    }

    if (sample->flags & WG_SAMPLE_FLAG_HAS_PTS) pts = sample->pts;
    else pts = t->next_pts;
    duration = (sample->flags & WG_SAMPLE_FLAG_HAS_DURATION) ? (INT64)sample->duration : t->frame_dur;
    t->next_pts = pts + duration;

    ctx.t = t;
    rc = t->be->decode( t->dec, t->pack, pos, pts, duration, key, h264t_emit, &ctx );
    if (rc < 0 && t->decode_errors++ < 8)
        H264T_LOG( "decode error %d on a %u-byte access unit (key %d)\n", rc, pos, key );
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

static void h264t_copy_plane( BYTE *dst, UINT32 dst_stride, const BYTE *src, UINT32 src_stride,
                              UINT32 width, UINT32 rows )
{
    UINT32 r;
    for (r = 0; r < rows; r++) memcpy( dst + (size_t)r * dst_stride, src + (size_t)r * src_stride, width );
}

static NTSTATUS h264t_read_data( wg_transform_t handle, struct wg_sample *sample, HRESULT *result )
{
    struct h264t_transform *t = h264t_get( handle );
    BYTE *dst = (BYTE *)(UINT_PTR)sample->data;
    struct mav_vplanes pl;
    struct h264t_frame f;
    UINT32 w, h, aw, ah, stride, needed, cw, ch, r, c;

    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    if (!h264t_ready( t ))
    {
        if (t->draining && !t->nheld) t->draining = FALSE;
        sample->size = 0;
        *result = MF_E_TRANSFORM_NEED_MORE_INPUT;
        pthread_mutex_unlock( &t->lock );
        return STATUS_SUCCESS;
    }
    f = t->held[0];
    if (t->be->map( f.pic, &pl ) < 0)
    {
        /* An unreadable picture: drop it rather than stall the stream. */
        t->be->release( f.pic );
        memmove( t->held, t->held + 1, (t->nheld - 1) * sizeof(t->held[0]) );
        t->nheld--;
        sample->size = 0;
        *result = MF_E_TRANSFORM_NEED_MORE_INPUT;
        pthread_mutex_unlock( &t->lock );
        return STATUS_SUCCESS;
    }
    w = pl.width; h = pl.height;
    aw = h264t_align16( w ); ah = h264t_align16( h );

    /* Like Windows' decoder, frames go out 16-aligned (1920x1088 for 1080p)
     * with the real size as the display aperture.  A caller whose type still
     * says 1920x1080 has buffers sized for that, so it must hear about the
     * aligned size before the first frame. */
    if (w != t->pic_w || h != t->pic_h || aw != t->cfg_w || ah != t->cfg_h)
    {
        BOOL differs = (aw != t->cfg_w || ah != t->cfg_h);
        t->pic_w = w; t->pic_h = h;
        h264t_fill_output_format( t, w, h );
        if (differs && !t->change_pending)
        {
            t->change_pending = TRUE;
            t->be->unmap( f.pic );
            H264T_LOG( "stream change: pictures are %ux%u (output type was %ux%u)\n", w, h, t->cfg_w, t->cfg_h );
            t->cfg_w = aw; t->cfg_h = ah;
            sample->size = 0;
            *result = MF_E_TRANSFORM_STREAM_CHANGE;
            pthread_mutex_unlock( &t->lock );
            return STATUS_SUCCESS;
        }
    }
    t->change_pending = FALSE;

    stride = sample->stride ? sample->stride : aw;
    if (stride < w) stride = aw;
    needed = stride * ah * 3 / 2;
    if (sample->max_size < needed)
    {
        t->be->unmap( f.pic );
        H264T_LOG( "output sample too small: %u bytes for %ux%u at stride %u (%u needed)\n",
                   sample->max_size, w, h, stride, needed );
        sample->size = 0;
        pthread_mutex_unlock( &t->lock );
        return STATUS_BUFFER_TOO_SMALL;
    }

    cw = (w + 1) / 2; ch = (h + 1) / 2;
    h264t_copy_plane( dst, stride, pl.y, pl.y_stride, w, h );
    if (t->out_kind == H264T_OUT_NV12)
        h264t_copy_plane( dst + (size_t)stride * ah, stride, pl.uv, pl.uv_stride, cw * 2, ch );
    else
    {
        UINT32 cstride = stride / 2;
        BYTE *u = dst + (size_t)stride * ah, *v = u + (size_t)cstride * (ah / 2);
        if (t->out_kind == H264T_OUT_YV12) { BYTE *tmp = u; u = v; v = tmp; }
        for (r = 0; r < ch; r++)
        {
            const BYTE *s = pl.uv + (size_t)r * pl.uv_stride;
            BYTE *du = u + (size_t)r * cstride, *dv = v + (size_t)r * cstride;
            for (c = 0; c < cw; c++) { du[c] = s[2 * c]; dv[c] = s[2 * c + 1]; }
        }
    }
    t->be->unmap( f.pic );
    t->be->release( f.pic );
    memmove( t->held, t->held + 1, (t->nheld - 1) * sizeof(t->held[0]) );
    t->nheld--;
    t->outputs++;

    sample->size = needed;
    sample->flags = (sample->flags & WG_SAMPLE_FLAG_PRESERVE_TIMESTAMPS) | WG_SAMPLE_FLAG_SYNC_POINT;
    if (f.pts != INT64_MIN) { sample->pts = f.pts; sample->flags |= WG_SAMPLE_FLAG_HAS_PTS; }
    if (f.duration != INT64_MIN && f.duration > 0) { sample->duration = f.duration; sample->flags |= WG_SAMPLE_FLAG_HAS_DURATION; }
    if (t->outputs == 1)
        H264T_LOG( "first picture out: %ux%u, stride %u, %u bytes, pts %lld\n", w, h, stride, needed, (long long)f.pts );
    *result = S_OK;
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

static NTSTATUS h264t_get_status( wg_transform_t handle, UINT32 *accepts_input )
{
    struct h264t_transform *t = h264t_get( handle );
    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    *accepts_input = !h264t_ready( t ) && t->nheld < H264T_MAX_HELD - 1;
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

static NTSTATUS h264t_drain( wg_transform_t handle )
{
    struct h264t_transform *t = h264t_get( handle );
    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    t->draining = TRUE;
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

static NTSTATUS h264t_flush( wg_transform_t handle )
{
    struct h264t_transform *t = h264t_get( handle );
    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    h264t_release_held( t );
    if (t->dec && t->be->flush) t->be->flush( t->dec );
    t->draining = FALSE;
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}
