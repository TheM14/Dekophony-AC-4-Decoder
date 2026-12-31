#pragma once

#include "dekophony_object_audio.h"

#if defined(_WIN32)
  #if defined(dekophony_ac4_ajoc_EXPORTS)
    #define DEKOPHONY_AC4_AJOC_API __declspec(dllexport)
  #else
    #define DEKOPHONY_AC4_AJOC_API __declspec(dllimport)
  #endif
#else
  #define DEKOPHONY_AC4_AJOC_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DEKOPHONY_AC4_AJOC_ABI_VERSION 1u

typedef struct dekophony_ac4_decoder dekophony_ac4_decoder;
typedef struct dekophony_ac4_checkpoint dekophony_ac4_checkpoint;
typedef uint32_t (DEKOPHONY_CALL *dekophony_ac4_cancel_fn)(void* user);

typedef enum dekophony_ac4_index_state {
    DEKOPHONY_AC4_INDEX_IDLE = 0,
    DEKOPHONY_AC4_INDEX_BUILDING = 1,
    DEKOPHONY_AC4_INDEX_CANCELLING = 2,
    DEKOPHONY_AC4_INDEX_CANCELLED = 3,
    DEKOPHONY_AC4_INDEX_COMPLETE = 4,
    DEKOPHONY_AC4_INDEX_FAILED = 5
} dekophony_ac4_index_state;

typedef struct dekophony_ac4_index_progress {
    uint32_t state;            /* dekophony_ac4_index_state */
    int32_t error;             /* dekophony_error, set on background failure */
    uint64_t indexed_packets;
    uint64_t total_packets;    /* zero until known */
    uint64_t indexed_samples;  /* 48 kHz presentation samples after edits */
} dekophony_ac4_index_progress;

DEKOPHONY_AC4_AJOC_API uint32_t DEKOPHONY_CALL dekophony_ac4_ajoc_abi_version(void);
DEKOPHONY_AC4_AJOC_API const char* DEKOPHONY_CALL dekophony_ac4_ajoc_last_error(const char** stage);

/* UTF-8 sync stream or MP4. A NULL path selects packet input.
 * target_level is -31..-1 dBFS or 0 to bypass dialnorm. */
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_create(
    const char* path, int32_t target_level, dekophony_ac4_decoder** out);
DEKOPHONY_AC4_AJOC_API void DEKOPHONY_CALL dekophony_ac4_ajoc_destroy(dekophony_ac4_decoder* decoder);

/* File input. On success eof is 1 at end of file, 0 for a borrowed frame.
 * Frames from read and pull remain valid until the next read, pull or destroy. */
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_read(
    dekophony_ac4_decoder* decoder, dekophony_object_frame* frame, uint32_t* eof);

/* File positions are 48 kHz presentation samples after edits. Seeking to
 * the length selects EOF. The next frame starts at local PTS zero.
 * A nonzero result from the optional callback cancels without moving playback. */
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_sample_count(
    const dekophony_ac4_decoder* decoder, uint64_t* samples);
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_seek(
    dekophony_ac4_decoder* decoder, uint64_t sample, dekophony_ac4_cancel_fn cancelled, void* user);

/* Optional file indexing. These calls may overlap read and seek, but not
 * destroy. Cancellation is asynchronous and preserves published entries.
 * Polling never scans the input. A failed worker does not stop playback. */
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_start_background_index(
    dekophony_ac4_decoder* decoder);
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_cancel_background_index(
    dekophony_ac4_decoder* decoder);
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_index_progress(
    const dekophony_ac4_decoder* decoder, dekophony_ac4_index_progress* out);

/* File or packet input. A checkpoint belongs to one decoder and may be
 * restored repeatedly. The caller owns the handle and must destroy it. */
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_checkpoint(
    const dekophony_ac4_decoder* decoder, dekophony_ac4_checkpoint** out);
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_restore(
    dekophony_ac4_decoder* decoder, const dekophony_ac4_checkpoint* point);
DEKOPHONY_AC4_AJOC_API void DEKOPHONY_CALL dekophony_ac4_ajoc_checkpoint_destroy(
    dekophony_ac4_checkpoint* point);

/* Push one raw_ac4_frame without sync header or CRC. Pull while ready after
 * each packet. Call finish once, then drain all remaining frames. */
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_push(
    dekophony_ac4_decoder* decoder, const uint8_t* packet, uint32_t bytes);
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_finish(dekophony_ac4_decoder* decoder);
DEKOPHONY_AC4_AJOC_API uint32_t DEKOPHONY_CALL dekophony_ac4_ajoc_ready(const dekophony_ac4_decoder* decoder);
DEKOPHONY_AC4_AJOC_API int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_pull(
    dekophony_ac4_decoder* decoder, dekophony_object_frame* frame);

#ifdef __cplusplus
} /* extern "C" */
#endif
