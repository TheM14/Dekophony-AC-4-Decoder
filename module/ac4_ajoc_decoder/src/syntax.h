#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "dekophony/object_audio.h"
#include "dekophony/status.h"
#include "foundation/bit_reader.h"

namespace dekophony::ac4::detail {
using Bytes = std::span<const std::uint8_t>;
using Ints = std::vector<int>;
using Reals = std::vector<double>;

inline void require(bool condition, const char* reason,
                    dekophony_error code = DEKOPHONY_ERR_INPUT_FORMAT) {
    if (!condition) throw Status::fail(code, "ac4", reason);
}
class Bits {
    bits::BitReader input_;

public:
    explicit Bits(Bytes data) : input_(data.data(), data.size()) {}
    size_t pos() const { return input_.position(); }
    size_t left() const { return input_.remaining_bits(); }
    int prefix_byte() const {
        // Always load two bytes, even at a byte boundary. Use the checked
        // bit reader for the last byte or a short suffix.
        if (left() < 9) return -1;
        const auto* p = input_.data() + pos() / 8;
        return (((p[0] << 8) | p[1]) >> (8 - (pos() & 7))) & 255;
    }
    int get(unsigned count = 1) {
        require(count <= 30, "invalid field width");
        int value = static_cast<int>(input_.read(count));
        if (input_.failed())
            throw Status::fail(input_.error(), "ac4", "truncated field at bit " + std::to_string(pos()));
        return value;
    }
    void skip(size_t n) {
        require(input_.skip(n), "truncated AC-4 payload", DEKOPHONY_ERR_BITSTREAM_TRUNCATED);
    }
    void align() { skip((8 - pos() % 8) % 8); }
    void finish(size_t end) {
        require(pos() <= end, "field exceeds declared size");
        skip(end - pos());
    }
    int var(int n) {
        int v = 0;
        for (;;) {
            v += get(n);
            if (!get()) return v;
            require(v < (1 << (24 - n)) - 1, "variable field exceeds frame size");
            v = (v + 1) << n;
        }
    }
    int ext(int n, int extra = 2) {
        const int v = get(n);
        return v == (1 << n) - 1 ? v + var(extra) : v;
    }
    int index() { return ext(2); }
    int count() {
        const int v = get(2);
        return v ? v : 4 + var(2);
    }
};
template <auto& books>
int huffman(Bits& b, int book) {
    struct Prefix {
        short node = 0;
        uint8_t length = 0;
    };
    // Negative nodes are complete symbols. Longer codes resume at the
    // original tree node reached by the first eight bits.
    static const auto prefixes = [] {
        std::array<std::array<Prefix, 256>, std::size(books)> lookup{};
        for (size_t i = 0; i < lookup.size(); ++i)
            for (int byte = 0; byte < 256; ++byte) {
                auto& entry = lookup[i][byte];
                while (entry.node >= 0 && entry.length < 8) {
                    int bit = (byte >> (7 - entry.length)) & 1;
                    entry.node = books[i][entry.node + bit];
                    ++entry.length;
                }
            }
        return lookup;
    }();
    int node = 0;
    int byte = b.prefix_byte();
    if (byte >= 0) {
        auto entry = prefixes[book][byte];
        b.skip(entry.length);
        node = entry.node;
    }
    while (node >= 0) node = books[book][node + b.get()];
    return node + 512;
}
struct Clock {
    int index = 13, length = 2048;
    int slots() const { return length / 64; }
    int step() const { return length >= 1536 ? 2 : 1; }
    int history() const { return 3 * step(); }
    int controls() const { return index == 13 || index < 5 ? 1 : index < 10 ? 2 : 4; }
    int delay() const { return controls() * length - length / 2 - 288; }
    int pcm_delay() const { return delay() - 64 * history(); }
    int64_t sample(int64_t t) const { return index == 1 || index == 4 ? (25 * t + 12) / 24 : t; }
};
struct OamdCommon {
    std::optional<audio::ProgramTrim> trim;
    bool distribute = false;
    // No common header yet, or manual control. A header without headphone()
    // explicitly restores Mid, even when an object also carries a mode.
    std::optional<audio::BinauralMode> forced_mode;
};
OamdCommon read_common(Bits& b);
// Only full-band signals are assigned here. An empty list denotes DYN.
using Bed = std::vector<audio::BedChannel>;
Bed read_assignment(Bits& b, int signals);
struct Stream {
    std::optional<OamdCommon> common;
    Bed downmix_bed, upmix_bed;
    int group = 0, slot = 0, inputs = 0, outputs = 0;
    bool lfe = false, fixed = false, iframe = false;
    Bytes audio, metadata;
    double gain = 1;
};
struct Toc {
    Clock clock;
    int sequence = 0, dialnorm = -1;
    bool alternative = false;
    std::vector<Stream> streams;
};
struct Levels {
    Ints codes;
};
Bytes sync_payload(Bytes& data);
Toc parse_toc(Bytes payload, Levels& levels, int target);
}  // namespace dekophony::ac4::detail
