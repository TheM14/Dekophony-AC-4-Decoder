# AC-4 A-JOC Decoder

[简体中文](README.md) · [Standalone build](#standalone-build) · [Minimal example](#minimal-example) · [Decoder session](#decoder-session-and-call-order) · [Random access](#random-access-and-checkpoints) · [Background indexing](#background-indexing) · [Object audio frames](#object-audio-frames) · [Shared library](#shared-library-session) · [Mathematical model](docs/ac4-ajoc-decoder-math.en.md) ([中文](docs/ac4-ajoc-decoder-math.md))

[`dekophony::ac4::Decoder`](include/dekophony/ac4_ajoc_decoder.h) reconstructs [object audio frames](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/docs/object-audio.en.md) from 48 kHz AC-4 A-JOC Level 3 and Level 4 streams. It accepts files or consecutive packets and returns planar float32 PCM, spatial OAMD and per-object binaural modes. Processing uses double precision. The defaults keep all 64 subbands, use strict all-pass filters and leave peaks unclipped.

[Core decoding and A-SPX](src/core/) share a bitstream cursor and complex subband history with [A-JOC reconstruction](src/ajoc/). The [pipeline](src/pipeline.cpp) maintains filters and parameter queues for every group in one session. The [output timeline](src/timeline.cpp) combines their objects and scenes.

## Standalone build

Use Git, CMake 3.20+ and a C++20 compiler. Run these commands from the repository root.

```sh
git submodule update --init -- third_party/dekophony
cmake -S module/ac4_ajoc_decoder -B build/module -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/module --config Release --parallel
ctest --test-dir build/module -C Release --output-on-failure
cmake --install build/module --config Release --prefix build/stage-module
```

The module uses Dekophony's file readers, FFT and SIMD kernels. It reuses the host's Dekophony v2.3.0 targets `eac3_decoder` and `rosella_binaural_renderer` when available and builds missing dependencies from the pinned submodule. Reading object frames requires neither a master exporter nor an HRTF file.

When linking the static library, match the MSVC runtime to the [upstream settings](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/cmake/DekophonyNative.cmake). Use `/MT` for Release and `/MTd` for Debug.

```cmake
add_subdirectory(path/to/Dekophony-AC-4-Decoder/module/ac4_ajoc_decoder ac4)
target_link_libraries(my_player PRIVATE ac4_ajoc_decoder)
if(MSVC)
    set_property(TARGET my_player PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
```

## Minimal example

The following function links only to `ac4_ajoc_decoder`. Pass a UTF-8 `path`. The callback can read PCM and scene data or pass `frame.view()` to a synchronous consumer.

```cpp
#include "dekophony/ac4_ajoc_decoder.h"

dekophony::Status decode_file(const std::string& path,
                              void (*consume)(const dekophony::audio::ObjectAudioFrame&)) {
    using namespace dekophony;
    ac4::Decoder decoder;
    ac4::DecodeRequest request;
    request.path = path;
    auto status = decoder.open(request);
    if (!status.ok()) { return status; }

    audio::ObjectAudioFrame frame;
    for (;;) {
        bool eof = false;
        status = decoder.read(frame, eof);
        if (!status.ok() || eof) { return status; }
        consume(frame);
    }
}
```

## Decoder session and call order

- **File input** `open` decodes the first packet to determine the layout. Each successful `read` with `eof == false` yields one frame. Read through `eof` to receive the final samples from delay compensation.
- **Packet input** Call `open_stream`, then pass one `raw_ac4_frame` without the sync header or CRC to each `push_packet`. After every push, call `pull` while `ready()` is true. Call `finish` once and drain the remaining frames. One packet may produce zero, one or several frames. After a decoding error, restore a checkpoint or reopen the session.
- **Progress** `stats().coded_frames` is the packet position from the start of the stream. `stats().samples` and `stats().updates` count samples and scene updates delivered since opening or the last successful seek. For files, `packet_count()` includes pre-roll and respects `frame_limit`. It uses the MP4 sample table or scans and caches the sync header count on the first query for a raw stream. The query preserves the read position. It returns zero in packet mode or when the total is unknown.

### Random access and checkpoints

For files, `sample_count()` returns the length in 48 kHz samples after MP4 edits and `frame_limit`. After `seek(sample)`, the next `read` starts at the requested sample with `pts_samples` reset to zero. Add `sample` to obtain the programme position. Seeking to the length selects EOF. In packet mode the length is zero and the host controls positioning.

- **File seeking** Sequential reads and seeks share a bounded index. The first jump into an unindexed region still parses the intervening packets to recover differential parameters, A-SPX phases and OAMD for each group. The decoder warms the filters before the cut and delivers the active scene and binaural modes at the cut. The first samples may differ slightly from continuous decoding. In `seek(sample, cancelled)`, returning `true` from the callback requests `DEKOPHONY_ERR_CANCELLED`. A cancelled or failed seek preserves the previous read position.
- **Renderer pre-roll** Seek before the target and round the start down to a renderer block boundary. A multiple of 512 samples works for both the current speaker and Rosella backends. After a successful seek, reset the renderer and submit frames from local time zero. Discard pre-roll by counting actual output samples, keeping the remainder of the block that crosses the target.
- **Exact restore** Declare `Decoder::CheckpointPtr point` and call `checkpoint(point)` to save filter state, the timeline and pending frames. Call `restore(point)` repeatedly within the same open session. In packet mode drain pending frames first, then submit the next packet at index `stats().coded_frames`. The caller owns the checkpoint. External renderer state is separate.

### Background indexing

Background indexing is off by default and available only for file input. After delivering the first frame, call `decoder.start_background_index()` once on the playback session. Check the returned status. Playback can continue if startup fails. Keep the same session open for seeks and continue reading while the index builds.

- **Progress** `index_progress()` performs no file I/O. The covered range is `[0, indexed_samples)` in 48 kHz samples after edits. Both `indexed_packets` and `total_packets` count coded packets. For raw streams the total stays zero until a count or the end of the scan. Polling progress requires no call to `sample_count()`. Sequential reads and foreground seeks can advance the index even while the worker is `Idle`.
- **Scrubbing** Call `seek` directly on the decode thread with the renderer pre-roll described above. Covered targets reuse the index immediately and still require filter warm-up. Beyond the covered range, the foreground parses the gap, so an early long jump may still take time. When scrubbing, cancel superseded seeks by request number. Later seeks reuse the entries built so far.
- **Stopping and resuming** `cancel_background_index()` signals the worker asynchronously and preserves published entries. It is independent of the `seek` cancellation callback. Starting while `Cancelling` returns `DEKOPHONY_ERR_STATE`. Start again after the state changes to `Cancelled` to resume. Starting while `Building` or `Complete` succeeds without starting another scan. On `Failed`, inspect the progress field `error`. Playback can continue and the scan can be retried.

Here `first_sample` is the aligned pre-roll position. The player updates the atomic counter `latest` for every new request and queues the corresponding `request_id` with that request. Reset the renderer only after a successful seek.

```cpp
#include <atomic>
#include "dekophony/ac4_ajoc_decoder.h"

dekophony::Status seek_for_playback(dekophony::ac4::Decoder& decoder, uint64_t first_sample,
                                    const std::atomic<uint64_t>& latest, uint64_t request_id) {
    return decoder.seek(first_sample, [&] { return latest.load() != request_id; });
}
```

The three indexing calls may overlap `read` or `seek`. Serialize foreground decoding and seeking. Give open, close and destruction exclusive access to the session. Keep the source file unchanged. Both `close` and destruction stop and join the worker.

The [worker](src/seek_index.cpp) has its own file handle and parser state. It yields to foreground reads and seeks at packet boundaries, paces batches by processing time and bytes read and parses recovery parameters without synthesizing PCM. Both readers share up to 128 entries in memory. The spacing grows for long programmes. Closing the file releases the index.

### Supported input

The [bitstream parser](src/toc.cpp) selects the first presentation of a version 2 bitstream. It supports multiple A-JOC groups and shared OAMD. All groups must carry A-JOC. The output layout and frame rate must remain constant. Channel-based AC-4, IMS, HSF and sample rate multipliers are unsupported.

[File input](src/input.cpp) accepts raw streams starting with `AC40` or `AC41` and verifies the CRC for `AC41`. MP4 requires a single clear `ac-4` track with one sample description, `stsz`, `stsc`, either `stco` or `co64`, and a constant `stts` interval. A single continuous edit at rate 1 is supported. The decoder processes pre-roll before cropping the output. For fragmented MP4, multiple edits or nonzero composition offsets, the host must demux packets and handle presentation timing.

### Decoder options

| `ac4::Options` | Default | Effect |
|---|---|---|
| `target_level` | `0` | Bypasses dialnorm. Values from −31 to −1 set the target in dBFS. Group gain always applies |
| `model`, `bandwidth` | `Analytic`, `Full` | Strict all-pass filters and full bandwidth. Other settings allow comparisons |
| `apply_aspx`, `preflatten` | `true`, `false` | Enables A-SPX. Pre-flattening also requires a signal in the bitstream |
| `adaptive`, `inclusive_ramps` | `true`, `true` | Allows supported core layout changes and advances the matrix before the first slot |
| `skip_first_frame`, `retain_signal_delay` | `false`, `false` | Optionally treat the first packet as silent pre-roll or retain the causal delay in both PCM and metadata |

## Object audio frames

[`audio::ObjectAudioFrame`](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/include/dekophony/object_audio.h) owns its PCM and scene data. The example reuses the same frame on each read. Copy any data that must outlive the callback.

- **Samples** `pts_samples` advances continuously from zero. Each plane contains `frame_samples` samples. The final frame and frames split at multiple scene updates may be shorter. The first frame can span several short packets when an initial headphone mode covers pre-roll. Read the reported `frame_samples`.
- **Objects** `object_count` counts full-band objects only. `plane(0)` contains LFE. Multiple LFE signals are summed after individual gain processing. A missing LFE produces silence. Planes starting at `plane(1)` follow presentation group and declaration order. An LFE bed, when present, is the first scene entry. `audio::object_indices(scene)[j]` gives the scene index of `plane(j + 1)`. A pure bed in standard order retains its BED labels. Mixed or reordered beds use stationary objects to preserve track order. ISF is unsupported.
- **Timing** An empty `metadata` continues the previous scene. Spatial commands take effect at `pts_samples + blocks[0].block_offset_samples + object_delay_samples`. `outer_offset` is always zero. Only the first frame can carry a nonzero `object_delay_samples` when a non-Mid headphone mode covers pre-roll.
- **[Binaural modes](docs/ac4-ajoc-decoder-math.en.md#93-binaural-overrides-and-holds)** A present `ObjectRenderState::binaural_mode` switches at the command sample. An absent value holds the previous mode. When both `pts_samples` and the block offset are zero, the initial mode applies at sample zero without the spatial delay. Position, size and gain follow their own ramps. LFE carries no mode commands.

The shared scene uses the first applicable program trim and stores up to 16 per-object trim bypass flags. AC-4 fields such as screen ratio, depth and distance have only partial or no equivalents in the shared model.

## Shared library session

The standalone install places the matching C headers in `build/stage-module/include/`. The [C API](include/dekophony_ac4_ajoc.h) of `dekophony_ac4_ajoc` uses decoder ABI 1. Pass a file path to `dekophony_ac4_ajoc_create` for `read`, or `NULL` for `push`, `ready`, `pull` and `finish`. Release the session with `destroy`. `dekophony_ac4_ajoc_last_error` reports the error and stage for the current thread.

Use `dekophony_ac4_ajoc_sample_count` and `dekophony_ac4_ajoc_seek` for files. The cancellation callback may be `NULL`. A nonzero return requests cancellation. For either input mode, save state with `dekophony_ac4_ajoc_checkpoint`, restore it with `dekophony_ac4_ajoc_restore` and release the handle with `dekophony_ac4_ajoc_checkpoint_destroy`.

Use `dekophony_ac4_ajoc_start_background_index`, `dekophony_ac4_ajoc_index_progress` and `dekophony_ac4_ajoc_cancel_background_index` for background indexing. After a successful query, inspect `dekophony_ac4_index_progress.state` and read `error` on `DEKOPHONY_AC4_INDEX_FAILED`. These additional ABI 1 symbols require a matching shared library.

The [object frame ABI (Chinese)](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/docs/object-audio-abi.md) is versioned independently. Check `dekophony_object_frame.abi_version` on every frame. Explicit binaural commands require v2. Other frames may use v1. Read `binaural_mode` only on v2 records with `has_binaural_mode` set. Otherwise keep the previous mode. Data borrowed from `read` or `pull` remains valid until the next `read`, `pull` or `destroy`.

## Tests

The [default tests](tests/) use synthetic inputs. Supply the following local assets at CMake configuration time for additional tests. Numerical comparisons use [absolute error](docs/ac4-ajoc-decoder-math.en.md#10-numerical-verification).

| CMake variable | Purpose |
|---|---|
| `AC4_TEST_STREAMS` | Directory of `.ac4` streams for syntax, object PCM and public frame tests |
| `AC4_PCM_REFERENCE` | Matching `.ref` and `.meta` reference files for the stream directory |
| `AC4_BACKEND_INPUT` | Static Mid stream for file ABI tests. The [CLI build](../../README.en.md) also checks progress, master export, speaker and object WAVs |
| `AC4_HEADPHONE_MODEL` | Paired with the previous input to test binaural WAV rendering |

Each `.ref` contains interleaved float64 samples, with an LFE column first only when present. Each space-separated `.meta` row gives the sample index, ramp length in samples, zero-based scene index, LFE flag, linear gain, normalized x, y, z and three size components. Rows at the same sample follow scene declaration order.
