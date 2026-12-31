#pragma once

#include "input.h"
#include "pipeline.h"
#include <atomic>
#include <mutex>

namespace dekophony::ac4::detail {
// A reader can retain a single immutable entry even as the index is compacted.
class SeekIndex {
public:
    struct Entry {
        int64_t frame;
        std::unique_ptr<const Input::Position> position;
        Restart syntax;
    };
    using Snapshot = std::shared_ptr<const Entry>;

    void remember(const Input& input, const Pipeline& pipeline);
    Snapshot before(int64_t frame) const;

private:
    static constexpr size_t capacity = 128;
    mutable std::mutex mutex_;
    std::array<Snapshot, capacity> entries_;
    size_t size_ = 0;
    int64_t stride_ = 64;
    std::atomic<int64_t> next_{0};
};
}  // namespace dekophony::ac4::detail
