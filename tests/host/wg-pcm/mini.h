/* Just enough Wine/MF types for the PCM wg_transform host harness. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <libswresample/swresample.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
#include <libavutil/common.h>
typedef uint8_t BYTE; typedef uint16_t WORD; typedef int16_t SHORT; typedef uint32_t DWORD, UINT32, UINT; typedef int32_t LONG, BOOL, INT32; typedef int16_t INT16;
typedef int64_t INT64; typedef uint64_t UINT64; typedef uintptr_t UINT_PTR; typedef int32_t HRESULT; typedef uint32_t NTSTATUS;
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
#define STATUS_INTERNAL_ERROR 0xC00000E5
#define MF_E_TRANSFORM_NEED_MORE_INPUT ((HRESULT)0xC00D6D72)
#define MF_E_NOTACCEPTING ((HRESULT)0xC00D36B5)
#define WAVE_FORMAT_PCM 1
#define WAVE_FORMAT_IEEE_FLOAT 3
#define WAVE_FORMAT_EXTENSIBLE 0xFFFE
#pragma pack(push, 1)
typedef struct { WORD wFormatTag, nChannels; DWORD nSamplesPerSec, nAvgBytesPerSec; WORD nBlockAlign, wBitsPerSample, cbSize; } WAVEFORMATEX;
typedef struct { WAVEFORMATEX Format; union { WORD wValidBitsPerSample; WORD wSamplesPerBlock; WORD wReserved; } Samples; DWORD dwChannelMask; GUID SubFormat; } WAVEFORMATEXTENSIBLE;
#pragma pack(pop)
struct wg_media_type { GUID major; UINT32 format_size; union { void *format; WAVEFORMATEX *audio; } u; };
typedef UINT64 wg_transform_t;
enum { WG_SAMPLE_FLAG_INCOMPLETE = 1, WG_SAMPLE_FLAG_HAS_PTS = 2, WG_SAMPLE_FLAG_HAS_DURATION = 4, WG_SAMPLE_FLAG_SYNC_POINT = 8, WG_SAMPLE_FLAG_PRESERVE_TIMESTAMPS = 0x20 };
struct wg_sample { INT64 pts; UINT64 duration; LONG refcount; UINT32 flags, max_size, size, stride; UINT64 data; };
struct wg_transform_create_params { wg_transform_t transform; struct wg_media_type input_type, output_type; };
