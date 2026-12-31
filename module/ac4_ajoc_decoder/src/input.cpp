#include "input.h"
#include "demux_internal.h"
#include "foundation/fs_utf8.h"

namespace dekophony::ac4::detail {
namespace {
// Use the same paged source, checked byte ranges and big-endian cursor as
// native E-AC-3 input. Only the sample description and packet contract differ.
namespace demux = eac3::demux::detail;
using demux::Cursor;
using demux::Offset;
constexpr uint32_t tag(const char (&s)[5]) {
    return uint32_t(s[0]) << 24 | uint32_t(s[1]) << 16 | uint32_t(s[2]) << 8 | s[3];
}
struct Box {
    uint32_t type;
    Cursor body;
};
Box box(Cursor& c) {
    require(++c.src->elements <= demux::max_entries, "too many MP4 boxes");
    auto begin = c.pos;
    Offset size = c.u32();
    auto type = c.u32();
    if (size == 1)
        size = c.u64();
    else if (!size)
        size = c.end - begin;
    require(size >= c.pos - begin, "invalid MP4 box size");
    return {type, c.take(size - (c.pos - begin))};
}
Cursor find(Cursor c, uint32_t type, bool required = true) {
    while (c.left()) {
        auto child = box(c);
        if (child.type == type) return child.body;
    }
    require(!required, "missing MP4 sample table");
    return {};
}
bool version(Cursor& c) {
    int v = c.u8();
    c.skip(3);
    require(v < 2, "invalid MP4 box version");
    return v == 1;
}
uint32_t timescale(Cursor c) {
    bool wide = version(c);
    c.skip(wide ? 16 : 8);
    auto scale = c.u32();
    require(scale, "zero MP4 timescale");
    return scale;
}
int64_t samples(uint64_t ticks, uint32_t scale) {
    require(ticks <= INT64_MAX / 48000 && ticks * 48000 % scale == 0,
            "non-integral AC-4 presentation time");
    return int64_t(ticks * 48000 / scale);
}
Cursor take_sync_frame(Cursor& raw) {
    auto header = raw;
    int word = header.u16();
    require(word == 0xac40 || word == 0xac41, "expected AC-4 sync word");
    unsigned size = header.u16();
    if (size == 65535) size = unsigned(header.number(3));
    return raw.take(header.pos - raw.pos + size + 2 * (word == 0xac41));
}
struct FilePosition : Input::Position {
    Cursor raw, sizes, chunks, table;
    unsigned count = 0, chunk = 0, change = 0, remaining = 0, per_chunk = 0;
    Offset offset = 0;

    // A present cursor always has a nonzero absolute end offset. Bookmarks
    // keep the byte ranges, never a pointer into another reader's page cache.
    void bind(demux::Source* src) {
        for (auto* c : {&raw, &sizes, &chunks, &table}) c->src = c->end ? src : nullptr;
    }
};
namespace fs = std::filesystem;
fs::file_time_type modified(const std::string& path) {
    std::error_code error;
    return fs::last_write_time(fs_utf8::to_path(path), error);
}
class File final : public Input, private FilePosition {
    const std::string path;
    const fs::file_time_type stamp;
    demux::Source source;
    unsigned fixed = 0, description = 0;
    bool wide = false;
    std::vector<std::pair<Offset, Offset>> media;

    void open_mp4(Cursor file) {
        Cursor movie;
        while (file.left()) {
            auto item = box(file);
            if (item.type == tag("moov")) movie = item.body;
            if (item.type == tag("mdat")) media.emplace_back(item.body.pos, item.body.end);
            require(item.type != tag("moof"), "fragmented AC-4 MP4 is unsupported",
                    DEKOPHONY_ERR_NOT_SUPPORTED);
        }
        require(movie && !media.empty(), "expected AC-4 syncframes or MP4");
        auto movie_scale = timescale(find(movie, tag("mvhd")));
        Cursor stbl, edit;
        uint32_t scale = 0;
        while (movie.left()) {
            auto item = box(movie);
            if (item.type != tag("trak")) continue;
            auto mdia = find(item.body, tag("mdia"));
            auto handler = find(mdia, tag("hdlr"));
            handler.skip(8);
            if (handler.u32() != tag("soun")) continue;
            auto candidate = find(find(mdia, tag("minf")), tag("stbl"));
            auto entries = find(candidate, tag("stsd"));
            entries.skip(4);
            auto descriptions = entries.u32();
            for (unsigned j = 1; j <= descriptions; ++j) {
                auto entry = box(entries);
                if (entry.type != tag("ac-4")) continue;
                require(!stbl, "expected a single AC-4 track and sample description");
                entry.body.skip(6);
                require(entry.body.u16() == 1, "unsupported MP4 data reference");
                stbl = candidate;
                description = j;
                scale = timescale(find(mdia, tag("mdhd")));
                edit = find(find(item.body, tag("edts"), false), tag("elst"), false);
            }
        }
        require(bool(stbl), "no clear AC-4 audio track");
        sizes = find(stbl, tag("stsz"));
        sizes.skip(4);
        fixed = sizes.u32();
        count = sizes.u32();
        require(count && count <= demux::max_entries && sizes.left() == (fixed ? 0 : 4ull * count),
                "invalid MP4 sample sizes");
        auto times = find(stbl, tag("stts"));
        times.skip(4);
        auto runs = times.u32();
        require(runs * 8ull == times.left(), "invalid stts table");
        uint64_t total = 0;
        while (times.left()) {
            auto run = times.u32();
            auto duration = samples(times.u32(), scale);
            require(run && duration > 0 && duration <= 4096 && (!step || step == duration),
                    "non-continuous AC-4 packet clock");
            total += run;
            step = duration;
        }
        require(total == count, "inconsistent MP4 sample count");
        auto composition = find(stbl, tag("ctts"), false);
        if (composition) {
            composition.skip(8);
            while (composition.left()) {
                composition.skip(4);
                require(!composition.u32(), "unsupported MP4 composition offset");
            }
        }
        end = step * count;
        if (edit) {
            bool long_edit = version(edit);
            require(edit.u32() == 1, "expected one continuous MP4 edit");
            auto length = samples(edit.number(long_edit ? 8 : 4), movie_scale);
            start = samples(edit.number(long_edit ? 8 : 4), scale);
            require(edit.u32() == 65536 && length && start <= end && length <= end - start,
                    "invalid AC-4 edit window");
            end = start + length;
        }
        chunks = find(stbl, tag("stco"), false);
        wide = !chunks;
        if (wide) chunks = find(stbl, tag("co64"));
        chunks.skip(4);
        auto n = chunks.u32();
        require(n && n <= count && chunks.left() == uint64_t(n) * (wide ? 8 : 4),
                "invalid MP4 chunk table");
        table = find(stbl, tag("stsc"));
        table.skip(4);
        auto entries = table.u32();
        require(entries && entries <= n && table.left() == 12ull * entries && table.u32() == 1,
                "invalid MP4 chunk map");
        change = 1;
    }

public:
    explicit File(const std::string& name)
        : path(fs_utf8::from_path(fs::absolute(fs_utf8::to_path(name)))),
          stamp(modified(path)),
          source(path) {
        Cursor c(source);
        auto word = c.u16();
        if (word == 0xac40 || word == 0xac41)
            raw = Cursor(source);
        else
            open_mp4(Cursor(source));
    }
    // Only immutable layout fields come from the live reader. The worker
    // opens its own file handle and starts from a published bookmark.
    File(const File& file, const Input::Position& position)
        : Input(file),
          path(file.path),
          stamp(file.stamp),
          source(path),
          fixed(file.fixed),
          description(file.description),
          wide(file.wide),
          media(file.media) {
        require(source.length == file.source.length && stamp != fs::file_time_type::min() &&
                    modified(path) == stamp,
                "AC-4 input changed since open", DEKOPHONY_ERR_IO);
        seek(position);
    }
    std::unique_ptr<Input> fork(const Input::Position& position) const override {
        return std::make_unique<File>(*this, position);
    }
    std::unique_ptr<Input::Position> tell() const override {
        auto position = std::make_unique<FilePosition>(static_cast<const FilePosition&>(*this));
        position->bind(nullptr);
        return position;
    }
    void seek(const Input::Position& position) override {
        static_cast<FilePosition&>(*this) = static_cast<const FilePosition&>(position);
        bind(&source);
    }
    uint64_t remaining_packets(uint64_t limit, const std::function<bool()>& cancelled) const override {
        if (!raw) return std::min<uint64_t>(limit, count);
        auto cursor = raw;
        uint64_t n = 0;
        while (n < limit && cursor.left()) {
            if (!(n % 64) && cancelled)
                require(!cancelled(), "seek cancelled", DEKOPHONY_ERR_CANCELLED);
            take_sync_frame(cursor);
            ++n;
        }
        return n;
    }
    bool read(std::vector<uint8_t>& packet) override {
        if (raw) {
            if (!raw.left()) return false;
            auto data = take_sync_frame(raw).bytes(demux::max_packet + 9);
            Bytes bytes = data;
            auto payload = sync_payload(bytes);
            packet.assign(payload.begin(), payload.end());
            return true;
        }
        if (!count) return false;
        if (!remaining) {
            ++chunk;
            if (chunk == change) {
                per_chunk = table.u32();
                require(per_chunk && table.u32() == description, "invalid AC-4 sample description");
                change = table.left() ? table.u32() : 0;
                require(!change || change > chunk, "invalid MP4 chunk order");
            }
            remaining = per_chunk;
            require(remaining <= count, "excess MP4 samples");
            offset = chunks.number(wide ? 8 : 4);
        }
        unsigned size = fixed ? fixed : sizes.u32();
        require(size && size <= demux::max_packet &&
                    std::any_of(media.begin(), media.end(),
                                [&](auto bounds) {
                                    return offset >= bounds.first && offset < bounds.second &&
                                           size <= bounds.second - offset;
                                }),
                "AC-4 packet outside MP4 media");
        packet.resize(size);
        source.read(offset, packet);
        offset += size;
        --remaining;
        if (!--count) require(!chunks.left() && !table.left() && !change, "unused MP4 chunk entries");
        return true;
    }
};
}  // namespace
std::unique_ptr<Input> open_input(const std::string& path) {
    return std::make_unique<File>(path);
}
}  // namespace dekophony::ac4::detail
