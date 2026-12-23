/* PCM / float audio converter wg_transform on libswresample.   (MADEIRA pcmt)
 *
 * #included by winegstreamer_unixlib_ios.c after the WMA and H.264 transforms;
 * it uses that file's Wine and FFmpeg headers and helpers (audio_format,
 * format_tag, channel_mask, layout_from_mask, madeira_MFMediaType_Audio).
 *
 * WHY: Media Foundation's topology loader puts an audio resampler between a
 * decoder and the audio renderer whenever their formats differ (AAC decodes
 * to float at 48 kHz, the renderer wants the mix format, or the other way
 * round). That resampler is resampledmo.dll's CLSID_CResamplerMediaObject,
 * which winegstreamer implements (resampler.c) on a wg_transform from PCM or
 * float to PCM or float. This port's wg_transform did only WMA and H.264, and
 * resampledmo.dll was not in the farm, so a media session that needed one
 * never started (The Complex: Expedition: wg_parser opened its MP4s, H.264
 * and AAC decoded, and the topology still failed on the audio branch, so the
 * menu video and its UI stayed white).
 *
 * WHAT: input and output each WAVE_FORMAT_PCM (8/16/24/32-bit) or
 * WAVE_FORMAT_IEEE_FLOAT (32/64-bit), plain or WAVE_FORMAT_EXTENSIBLE, any
 * channel count and rate. swr converts sample format, channel layout (from
 * dwChannelMask when it is complete) and rate. 24-bit packed has no swr
 * format, so it is widened to s32 on the way in and narrowed on the way out.
 *
 *   push_data   converts the whole sample into the output buffer (swr keeps
 *               its own filter delay); refuses more input while output waits,
 *               like the WMA transform (get_status accepts_input).
 *   read_data   whole output frames up to the sample's max_size; the pts is
 *               the first input pts plus the output frames already sent.
 *   drain       flushes swr's delay into the output buffer.
 *   flush       drops everything and restarts swr.
 *
 * MADEIRA_WG_PCM=0 restores the refusal (STATUS_NOT_SUPPORTED, as before).
 */

#define PCMT_MAGIC 0x544d4350  /* 'PCMT' */
#define PCMT_LOG_MAX 32

static unsigned int pcmt_log_count;
#define PCMT_LOG( fmt, ... )                                                         \
    do {                                                                             \
        unsigned int _n = __atomic_add_fetch( &pcmt_log_count, 1, __ATOMIC_RELAXED ); \
        if (_n <= PCMT_LOG_MAX)                                                      \
            dprintf( 2, "[pcmt] " fmt, ## __VA_ARGS__ );                             \
    } while (0)

struct pcmt_side
{
    UINT32 rate, channels, bits, block;   /* block = bytes per frame */
    BOOL is_float, packed24;
    enum AVSampleFormat fmt;              /* what swr sees */
    AVChannelLayout layout;
    WAVEFORMATEXTENSIBLE wfx;             /* as the caller gave it (size below) */
    UINT32 wfx_size;
};

struct pcmt_transform
{
    UINT32 magic;
    pthread_mutex_t lock;
    struct pcmt_side in, out;
    SwrContext *swr;

    BYTE *wide; size_t wide_cap;          /* 24-bit input widened to s32 */
    BYTE *conv; size_t conv_cap;          /* swr output (s32 for 24-bit output) */
    BYTE *outbuf; size_t out_cap, out_len, out_pos;   /* bytes in the OUTPUT format */

    BOOL have_pts;
    INT64 base_pts;                       /* pts of the first input after a flush */
    UINT64 frames_out;                    /* output frames sent since base_pts */
    UINT32 pushes, reads, errors;
};

static BOOL pcmt_enabled(void)
{
    const char *e = getenv( "MADEIRA_WG_PCM" );
    return !(e && e[0] == '0');
}

static struct pcmt_transform *pcmt_get( wg_transform_t handle )
{
    struct pcmt_transform *t = (struct pcmt_transform *)(UINT_PTR)handle;
    if (!t || t->magic != PCMT_MAGIC) return NULL;
    return t;
}

/* A PCM or float audio type this transform can take; fills `side`. */
static BOOL pcmt_parse( const struct wg_media_type *type, struct pcmt_side *side )
{
    const WAVEFORMATEX *wfx = audio_format( type );
    UINT tag;

    if (!wfx) return FALSE;
    tag = format_tag( wfx, type->format_size );
    memset( side, 0, sizeof(*side) );
    side->rate = wfx->nSamplesPerSec;
    side->channels = wfx->nChannels;
    side->bits = wfx->wBitsPerSample;
    if (!side->rate || !side->channels || side->channels > 32) return FALSE;
    if (tag == WAVE_FORMAT_IEEE_FLOAT)
    {
        side->is_float = TRUE;
        if (side->bits == 32) side->fmt = AV_SAMPLE_FMT_FLT;
        else if (side->bits == 64) side->fmt = AV_SAMPLE_FMT_DBL;
        else return FALSE;
    }
    else if (tag == WAVE_FORMAT_PCM)
    {
        switch (side->bits)
        {
        case 8:  side->fmt = AV_SAMPLE_FMT_U8; break;
        case 16: side->fmt = AV_SAMPLE_FMT_S16; break;
        case 24: side->fmt = AV_SAMPLE_FMT_S32; side->packed24 = TRUE; break;
        case 32: side->fmt = AV_SAMPLE_FMT_S32; break;
        default: return FALSE;
        }
    }
    else return FALSE;
    side->block = side->channels * side->bits / 8;
    layout_from_mask( &side->layout, channel_mask( wfx, type->format_size ), side->channels );
    side->wfx_size = type->format_size < sizeof(side->wfx) ? type->format_size : sizeof(side->wfx);
    memcpy( &side->wfx, wfx, side->wfx_size );
    return TRUE;
}

static BOOL pcmt_reserve( BYTE **buf, size_t *cap, size_t need )
{
    BYTE *p;
    size_t n;
    if (need <= *cap) return TRUE;
    n = *cap ? *cap : 4096;
    while (n < need) n *= 2;
    if (!(p = realloc( *buf, n ))) return FALSE;
    *buf = p; *cap = n;
    return TRUE;
}

static BOOL pcmt_open_swr( struct pcmt_transform *t )
{
    int err;
    swr_free( &t->swr );
    err = swr_alloc_set_opts2( &t->swr, &t->out.layout, t->out.fmt, t->out.rate,
                               &t->in.layout, t->in.fmt, t->in.rate, 0, NULL );
    if (err < 0 || (err = swr_init( t->swr )) < 0)
    {
        PCMT_LOG( "swr setup failed (%d) for %uHz %uch -> %uHz %uch\n", err,
                  t->in.rate, t->in.channels, t->out.rate, t->out.channels );
        swr_free( &t->swr );
        return FALSE;
    }
    return TRUE;
}

static const char *pcmt_desc( const struct pcmt_side *s )
{
    return s->is_float ? (s->bits == 64 ? "f64" : "f32") : s->bits == 8 ? "u8" : s->bits == 16 ? "s16" : s->bits == 24 ? "s24" : "s32";
}

static NTSTATUS pcmt_create( struct wg_transform_create_params *params )
{
    struct pcmt_transform *t;
    struct pcmt_side in, out;

    params->transform = 0;
    if (!pcmt_parse( &params->input_type, &in )) return STATUS_NOT_SUPPORTED;
    if (!pcmt_enabled())
    {
        PCMT_LOG( "PCM converter refused: MADEIRA_WG_PCM=0\n" );
        return STATUS_NOT_SUPPORTED;
    }
    if (!pcmt_parse( &params->output_type, &out ))
    {
        PCMT_LOG( "PCM converter refused: the output type is not PCM or float\n" );
        av_channel_layout_uninit( &in.layout );
        return STATUS_NOT_SUPPORTED;
    }
    if (!(t = calloc( 1, sizeof(*t) )))
    {
        av_channel_layout_uninit( &in.layout );
        av_channel_layout_uninit( &out.layout );
        return STATUS_NO_MEMORY;
    }
    t->magic = PCMT_MAGIC;
    pthread_mutex_init( &t->lock, NULL );
    t->in = in; t->out = out;
    if (!pcmt_open_swr( t ))
    {
        av_channel_layout_uninit( &t->in.layout );
        av_channel_layout_uninit( &t->out.layout );
        pthread_mutex_destroy( &t->lock );
        free( t );
        return STATUS_NOT_SUPPORTED;
    }
    params->transform = (wg_transform_t)(UINT_PTR)t;
    PCMT_LOG( "created: %s %uHz %uch -> %s %uHz %uch (transform %p)\n",
              pcmt_desc( &in ), in.rate, in.channels, pcmt_desc( &out ), out.rate, out.channels, t );
    return STATUS_SUCCESS;
}

static NTSTATUS pcmt_destroy( wg_transform_t handle )
{
    struct pcmt_transform *t = pcmt_get( handle );
    if (!t) return STATUS_INVALID_HANDLE;
    PCMT_LOG( "destroyed after %u pushes, %u reads, %u errors (transform %p)\n", t->pushes, t->reads, t->errors, t );
    swr_free( &t->swr );
    av_channel_layout_uninit( &t->in.layout );
    av_channel_layout_uninit( &t->out.layout );
    free( t->wide ); free( t->conv ); free( t->outbuf );
    t->magic = 0;
    pthread_mutex_destroy( &t->lock );
    free( t );
    return STATUS_SUCCESS;
}

static NTSTATUS pcmt_get_output_type( wg_transform_t handle, struct wg_media_type *type )
{
    struct pcmt_transform *t = pcmt_get( handle );
    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    type->major = madeira_MFMediaType_Audio;
    if (!type->u.format || type->format_size < t->out.wfx_size)
    {
        type->format_size = t->out.wfx_size;
        pthread_mutex_unlock( &t->lock );
        return STATUS_BUFFER_TOO_SMALL;
    }
    memcpy( type->u.format, &t->out.wfx, t->out.wfx_size );
    type->format_size = t->out.wfx_size;
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

static NTSTATUS pcmt_set_output_type( wg_transform_t handle, const struct wg_media_type *type )
{
    struct pcmt_transform *t = pcmt_get( handle );
    struct pcmt_side out, old;
    if (!t) return STATUS_INVALID_HANDLE;
    if (!pcmt_parse( type, &out )) return STATUS_NOT_SUPPORTED;
    pthread_mutex_lock( &t->lock );
    old = t->out;
    t->out = out;
    if (!pcmt_open_swr( t ))
    {
        t->out = old;
        av_channel_layout_uninit( &out.layout );
        pcmt_open_swr( t );
        pthread_mutex_unlock( &t->lock );
        return STATUS_NOT_SUPPORTED;
    }
    av_channel_layout_uninit( &old.layout );
    t->out_len = t->out_pos = 0;
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

/* Compact the output buffer: drop what read_data already took. */
static void pcmt_compact( struct pcmt_transform *t )
{
    if (!t->out_pos) return;
    memmove( t->outbuf, t->outbuf + t->out_pos, t->out_len - t->out_pos );
    t->out_len -= t->out_pos;
    t->out_pos = 0;
}

/* Run `frames` input frames (NULL: flush swr's delay) and append the output. */
static NTSTATUS pcmt_convert( struct pcmt_transform *t, const BYTE *src, UINT32 frames )
{
    const uint8_t *in_planes[1];
    uint8_t *out_planes[1];
    int room, got;
    size_t conv_block = (size_t)t->out.channels * av_get_bytes_per_sample( t->out.fmt );
    UINT32 i, n;

    if (src && t->in.packed24)
    {
        n = frames * t->in.channels;
        if (!pcmt_reserve( &t->wide, &t->wide_cap, (size_t)n * 4 )) return STATUS_NO_MEMORY;
        for (i = 0; i < n; i++)
        {
            const BYTE *s = src + (size_t)i * 3;
            INT32 v = (INT32)((UINT32)s[0] << 8 | (UINT32)s[1] << 16 | (UINT32)s[2] << 24);
            memcpy( t->wide + (size_t)i * 4, &v, 4 );
        }
        src = t->wide;
    }
    room = swr_get_out_samples( t->swr, src ? (int)frames : 0 );
    if (room < 0) return STATUS_INTERNAL_ERROR;
    if (!room) return STATUS_SUCCESS;
    if (!pcmt_reserve( &t->conv, &t->conv_cap, (size_t)room * conv_block )) return STATUS_NO_MEMORY;
    in_planes[0] = src;
    out_planes[0] = t->conv;
    got = swr_convert( t->swr, out_planes, room, src ? in_planes : NULL, src ? (int)frames : 0 );
    if (got < 0)
    {
        t->errors++;
        PCMT_LOG( "swr_convert failed (%d)\n", got );
        return STATUS_INTERNAL_ERROR;
    }
    if (!got) return STATUS_SUCCESS;
    pcmt_compact( t );
    if (!pcmt_reserve( &t->outbuf, &t->out_cap, t->out_len + (size_t)got * t->out.block )) return STATUS_NO_MEMORY;
    if (t->out.packed24)
    {
        BYTE *d = t->outbuf + t->out_len;
        n = (UINT32)got * t->out.channels;
        for (i = 0; i < n; i++)
        {
            INT32 v;
            memcpy( &v, t->conv + (size_t)i * 4, 4 );
            d[i * 3] = (BYTE)((UINT32)v >> 8); d[i * 3 + 1] = (BYTE)((UINT32)v >> 16); d[i * 3 + 2] = (BYTE)((UINT32)v >> 24);
        }
    }
    else memcpy( t->outbuf + t->out_len, t->conv, (size_t)got * t->out.block );
    t->out_len += (size_t)got * t->out.block;
    return STATUS_SUCCESS;
}

static NTSTATUS pcmt_push_data( wg_transform_t handle, struct wg_sample *sample, HRESULT *result )
{
    struct pcmt_transform *t = pcmt_get( handle );
    const BYTE *data = (const BYTE *)(UINT_PTR)sample->data;
    NTSTATUS status;
    UINT32 frames;

    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    if (t->out_pos < t->out_len)
    {
        *result = MF_E_NOTACCEPTING;
        pthread_mutex_unlock( &t->lock );
        return STATUS_SUCCESS;
    }
    if (!t->have_pts && (sample->flags & WG_SAMPLE_FLAG_HAS_PTS))
    {
        t->have_pts = TRUE;
        t->base_pts = sample->pts;
        t->frames_out = 0;
    }
    frames = t->in.block ? sample->size / t->in.block : 0;
    status = frames ? pcmt_convert( t, data, frames ) : STATUS_SUCCESS;
    t->pushes++;
    *result = status ? E_FAIL : S_OK;
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

static NTSTATUS pcmt_read_data( wg_transform_t handle, struct wg_sample *sample, HRESULT *result )
{
    struct pcmt_transform *t = pcmt_get( handle );
    BYTE *dst = (BYTE *)(UINT_PTR)sample->data;
    size_t avail, take;

    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    avail = t->out_len - t->out_pos;
    if (!avail)
    {
        sample->size = 0;
        *result = MF_E_TRANSFORM_NEED_MORE_INPUT;
        pthread_mutex_unlock( &t->lock );
        return STATUS_SUCCESS;
    }
    take = avail < sample->max_size ? avail : sample->max_size;
    take -= take % t->out.block;
    if (!take)
    {
        sample->size = 0;
        pthread_mutex_unlock( &t->lock );
        return STATUS_BUFFER_TOO_SMALL;
    }
    memcpy( dst, t->outbuf + t->out_pos, take );
    t->out_pos += take;
    if (t->out_pos == t->out_len) t->out_pos = t->out_len = 0;
    sample->size = (UINT32)take;
    sample->flags = (sample->flags & WG_SAMPLE_FLAG_PRESERVE_TIMESTAMPS) | WG_SAMPLE_FLAG_SYNC_POINT;
    if (t->have_pts)
    {
        UINT64 frames = take / t->out.block;
        sample->pts = t->base_pts + (INT64)(t->frames_out * 10000000ull / t->out.rate);
        sample->duration = frames * 10000000ull / t->out.rate;
        sample->flags |= WG_SAMPLE_FLAG_HAS_PTS | WG_SAMPLE_FLAG_HAS_DURATION;
        t->frames_out += frames;
    }
    if (!t->reads++)
        PCMT_LOG( "first output: %u bytes (transform %p)\n", (UINT)take, t );
    *result = S_OK;
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

static NTSTATUS pcmt_get_status( wg_transform_t handle, UINT32 *accepts_input )
{
    struct pcmt_transform *t = pcmt_get( handle );
    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    *accepts_input = (t->out_pos == t->out_len);
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}

static NTSTATUS pcmt_drain( wg_transform_t handle )
{
    struct pcmt_transform *t = pcmt_get( handle );
    NTSTATUS status;
    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    status = pcmt_convert( t, NULL, 0 );
    pthread_mutex_unlock( &t->lock );
    return status;
}

static NTSTATUS pcmt_flush( wg_transform_t handle )
{
    struct pcmt_transform *t = pcmt_get( handle );
    if (!t) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &t->lock );
    t->out_len = t->out_pos = 0;
    t->have_pts = FALSE;
    t->frames_out = 0;
    pcmt_open_swr( t );
    pthread_mutex_unlock( &t->lock );
    return STATUS_SUCCESS;
}
