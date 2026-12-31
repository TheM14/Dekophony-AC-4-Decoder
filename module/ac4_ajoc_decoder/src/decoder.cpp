#include "dekophony/ac4_ajoc_decoder.h"
#include "input.h"
#include "timeline.h"

namespace dekophony::ac4 {
using detail::require;
namespace {
struct Session {};
struct Playback {
    detail::Pipeline pipeline;
    detail::Timeline timeline;
    bool finished = false, failed = false;
    Statistics statistics;

    void packet(detail::Bytes payload, int64_t step = 0) {
        require(!finished && !failed, "AC-4 decoder is closed", DEKOPHONY_ERR_STATE);
        auto data = pipeline.decode(payload);
        auto clock = pipeline.clock;
        if (step)
            require(step == clock.sample(clock.length), "AC-4 and MP4 clocks disagree");
        statistics.coded_frames = pipeline.frames;
        statistics.object_count = pipeline.objects;
        statistics.lfe = pipeline.lfe;
        statistics.substreams = uint32_t(pipeline.paths.size());
        statistics.dialnorm_bits = pipeline.dialnorm;
        statistics.frame_length = clock.length;
        statistics.signal_delay_samples = clock.delay();
        statistics.trimmed_samples = pipeline.trim();
        statistics.metadata_origin = clock.sample(pipeline.origin()) - timeline.start;
        timeline.accept(pipeline, std::move(data));
    }
    void finish() {
        require(!finished && !failed && pipeline.frames, "no open AC-4 programme", DEKOPHONY_ERR_STATE);
        timeline.finish(pipeline, pipeline.drain());
        finished = true;
    }
    void pop(audio::ObjectAudioFrame& frame) {
        require(!timeline.output.empty(), "no object frame ready", DEKOPHONY_ERR_STATE);
        frame = std::move(timeline.output.front());
        timeline.output.pop_front();
        statistics.samples += frame.frame_samples;
        if (frame.metadata) statistics.updates += frame.metadata->block_count;
    }
    template <class F>
    Status call(F f, bool fatal = true) {
        try {
            f();
            return Status::success();
        } catch (const Status& s) {
            if (fatal) failed = true;
            return Status::fail(s.code(), s.stage(),
                                "packet " + std::to_string(pipeline.frames) + ": " + s.message());
        } catch (const std::bad_alloc&) {
            if (fatal) failed = true;
            return Status::fail(DEKOPHONY_ERR_OUT_OF_MEMORY, "ac4", "allocation failed");
        } catch (const std::exception& e) {
            if (fatal) failed = true;
            return Status::fail(DEKOPHONY_ERR_INTERNAL, "ac4", e.what());
        }
    }
};
Status closed() {
    return Status::fail(DEKOPHONY_ERR_STATE, "ac4", "decoder is not open in the requested mode");
}
}  // namespace
struct Decoder::State : Playback {
    std::shared_ptr<const Session> session = std::make_shared<Session>();
    std::unique_ptr<detail::Input> source;
    std::vector<uint8_t> bytes;
    uint64_t limit = 0;
    std::optional<uint64_t> packets;
};
struct Decoder::Checkpoint {
    std::shared_ptr<const Session> session;
    std::unique_ptr<detail::Input::Position> position;
    detail::PipelineState pipeline;
    detail::Timeline timeline;
    Statistics statistics;
    bool finished = false;
};
Decoder::Decoder() = default;
Decoder::~Decoder() = default;
void Decoder::close() {
    state_.reset();
}
Status Decoder::open_stream(const Options& options) {
    close();
    if (options.target_level > 0 || options.target_level < -31)
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "ac4", "target level must be -31..0 dBFS");
    state_ = std::make_unique<State>();
    state_->pipeline.options = options;
    return Status::success();
}
Status Decoder::open(const DecodeRequest& request) {
    auto status = open_stream(request.options);
    if (!status.ok()) return status;
    auto& s = *state_;
    status = s.call([&] {
        s.source = detail::open_input(request.path);
        s.limit = request.frame_limit;
        s.timeline.start = s.source->start;
        s.timeline.end = s.source->end;
        require(s.source->read(s.bytes), "empty AC-4 input");
        s.packet(s.bytes, s.source->step);
    });
    if (!status.ok()) close();
    return status;
}
uint64_t Decoder::packet_count() const {
    if (!state_ || !state_->source) return 0;
    auto& s = *state_;
    if (!s.packets) {
        const auto decoded = s.statistics.coded_frames;
        try {
            s.packets = decoded + s.source->remaining_packets(s.limit ? s.limit - decoded : UINT64_MAX);
        } catch (const Status&) {
            // Leave diagnostics and the packet index to the normal read path.
            s.packets = 0;
        }
    }
    return *s.packets;
}
uint64_t Decoder::sample_count() const {
    const auto count = packet_count();
    if (!count) return 0;
    auto& s = *state_;
    const auto step = s.pipeline.clock.sample(s.pipeline.clock.length);
    if (count > uint64_t(INT64_MAX / step)) return 0;
    const auto stop = std::min(s.source->end, int64_t(count) * step);
    return std::max<int64_t>(0, stop - s.source->start);
}
Status Decoder::read(audio::ObjectAudioFrame& frame, bool& eof) {
    eof = false;
    if (!state_ || !state_->source || state_->failed) return closed();
    auto& s = *state_;
    return s.call([&] {
        while (!s.finished && s.timeline.output.empty()) {
            if ((s.limit && s.statistics.coded_frames >= s.limit) || !s.source->read(s.bytes))
                s.finish();
            else
                s.packet(s.bytes, s.source->step);
        }
        if (s.timeline.output.empty())
            eof = true;
        else
            s.pop(frame);
    });
}
Status Decoder::push_packet(std::span<const uint8_t> payload) {
    if (!state_ || state_->source) return closed();
    return state_->call([&] { state_->packet(payload); });
}
Status Decoder::finish() {
    if (!state_ || state_->source) return closed();
    return state_->call([&] { state_->finish(); });
}
bool Decoder::ready() const {
    return state_ && !state_->failed && !state_->timeline.output.empty();
}
Status Decoder::pull(audio::ObjectAudioFrame& frame) {
    if (!ready() || state_->source) return closed();
    return state_->call([&] { state_->pop(frame); });
}
Status Decoder::checkpoint(CheckpointPtr& out) const {
    if (!state_ || state_->failed) return closed();
    auto& s = *state_;
    return s.call([&] {
        auto point = std::make_shared<Checkpoint>();
        point->session = s.session;
        if (s.source) point->position = s.source->tell();
        point->pipeline = s.pipeline;
        point->timeline = s.timeline;
        point->statistics = s.statistics;
        point->finished = s.finished;
        out = std::move(point);
    }, false);
}
Status Decoder::restore(const CheckpointPtr& point) {
    if (!state_) return closed();
    auto& s = *state_;
    if (!point || point->session != s.session)
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "ac4", "checkpoint from another session");
    return s.call([&] {
        Playback next;
        static_cast<detail::PipelineState&>(next.pipeline) = point->pipeline;
        next.timeline = point->timeline;
        next.statistics = point->statistics;
        next.finished = point->finished;
        if (s.source) s.source->seek(*point->position);
        static_cast<Playback&>(s) = std::move(next);
    }, false);
}
Statistics Decoder::stats() const {
    return state_ ? state_->statistics : Statistics{};
}
}  // namespace dekophony::ac4
