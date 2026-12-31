#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include "dekophony/object_audio.h"
#include "dekophony/status.h"

namespace dekophony::ac4 {
enum class Model { Analytic, Packed, Published };
enum class Bandwidth { Full, Objects, Extended };
struct Options {
    int target_level = 0;
    Model model = Model::Analytic;
    Bandwidth bandwidth = Bandwidth::Full;
    bool apply_aspx = true;
    bool preflatten = false;
    bool adaptive = true;
    bool inclusive_ramps = true;
    bool skip_first_frame = false;
    bool retain_signal_delay = false;
};
struct DecodeRequest {
    std::string path;  // UTF-8 elementary stream or MP4
    Options options;
    uint64_t frame_limit = 0;
};
struct Statistics {
    uint64_t coded_frames = 0, samples = 0, updates = 0;
    uint32_t object_count = 0, substreams = 0, frame_length = 0, signal_delay_samples = 0;
    uint32_t trimmed_samples = 0;
    int dialnorm_bits = -1;
    int64_t metadata_origin = 0;
    bool lfe = false;
};
enum class IndexState { Idle, Building, Cancelling, Cancelled, Complete, Failed };
struct IndexProgress {
    IndexState state = IndexState::Idle;
    uint64_t indexed_packets = 0;
    uint64_t total_packets = 0;  // Zero until known. Polling never scans the file.
    uint64_t indexed_samples = 0;  // Covered prefix of the edited 48 kHz presentation.
    dekophony_error error = DEKOPHONY_OK;
};
class Decoder {
public:
    Decoder();
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;
    Status open(const DecodeRequest& request);
    // File packets including pre-roll, capped by frame_limit. The first query
    // scans sync headers for raw input. Zero means unknown (e.g. packet mode).
    uint64_t packet_count() const;
    // Presentation length at 48 kHz after MP4 edits and frame_limit. Zero if unknown.
    uint64_t sample_count() const;
    // Optional file-only worker. These three calls may overlap playback
    // and seek. Serialize open, close and destruction with all API calls.
    Status start_background_index();
    void cancel_background_index();  // Non-blocking. Published entries survive.
    IndexProgress index_progress() const;
    // Seek on the edited file timeline. The next read starts at local PTS
    // zero. Seeking to sample_count() selects EOF. Returning true from
    // cancelled aborts the seek without changing playback.
    Status seek(uint64_t sample, const std::function<bool()>& cancelled = {});
    Status read(audio::ObjectAudioFrame& frame, bool& eof);
    // A packet is one raw_ac4_frame, without the sync header or CRC.
    Status open_stream(const Options& options = {});
    Status push_packet(std::span<const uint8_t> payload);
    bool ready() const;
    Status pull(audio::ObjectAudioFrame& frame);
    Status finish();
    // Exact in-memory snapshots include pending output. Valid only on the
    // same open decoder. In packet mode resume feeding at stats().coded_frames.
    struct Checkpoint;
    using CheckpointPtr = std::shared_ptr<const Checkpoint>;
    Status checkpoint(CheckpointPtr& out) const;
    Status restore(const CheckpointPtr& point);
    Statistics stats() const;
    void close();

private:
    struct State;
    std::unique_ptr<State> state_;
};
}  // namespace dekophony::ac4
