#pragma once
#include "syntax.h"
#include <functional>
#include <memory>
namespace dekophony::ac4::detail {
class Input {
public:
    // Bookmarks are valid on independent readers of this same file session.
    struct Position {
        virtual ~Position() = default;
    };
    virtual std::unique_ptr<Position> tell() const = 0;
    virtual void seek(const Position& position) = 0;
    virtual std::unique_ptr<Input> fork(const Position& position) const = 0;
    virtual ~Input() = default;
    virtual uint64_t remaining_packets(uint64_t limit, const std::function<bool()>& cancelled) const = 0;
    virtual bool read(std::vector<uint8_t>& packet) = 0;
    int64_t start = 0, end = INT64_MAX, step = 0;
};
std::unique_ptr<Input> open_input(const std::string& path);
}  // namespace dekophony::ac4::detail
