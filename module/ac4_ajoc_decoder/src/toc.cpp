#include "syntax.h"
#include "foundation/bed_channels.h"
#include <set>

namespace dekophony::ac4::detail {
Bytes sync_payload(Bytes& data) {
    Bits b(data);
    const int word = b.get(16);
    require(word == 0xac40 || word == 0xac41, "expected AC-4 sync word");
    int size = b.get(16);
    if (size == 65535) size = b.get(24);
    size_t offset = b.pos() / 8;
    b.skip(8u * size);
    if (word == 0xac41) {
        int crc = 0;
        for (auto x : data.subspan(2, offset + size - 2)) {
            crc ^= x << 8;
            for (int i = 0; i < 8; ++i) crc = ((crc << 1) ^ ((crc & 32768) ? 0x8005 : 0)) & 65535;
        }
        require(crc == b.get(16), "AC-4 CRC mismatch");
    }
    auto result = data.subspan(offset, size);
    data = data.subspan(b.pos() / 8);
    return result;
}

Bed read_assignment(Bits& b, int signals) {
    if (b.get()) return {};
    require(!b.get(), "A-JOC ISF objects are unsupported", DEKOPHONY_ERR_NOT_SUPPORTED);
    Bed channels;
    bool preset = b.get() != 0;
    if (preset || b.get()) {
        // Tables 63 and 65. Expand the standard pairs in speaker order.
        // LFE and LFE2 in either mask are ignored: b_lfe is independent.
        if (preset || !b.get()) {
            constexpr int lr = 1, lrc = lr | 2, side = lrc | 8, rear = side | 16;
            constexpr int top = 64, heights = 32 | 128;
            constexpr int codes[] = {lr, lrc, side, side | top, side | heights,
                                     rear, rear | top, rear | heights};
            constexpr int groups[] = {3, 4, 0, 3 << 4, 3 << 6, 3 << 8, 3 << 10, 3 << 12, 3 << 14, 0};
            int flags = preset ? codes[b.get(3)] : b.get(10);
            int mask = 0;
            for (int i = 0; i < 10; ++i)
                if (flags & (1 << i)) mask |= groups[i];
            channels = bed::object_channels(mask);
        } else
            channels = bed::object_channels(b.get(17));
    } else {
        int count = signals == 1 ? 1 : 1 + b.get(std::bit_width(unsigned(signals - 1)));
        for (int i = 0; i < count; ++i) {
            auto label = static_cast<audio::BedChannel>(b.get(4));
            if (label != audio::BedChannel::kLfe) channels.push_back(label);
        }
    }
    // Section 6.3.2.8.1 permits dynamic signals after the static prefix.
    require(int(channels.size()) <= signals, "too many A-JOC bed assignments");
    return channels;
}
namespace {
void emdf(Bits& b) {
    b.ext(2);
    b.ext(3, 3);
    if (b.get()) b.index();
    for (int i = 0, lengths = b.get(4); i < 2; ++i, lengths >>= 2) {
        int n = lengths & 3;
        if (n) b.skip(8u << (2 * (n - 1)));
    }
}
struct Presentation {
    int version = 0, index = -1, factor = 1;
    bool alternative = false;
    Ints groups;
};
Presentation presentation(Bits& b, int rate) {
    Presentation p;
    bool single = b.get() != 0;
    int config = single ? 0 : b.ext(3);
    while (b.get()) require(++p.version <= 2, "unknown presentation version");
    bool extra = !single && config == 6;
    if (!extra) {
        b.skip(3);
        if (b.get()) b.var(2);
        if (rate <= 4 || (rate >= 7 && rate <= 9)) {
            if (b.get()) p.factor = rate >= 2 && rate <= 4 && b.get() ? 4 : 2;
        }
        if (rate >= 5 && rate <= 9 && p.factor == 1) b.skip(1);
        if (rate >= 10 && rate <= 12 && b.get()) b.skip(1);
        emdf(b);
        if (b.get()) b.skip(1);
        int groups = 1;
        if (!single) {
            b.skip(1);
            require(config <= 5, "extended presentation configuration unsupported");
            groups = config == 5 ? 2 + b.ext(2) : config >= 3 ? 3 : 2;
        }
        require(groups <= 64, "too many presentation groups");
        while (groups--) p.groups.push_back(b.ext(3));
        b.skip(1);
        extra = b.get() != 0;
        p.alternative = b.get() != 0;
        b.skip(1);
        p.index = b.index();
    }
    if (extra)
        for (int i = b.count(); i; --i) emdf(b);
    return p;
}
struct Group {
    int metadata = -1;
    std::vector<Stream> streams;
    Ints indices;
};
Group group(Bits& b, int id, int factor) {
    Group g;
    require(b.get() && !b.get(), "missing substreams or unsupported HSF");
    int count = b.get() ? 1 : 2 + b.ext(2);
    require(count <= 64, "too many AC-4 substreams in group");
    require(!b.get(), "channel-based AC-4 is unsupported by the A-JOC decoder",
            DEKOPHONY_ERR_NOT_SUPPORTED);
    if (b.get()) {
        b.skip(1);
        g.metadata = b.index();
    }
    for (int i = 0; i < count; ++i) {
        require(b.get(), "expected A-JOC substream", DEKOPHONY_ERR_NOT_SUPPORTED);
        Stream s;
        s.group = id;
        s.slot = i;
        s.lfe = b.get() != 0;
        s.fixed = b.get() != 0;
        s.inputs = s.fixed ? 5 : 1 + b.get(4);
        if (!s.fixed) s.downmix_bed = read_assignment(b, s.inputs);
        if (b.get()) s.common = read_common(b);
        s.outputs = 1 + b.ext(4, 3);
        require(s.outputs <= 128, "invalid A-JOC output count");
        s.upmix_bed = read_assignment(b, s.outputs);
        require(!b.get(), "unsupported sample rate multiplier");
        if (b.get()) {
            b.skip(2);
            if (b.get()) b.skip(2);
        }
        s.iframe = b.get() != 0;
        b.skip(factor - 1);
        g.indices.push_back(b.index());
        g.streams.push_back(s);
    }
    if (b.get()) {
        b.skip(3);
        if (b.get()) b.skip(b.get() ? 17 : 8 * b.get(6));
    }
    return g;
}
void loudness(Bits& b) {
    if (b.get(2) == 3) b.skip(4);
    if (b.get(4)) {
        if (b.get()) b.skip(3);
        b.skip(1);
    }
    for (int width : {11, 14, 11, 11, 11, 11})
        if (b.get()) b.skip(width);
    if (b.get()) {
        while (!b.get()) {
        }
        b.skip(1);
        if (b.get()) b.skip(11);
    }
    for (int width : {13, 11, 11, 8})
        if (b.get()) b.skip(width);
    if (b.get()) b.skip(b.ext(5, 4));
}
int read_levels(Bits& b, bool alternative, int streams, int groups, Levels& levels) {
    if (alternative) {
        if (b.get()) b.skip(8 * (b.get() ? b.get(5) : 32));
        for (int t = 1 + b.ext(2); t; --t) {
            b.skip(7);
            for (int width : {4, 6, 5})
                if (b.get()) b.skip(width);
            for (int i = 0; i < streams; ++i)
                if (b.get() && b.get()) b.var(2);
        }
    }
    if (b.get()) {
        int n = 1 + b.ext(4);
        b.align();
        b.skip(8u * n);
    }
    int result = b.get(7);
    if (groups > 1) {
        if (b.get()) loudness(b);
        int size = b.get(5);
        if (b.get()) size += b.var(3) << 5;
        b.skip(size);
        if (!b.get())
            levels.codes.clear();
        else if (!b.get()) {
            levels.codes.resize(groups);
            for (auto& code : levels.codes) code = b.get(6);
        }
    } else
        levels.codes.clear();
    return result;
}
}  // namespace

Toc parse_toc(Bytes payload, Levels& levels, int target) {
    Bits b(payload);
    require(b.ext(2) == 2, "expected AC-4 bitstream version 2");
    Toc result;
    result.sequence = b.get(10);
    if (b.get() && b.get(3)) b.skip(2);
    require(b.get(), "ObjectAudioFrame requires 48 kHz", DEKOPHONY_ERR_NOT_SUPPORTED);
    int index = b.get(4);
    constexpr int lengths[] = {1920, 1920, 2048, 1536, 1536, 960, 960,
                               1024, 768,  768,  512,  384,  384, 2048};
    require(index < 14, "reserved frame rate");
    result.clock = {index, lengths[index]};
    b.skip(1);
    int count = b.get() ? 1 : b.get() ? 2 + b.var(2) : 0;
    require(count > 0 && count <= 64, "invalid presentation count");
    int base = b.get() ? 1 + b.ext(5, 3) : 0;
    if (b.get()) {
        b.skip(16);
        if (b.get()) b.skip(128);
    }
    Presentation first;
    Ints factors;
    for (int i = 0; i < count; ++i) {
        auto p = presentation(b, index);
        for (int id : p.groups) {
            require(id < 256, "invalid group reference");
            if (id >= int(factors.size())) factors.resize(id + 1, 1);
            factors[id] = p.factor;
        }
        if (!i) first = p;
    }
    require(!first.groups.empty(), "no audio presentation");
    std::vector<Group> groups;
    for (int i = 0; i < int(factors.size()); ++i) groups.push_back(group(b, i, factors[i]));
    int n = b.count();
    require(n <= 4096, "too many substreams");
    bool sizes = n != 1 || b.get();
    std::vector<size_t> lengths_bytes(n);
    if (sizes)
        for (auto& size : lengths_bytes) {
            bool more = b.get() != 0;
            size = b.get(10);
            if (more) size += size_t(b.var(2)) << 10;
        }
    b.align();
    b.skip(8u * base);
    if (!sizes) lengths_bytes[0] = b.left() / 8;
    std::vector<Bytes> parts;
    for (auto size : lengths_bytes) {
        require(size <= b.left() / 8, "substream exceeds AC-4 frame");
        parts.push_back(payload.subspan(b.pos() / 8, size));
        b.skip(8 * size);
    }
    auto part = [&](int i) {
        require(i >= 0 && i < n, "bad substream index");
        return parts[i];
    };
    // An OAMD substream may be shared. Its index cannot alias audio or
    // presentation payloads, even when the physical order changes.
    std::set<int> metadata;
    for (const auto& g : groups) {
        if (g.metadata < 0) continue;
        require(g.metadata < n && g.metadata != first.index, "invalid OAMD substream reference");
        metadata.insert(g.metadata);
    }
    int streams = 0;
    for (int id : first.groups) streams += int(groups[id].streams.size());
    result.alternative = first.alternative;
    if (first.version == 1) {
        Bits level(part(first.index));
        result.dialnorm =
            read_levels(level, first.alternative, streams, int(first.groups.size()), levels);
    } else {
        require(!target, "missing presentation dialnorm");
        levels.codes.clear();
    }
    const double gain = target ? std::pow(10., (target + .25 * result.dialnorm) / 20) : 1.;
    std::set<int> used;
    int objects = 0, j = 0;
    for (int id : first.groups) {
        const auto& g = groups[id];
        int code = j < int(levels.codes.size()) ? levels.codes[j] : 0;
        ++j;
        for (auto s : g.streams) {
            int physical = g.indices[s.slot];
            require(physical != first.index && !metadata.contains(physical),
                    "overlapping substream roles");
            require(used.insert(physical).second, "duplicate A-JOC substream");
            objects += s.outputs;
            require(objects <= 128, "too many presentation objects");
            if (g.metadata >= 0) {
                s.metadata = part(g.metadata);
                require(!s.metadata.empty(), "empty OAMD substream");
            }
            s.audio = part(physical);
            s.gain = code == 63 ? 0 : gain * std::pow(10., -code / 80.);
            result.streams.push_back(s);
        }
    }
    return result;
}
}  // namespace dekophony::ac4::detail
