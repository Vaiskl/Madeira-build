/* Just enough Wine/MF types for the H.264 wg_transform host harness. */
#include <stdint.h>
typedef uint8_t BYTE; typedef uint16_t WORD; typedef int16_t SHORT; typedef uint32_t DWORD, UINT32, UINT; typedef int32_t LONG, BOOL;
typedef int64_t INT64, LONGLONG; typedef uint64_t UINT64; typedef uintptr_t UINT_PTR; typedef int32_t HRESULT; typedef uint32_t NTSTATUS;
#define TRUE 1
#define FALSE 0
typedef struct { DWORD Data1; WORD Data2, Data3; BYTE Data4[8]; } GUID;
static int IsEqualGUID(const GUID *a, const GUID *b) { return !memcmp(a, b, sizeof *a); }
#define S_OK 0
#define E_FAIL ((HRESULT)0x80004005)
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED 0xC00000BB
#define STATUS_INVALID_HANDLE 0xC0000008
#define STATUS_NO_MEMORY 0xC0000017
#define STATUS_BUFFER_TOO_SMALL 0xC0000023
#define HRESULT_FROM_NT(x) ((HRESULT)((x) | 0x10000000))
#define MF_E_TRANSFORM_NEED_MORE_INPUT ((HRESULT)0xC00D6D72)
#define MF_E_TRANSFORM_STREAM_CHANGE ((HRESULT)0xC00D6D61)
typedef struct { DWORD Numerator, Denominator; } MFRatio;
typedef struct { WORD fract; SHORT value; } MFOffset;
typedef struct { LONG cx, cy; } SIZE;
typedef struct { MFOffset OffsetX, OffsetY; SIZE Area; } MFVideoArea;
enum { MFVideoInterlace_Progressive = 2 };
typedef struct { DWORD dwWidth, dwHeight; MFRatio PixelAspectRatio; DWORD SourceChromaSubsampling, InterlaceMode, TransferFunction, ColorPrimaries, TransferMatrix, SourceLighting;
  MFRatio FramesPerSecond; DWORD NominalRange; MFVideoArea GeometricAperture, MinimumDisplayAperture, PanScanAperture; UINT64 VideoFlags; } MFVideoInfo;
typedef struct { LONGLONG AvgBitrate, AvgBitErrorRate; DWORD MaxKeyFrameSpacing; } MFVideoCompressedInfo;
typedef struct { DWORD Format, PaletteEntries; DWORD Palette[1]; } MFVideoSurfaceInfo;
typedef struct { DWORD dwSize; MFVideoInfo videoInfo; GUID guidFormat; MFVideoCompressedInfo compressedInfo; MFVideoSurfaceInfo surfaceInfo; } MFVIDEOFORMAT;
struct wg_media_type { GUID major; UINT32 format_size; union { void *format; MFVIDEOFORMAT *video; } u; };
typedef UINT64 wg_transform_t;
enum { WG_SAMPLE_FLAG_INCOMPLETE = 1, WG_SAMPLE_FLAG_HAS_PTS = 2, WG_SAMPLE_FLAG_HAS_DURATION = 4, WG_SAMPLE_FLAG_SYNC_POINT = 8, WG_SAMPLE_FLAG_PRESERVE_TIMESTAMPS = 0x20 };
struct wg_sample { INT64 pts; UINT64 duration; LONG refcount; UINT32 flags, max_size, size, stride; UINT64 data; };
struct wg_transform_create_params { wg_transform_t transform; struct wg_media_type input_type, output_type; };
