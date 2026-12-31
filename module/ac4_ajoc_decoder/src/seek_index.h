#pragma once

#include "input.h"
#include "pipeline.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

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

    // Foreground callers never wait for a scan or for background I/O.
    class Foreground {
    public:
        explicit Foreground(SeekIndex& index) : index_(index) { index_.busy_.store(true); }
        ~Foreground() {
            index_.busy_.store(false);
            if (index_.waiting_.load()) index_.wake_.notify_one();
        }
        Foreground(const Foreground&) = delete;
        Foreground& operator=(const Foreground&) = delete;

    private:
        SeekIndex& index_;
    };

    ~SeekIndex();
    Status start(const Input& input, Options options, Clock clock, uint64_t limit);
    void cancel();
    IndexProgress progress() const;
    uint64_t published() const { return uint64_t(published_.load()); }
    uint64_t total() const { return total_.load(); }
    void set_total(uint64_t packets) { total_.store(packets); }
    void remember(const Input& input, const Pipeline& pipeline);
    Snapshot before(int64_t frame) const;

private:
    static constexpr size_t capacity = 128;
    mutable std::mutex mutex_;
    std::array<Snapshot, capacity> entries_;
    size_t size_ = 0;
    int64_t stride_ = 64;
    std::atomic<int64_t> next_{0}, published_{0};
    std::atomic<uint64_t> total_{0};

    mutable std::mutex control_;
    std::condition_variable wake_;
    std::atomic<bool> busy_{false}, waiting_{false}, stopping_{false};
    std::thread worker_;
    IndexState state_ = IndexState::Idle;
    dekophony_error error_ = DEKOPHONY_OK;

    void run(const Input& input, Options options, Clock clock, uint64_t limit) noexcept;
    void scan(const Input& input, Options options, Clock clock, uint64_t limit);
};
}  // namespace dekophony::ac4::detail
