#include "dekophony/ac4_ajoc_decoder.h"
#include "seek_index.h"
#include "timeline.h"

namespace dekophony::ac4 {
using detail::require;
namespace {
using Cancel = std::function<bool()>;
void poll(const Cancel& cancelled) {
    if (cancelled && cancelled()) throw Status::fail(DEKOPHONY_ERR_CANCELLED, "ac4", "seek cancelled");
}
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
struct Decoder::State {
    Playback live;
    std::shared_ptr<const Session> session = std::make_shared<Session>();
    std::unique_ptr<detail::Input> source;
    std::vector<uint8_t> bytes;
    uint64_t limit = 0;
    // The worker reads only the immutable file layout and format. Destroy
    // the index first so the worker is joined before releasing the source.
    detail::Clock clock;
    Options options;
    detail::SeekIndex index;

    uint64_t count(const Cancel& cancelled = {}) {
        if (const auto total = index.total()) return total;
        const auto decoded = live.statistics.coded_frames;
        const uint64_t left = limit ? limit - decoded : UINT64_MAX;
        const auto total = decoded + source->remaining_packets(left, cancelled);
        index.set_total(total);
        return total;
    }
    uint64_t length(uint64_t n) const {
        const auto step = clock.sample(clock.length);
        if (n > uint64_t(INT64_MAX / step)) return 0;
        const auto stop = std::min(source->end, int64_t(n) * step);
        return std::max<int64_t>(0, stop - source->start);
    }
    void next(Playback& to) {
        if ((limit && to.statistics.coded_frames >= limit) || !source->read(bytes)) {
            to.finish();
            return;
        }
        to.packet(bytes, source->step);
        index.remember(*source, to.pipeline);
    }
    void position(Playback& to, int64_t first, const Cancel& cancelled) {
        auto& p = to.pipeline;
        const auto entry = index.before(first);
        source->seek(*entry->position);
        p.options = options;
        p.clock = clock;
        p.resume(entry->syntax, entry->frame);
        while (p.frames < first) {
            poll(cancelled);
            require(source->read(bytes), "missing AC-4 packet");
            p.decode(bytes, true);
            index.remember(*source, p);
        }
        for (auto& path : p.paths) path.prime();
        to.timeline.restart(p);
    }
    void seek(Playback& to, uint64_t sample, const Cancel& cancelled) {
        poll(cancelled);
        // A published boundary proves that all earlier samples exist. Only
        // count raw sync headers when we still need to check the end point.
        auto packets = index.published();
        if (sample >= length(packets)) packets = count(cancelled);
        const auto size = length(packets);
        require(size && sample <= size, "sample outside presentation", DEKOPHONY_ERR_INVALID_ARGUMENT);
        const int64_t start = source->start + int64_t(sample);
        if (sample == size) {
            to.pipeline.options = options;
            to.pipeline.clock = clock;
            to.statistics = live.statistics;
            to.statistics.samples = to.statistics.updates = 0;
            to.statistics.coded_frames = packets;
            to.pipeline.frames = int64_t(packets);
            to.statistics.metadata_origin = live.pipeline.clock.sample(live.pipeline.origin()) - start;
            to.finished = true;
            return;
        }
        const auto step = clock.sample(clock.length);
        // Warm the transform, decorrelation filters and OAMD ramps in private.
        const auto warm = (48000 + step - 1) / step;
        auto first = std::max<int64_t>(0, start / step - warm);
        for (;;) {
            position(to, first, cancelled);
            to.timeline.start = start;
            to.timeline.end = source->end;
            auto earlier = first;
            while (!to.finished && to.timeline.output.empty()) {
                poll(cancelled);
                next(to);
                // A long matrix hold can outlive the filter warm-up. Include
                // the last update of every affected group in that case.
                if (first && to.pipeline.frames == first + warm / 4) {
                    for (const auto& path : to.pipeline.paths)
                        if (path.last_matrix >= 0) earlier = std::min(earlier, path.last_matrix);
                    if (earlier < first) break;
                }
            }
            if (earlier == first) break;
            first = earlier;
            to = Playback{};
        }
        poll(cancelled);
    }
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
    state_->live.pipeline.options = options;
    return Status::success();
}
Status Decoder::open(const DecodeRequest& request) {
    auto status = open_stream(request.options);
    if (!status.ok()) return status;
    auto& s = *state_;
    status = s.live.call([&] {
        s.source = detail::open_input(request.path);
        s.limit = request.frame_limit;
        s.index.remember(*s.source, s.live.pipeline);
        s.live.timeline.start = s.source->start;
        s.live.timeline.end = s.source->end;
        require(s.source->read(s.bytes), "empty AC-4 input");
        s.live.packet(s.bytes, s.source->step);
        s.clock = s.live.pipeline.clock;
        s.options = request.options;
        if (s.source->step) s.count();
    });
    if (!status.ok()) close();
    return status;
}
uint64_t Decoder::packet_count() const {
    if (!state_ || !state_->source) return 0;
    auto& s = *state_;
    if (const auto total = s.index.total()) return total;
    detail::SeekIndex::Foreground priority(s.index);
    try {
        return s.count();
    } catch (const Status&) {
        // Leave diagnostics and the packet index to the normal read path.
        return 0;
    }
}
uint64_t Decoder::sample_count() const {
    return state_ && state_->source ? state_->length(packet_count()) : 0;
}
Status Decoder::start_background_index() {
    if (!state_ || !state_->source) return closed();
    auto& s = *state_;
    return s.index.start(*s.source, s.options, s.clock, s.limit);
}
void Decoder::cancel_background_index() {
    if (state_) state_->index.cancel();
}
IndexProgress Decoder::index_progress() const {
    if (!state_ || !state_->source) return {};
    auto progress = state_->index.progress();
    progress.indexed_samples = state_->length(progress.indexed_packets);
    return progress;
}
Status Decoder::seek(uint64_t sample, const Cancel& cancelled) {
    if (!state_ || !state_->source || state_->live.failed) return closed();
    auto& s = *state_;
    detail::SeekIndex::Foreground priority(s.index);
    Playback candidate;
    std::unique_ptr<detail::Input::Position> saved;
    auto status = candidate.call([&] {
        saved = s.source->tell();
        s.seek(candidate, sample, cancelled);
    });
    if (status.ok())
        s.live = std::move(candidate);
    else if (saved)
        s.source->seek(*saved);
    return status;
}
Status Decoder::read(audio::ObjectAudioFrame& frame, bool& eof) {
    eof = false;
    if (!state_ || !state_->source || state_->live.failed) return closed();
    auto& live = state_->live;
    detail::SeekIndex::Foreground priority(state_->index);
    return live.call([&] {
        while (!live.finished && live.timeline.output.empty()) state_->next(live);
        if (live.timeline.output.empty())
            eof = true;
        else
            live.pop(frame);
    });
}
Status Decoder::push_packet(std::span<const uint8_t> payload) {
    if (!state_ || state_->source) return closed();
    return state_->live.call([&] { state_->live.packet(payload); });
}
Status Decoder::finish() {
    if (!state_ || state_->source) return closed();
    return state_->live.call([&] { state_->live.finish(); });
}
bool Decoder::ready() const {
    return state_ && !state_->live.failed && !state_->live.timeline.output.empty();
}
Status Decoder::pull(audio::ObjectAudioFrame& frame) {
    if (!ready() || state_->source) return closed();
    return state_->live.call([&] { state_->live.pop(frame); });
}
Status Decoder::checkpoint(CheckpointPtr& out) const {
    if (!state_ || state_->live.failed) return closed();
    auto& s = *state_;
    return s.live.call([&] {
        auto point = std::make_shared<Checkpoint>();
        point->session = s.session;
        if (s.source) point->position = s.source->tell();
        point->pipeline = s.live.pipeline;
        point->timeline = s.live.timeline;
        point->statistics = s.live.statistics;
        point->finished = s.live.finished;
        out = std::move(point);
    }, false);
}
Status Decoder::restore(const CheckpointPtr& point) {
    if (!state_) return closed();
    auto& s = *state_;
    if (!point || point->session != s.session)
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "ac4", "checkpoint from another session");
    return s.live.call([&] {
        Playback next;
        static_cast<detail::PipelineState&>(next.pipeline) = point->pipeline;
        next.timeline = point->timeline;
        next.statistics = point->statistics;
        next.finished = point->finished;
        if (s.source) s.source->seek(*point->position);
        s.live = std::move(next);
    }, false);
}
Statistics Decoder::stats() const {
    return state_ ? state_->live.statistics : Statistics{};
}
}  // namespace dekophony::ac4
