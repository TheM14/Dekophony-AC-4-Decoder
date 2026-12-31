#include "seek_index.h"
#include <chrono>

namespace dekophony::ac4::detail {
void SeekIndex::remember(const Input& input, const Pipeline& pipeline) {
    const auto frame = pipeline.frames;
    if (frame != next_.load(std::memory_order_relaxed)) return;

    // Build and retire syntax histories outside the lock. Two readers can
    // reach the same boundary, but only one may publish it.
    auto entry = std::make_shared<Entry>(Entry{frame, input.tell(), pipeline.restart()});
    std::array<Snapshot, capacity / 2> retired;
    std::lock_guard lock(mutex_);
    if (frame != int64_t(size_) * stride_) return;
    if (size_ == capacity) {
        for (size_t i = 0; i < capacity / 2; ++i) {
            retired[i] = std::move(entries_[2 * i + 1]);
            if (i) entries_[i] = std::move(entries_[2 * i]);
        }
        size_ /= 2;
        stride_ *= 2;
    }
    entries_[size_++] = std::move(entry);
    next_.store(frame + stride_, std::memory_order_relaxed);
    published_.store(frame);
}

SeekIndex::Snapshot SeekIndex::before(int64_t frame) const {
    std::lock_guard lock(mutex_);
    const auto slot = std::min<int64_t>(int64_t(size_) - 1, frame / stride_);
    return entries_[slot];
}

SeekIndex::~SeekIndex() {
    cancel();
    if (worker_.joinable()) worker_.join();
}

Status SeekIndex::start(const Input& input, Options options, Clock clock, uint64_t limit) {
    std::lock_guard lock(control_);
    if (state_ == IndexState::Building || state_ == IndexState::Complete) return Status::success();
    if (state_ == IndexState::Cancelling)
        return Status::fail(DEKOPHONY_ERR_STATE, "ac4", "index cancellation is pending");
    // A terminal state is published only after all scan resources are released.
    if (worker_.joinable()) worker_.join();
    stopping_.store(false);
    error_ = DEKOPHONY_OK;
    try {
        worker_ = std::thread(&SeekIndex::run, this, std::cref(input), options, clock, limit);
        state_ = IndexState::Building;
        return Status::success();
    } catch (const std::bad_alloc&) {
        error_ = DEKOPHONY_ERR_OUT_OF_MEMORY;
    } catch (const std::system_error&) {
        error_ = DEKOPHONY_ERR_INTERNAL;
    }
    state_ = IndexState::Failed;
    return Status::fail(error_, "ac4", "cannot start AC-4 index worker");
}

void SeekIndex::cancel() {
    std::lock_guard lock(control_);
    if (state_ != IndexState::Building) return;
    state_ = IndexState::Cancelling;
    stopping_.store(true);
    wake_.notify_one();
}

IndexProgress SeekIndex::progress() const {
    std::lock_guard lock(control_);
    const auto total = total_.load();
    const auto indexed = state_ == IndexState::Complete ? total : uint64_t(published_.load());
    return {state_, indexed, total, 0, error_};
}

void SeekIndex::run(const Input& input, Options options, Clock clock, uint64_t limit) noexcept {
    auto error = DEKOPHONY_OK;
    try {
        scan(input, options, clock, limit);
    } catch (const Status& status) {
        error = status.code();
    } catch (const std::bad_alloc&) {
        error = DEKOPHONY_ERR_OUT_OF_MEMORY;
    } catch (...) {
        error = DEKOPHONY_ERR_INTERNAL;
    }
    std::lock_guard lock(control_);
    if (stopping_.load()) {
        state_ = IndexState::Cancelled;
    } else {
        error_ = error;
        state_ = error == DEKOPHONY_OK ? IndexState::Complete : IndexState::Failed;
    }
}

void SeekIndex::scan(const Input& input, Options options, Clock clock, uint64_t limit) {
    using namespace std::chrono;
    using Timer = steady_clock;
    std::unique_ptr<Input> reader;
    Pipeline pipeline;
    std::vector<uint8_t> bytes;
    constexpr double bytes_per_second = 32 * 1024 * 1024;
    auto start = Timer::now();
    Timer::duration work{};
    size_t consumed = 0;
    while (!stopping_.load()) {
        if (busy_.load()) {
            std::unique_lock lock(control_);
            waiting_.store(true);
            wake_.wait_for(lock, 4ms, [&] { return stopping_.load() || !busy_.load(); });
            waiting_.store(false);
            continue;
        }
        if (!reader || pipeline.frames < published_.load()) {
            // A foreground jump may have advanced the index while we yielded.
            auto entry = before(INT64_MAX);
            if (reader)
                reader->seek(*entry->position);
            else
                reader = input.fork(*entry->position);
            pipeline = {};
            pipeline.clock = clock;
            pipeline.options = options;
            pipeline.resume(entry->syntax, entry->frame);
            continue;
        }
        const auto begin = Timer::now();
        const auto frame = uint64_t(pipeline.frames);
        if ((limit && frame >= limit) || !reader->read(bytes)) {
            set_total(frame);
            return;
        }
        if (stopping_.load()) return;
        pipeline.decode(bytes, true);
        remember(*reader, pipeline);

        // Pace bursts by both elapsed work and payload bytes. No timer or
        // sleep runs on the playback thread. Cancellation wakes the worker.
        consumed += bytes.size();
        work += Timer::now() - begin;
        if (work < 24ms && consumed < 1024u * 1024) continue;
        const auto io = duration_cast<Timer::duration>(duration<double>(consumed / bytes_per_second));
        const auto deadline = start + std::max(work + work / 2, io);
        std::unique_lock lock(control_);
        wake_.wait_until(lock, deadline, [&] { return stopping_.load(); });
        start = Timer::now();
        work = {};
        consumed = 0;
    }
}
}  // namespace dekophony::ac4::detail
