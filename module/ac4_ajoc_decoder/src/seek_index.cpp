#include "seek_index.h"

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
}

SeekIndex::Snapshot SeekIndex::before(int64_t frame) const {
    std::lock_guard lock(mutex_);
    const auto slot = std::min<int64_t>(int64_t(size_) - 1, frame / stride_);
    return entries_[slot];
}
}  // namespace dekophony::ac4::detail
