#include "dekophony/ac4_ajoc_decoder.h"
#include "timeline.h"
#include "bit_writer.h"
#include "ajoc/ajoc_tables.h"
#include "core/asf_tables.h"
#include "core/aspx_tables.h"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <thread>

using namespace dekophony::ac4;
using namespace dekophony::ac4::detail;
using dekophony::ac4::test::Writer;
namespace {
void check_object_gains() {
    Oamd oamd;
    MatrixParser matrices;
    Mixing mixing;
    Stream s;
    s.inputs = 5;
    s.outputs = 3;
    s.fixed = true;
    constexpr int copy = -1, mute = -2, reuse = -3, inactive = -4, defaults = -5, priority = -6;
    auto read = [&](bool independent, std::array<int, 6> codes) {
        s.iframe = independent;
        Writer w;
        w.put(1, 9);  // no branches or matrix points, predictor reset
        w.put(0b011, 3);
        w.put(2, 4);  // two updates per object
        w.put(0, 8);
        w.put(16 << 2, 8);
        for (size_t i = 0; i < codes.size(); ++i) {
            int code = codes[i];
            bool first = independent && !(i % 2);
            w.put(code == inactive);
            if (code != inactive) {
                if (!first) w.put(code == reuse);
                if (code == defaults)
                    w.put(1);
                else if (code == priority)
                    w.put((0b011 << 5) | 7, 8);
                else if (code == copy || code == mute)
                    w.put(code == copy ? 3 : 2, 4);
                else if (code != reuse)
                    w.put(code, 9);  // gain only, absolute index
                if (first)
                    w.put(0b1000011, 19);  // absolute position, default properties
                else
                    w.put(1);  // reuse render info
            }
            w.put(0);  // no extra data
        }
        Bits bits(w.data);
        auto events = oamd.parse(bits, s, false, matrices, mixing);
        require(bits.pos() == w.bit && events.size() == 2, "gain payload length");
        return events;
    };
    auto a = read(true, {20, 20, defaults, 30, copy, copy});
    require(a[0].states[0].gain_q == 2053 && a[0].states[2].gain_q == 4096 &&
                a[1].states[2].gain_q == 649, "gain copy after default and explicit gain");
    auto b = read(false, {copy, copy, reuse, priority, copy, copy});
    require(!b[0].states[0].gain_q && !b[1].states[0].gain_q &&
                b[0].states[2].gain_q == 649 && b[1].states[2].gain_q == 4096,
            "gain copy at first object or after reused and priority-only data");
    auto c = read(false, {20, 20, inactive, mute, copy, copy});
    require(!c[0].states[2].gain_q && !c[1].states[2].gain_q, "gain copy after inactivity and mute");
}

void check_object_timing() {
    Oamd oamd;
    MatrixParser matrices;
    Mixing mixing;
    Stream s;
    s.inputs = s.outputs = 1;
    constexpr int shared = -1, derive = -2;
    auto read = [&](int down, int up, bool config = false, bool coefficient = false) {
        Writer w;
        auto timing = [&](int updates) {
            w.put(updates, 4);
            for (int i = 0; i < updates; ++i) w.put(i << 6, 8);
        };
        w.put(1);
        timing(down);
        for (int i = 0; i < down; ++i) w.put(2, 2);  // inactive downmix
        w.put(0);  // no extension
        w.put(1, 7);  // no branches or matrix points, predictor reset
        w.put(config);
        w.put(0);  // new dialogue coefficients
        if (config) w.put(1, 3);  // one dialogue object
        if (coefficient) w.put(0);
        w.put(up >= 0);
        if (up >= 0)
            timing(up);
        else
            w.put(up == derive);
        int updates = up == derive ? down : up == shared ? 0 : up;
        for (int i = 0; i < updates; ++i) w.put(2, 2);  // inactive upmix
        Bits bits(w.data);
        auto events = oamd.parse(bits, s, false, matrices, mixing);
        require(bits.pos() == w.bit && int(events.size()) == updates, "OAMD timing or dialogue data");
        if (updates == 2) require(events[1].offset == 512, "second upmix update");
    };
    s.iframe = true;
    read(1, 1, true, true);
    s.iframe = false;
    read(1, 2, false, true);
    s.iframe = true;
    read(1, 1);  // the last dialogue configuration no longer applies
    s.iframe = false;
    read(0, 1);
    read(1, 0);
    read(0, 0);
    Writer header;
    header.put(1, 2);  // shared timing with no updates
    header.put(0, 4);
    s.metadata = header.data;
    read(1, shared);
    s.metadata = {};
    read(2, derive);
    s.iframe = true;
    bool rejected = false;
    try {
        read(1, 0);
    } catch (const dekophony::Status&) {
        rejected = true;
    }
    require(rejected, "zero updates on independent frame");
}

void check_headphones() {
    using Mode = dekophony::audio::BinauralMode;
    auto header = [](int operation) {
        Writer w;
        w.put(0b1010, 4);  // default ratio, no distribution, one extra byte
        w.put(0, 2);       // no trim or bed downmix
        w.put(1);
        w.put(operation, 3);
        w.put(0, 2);
        Bits bits(w.data);
        auto common = read_common(bits);
        require(bits.pos() == w.bit, "common headphone length");
        return common;
    };
    require(header(0).forced_mode == Mode::Off && header(1).forced_mode == Mode::Near &&
                header(2).forced_mode == Mode::Far && !header(3).forced_mode,
            "headphone operation codes");
    Oamd oamd;
    MatrixParser matrices;
    Mixing mixing;
    Stream s;
    s.inputs = s.outputs = 1;
    s.fixed = s.lfe = true;
    auto read = [&](int operation, int mode, bool independent) {
        s.common.reset();
        if (operation >= 0) s.common = header(operation);
        s.iframe = independent;
        Writer w;
        w.put(0, 6);  // no branches or matrix points
        w.put(1);     // predictor reset
        w.put(0b011, 3);  // no dialogue update, explicit timing
        w.put(0, 1);
        w.put(1, 3);
        w.put(0, 8);
        for (int j = 0; j < 2; ++j) {
            w.put(1);  // inactive, with no position change
            w.put(mode >= 0);
            if (mode >= 0) {
                w.put(0, 4);
                w.put(0b01, 2);
                w.put(mode, 2);
                w.put(0, 4);
            }
        }
        Bits bits(w.data);
        auto events = oamd.parse(bits, s, false, matrices, mixing);
        require(bits.pos() == w.bit && events.size() == 1 &&
                    !events[0].states[0].binaural_mode, "headphone payload or LFE");
        return events[0].states[1].binaural_mode;
    };
    require(read(3, 2, true) == Mode::Far && read(-1, -1, false) == Mode::Far &&
                read(-1, 0, false) == Mode::Off && read(-1, -1, true) == Mode::Mid,
            "manual mode changes, hold and independent reset");
    require(read(1, 2, true) == Mode::Near && read(-1, 3, false) == Mode::Near,
            "forced mode precedence");
}

void check_wet_columns() {
    Stream s;
    s.inputs = s.outputs = 1;
    s.fixed = s.iframe = true;
    auto read = [&](bool sparse, int wet, bool expand) {
        Writer w;
        w.put(0b0010, 4);  // one disabled decorrelator
        w.put(0b101, 3);   // one object, one point
        w.put(0, 11);
        w.put(7, 3);  // one fine band
        w.put(0);
        w.put(sparse);
        if (sparse) w.put(1);  // only the dry column has a presence flag
        w.put(1);              // frequency only
        w.put(0);              // dry absolute 50
        if (wet == 20) w.put(0);
        if (wet == 21) w.put(0b101, 3);
        w.put(0b011, 3);  // no dialogue, explicit timing
        w.put(1, 4);
        w.put(0, 8);
        w.put(2, 2);  // inactive object
        Oamd oamd;
        MatrixParser matrices;
        Mixing mixing;
        Bits bits(w.data);
        auto events = oamd.parse(bits, s, false, matrices, mixing, expand);
        require(bits.pos() == w.bit && events.size() == 1 && events[0].offset == 0 &&
                    events[0].states[0].not_active && !oamd.dialogue,
                "disabled column shifted the upmix");
        require(matrices.history.at(0).at(1).at(0) == (wet < 0 ? 20 : wet),
                "disabled column predictor");
        auto& point = mixing.points.at(0);
        require(expand ? point.wet.at(0) == Gains{} : point.wet.empty(),
                "disabled column entered the mix");
    };
    for (bool expand : {false, true}) {
        read(true, -1, expand);
        read(false, -1, expand);
        read(false, 20, expand);
        read(false, 21, expand);
    }
}

void check_matrix_history() {
    auto update = [](MatrixParser& parser, int points) {
        Writer w;
        w.put(0, 3);
        w.put(1);
        w.put(points, 2);
        for (int i = 0; i < points; ++i) {
            w.put(8 * i, 5);
            w.put(0, 6);
        }
        if (points) {
            w.put(7, 3);  // one fine dry band
            w.put(0, 2);
        }
        w.put(points == 2);
        if (points == 2) {
            w.put(0);  // absolute 50
            w.put(1);
            w.put(0b1101, 4);  // time difference -2
        } else if (points) {
            w.put(1);
            w.put(0);  // time difference zero
        }
        Bits bits(w.data);
        auto m = parser.parse(bits, 1, 1);
        require(bits.pos() == w.bit, "matrix payload length");
        return m;
    };
    MatrixParser parser;
    update(parser, 2);
    require(update(parser, 1).points[0].dry[0][0] == -410. / 2048, "second matrix reference");
    update(parser, 2);
    update(parser, 0);
    update(parser, 0);
    require(update(parser, 1).points[0].dry[0][0] == 0., "first matrix reference after gap");
}

void check_beds() {
    using namespace dekophony::audio;
    using C = BedChannel;
    auto read = [](int bits, int width, int channels) {
        Writer w;
        w.put(bits, width);
        Bits b(w.data);
        auto bed = read_assignment(b, channels);
        require(b.pos() == w.bit, "bed assignment length");
        return bed;
    };
    Bed five{C::kLeft, C::kRight, C::kCenter, C::kLeftSurround, C::kRightSurround};
    // The two masks also signal LFE and LFE2, ignored in A-JOC.
    require(read(0b001010, 6, 5) == five && read((2 << 10) | 0x20f, 15, 5) == five &&
                read((3 << 17) | 0x1003f, 22, 5) == five &&
                read((4 << 20) | 0x01245, 27, 5) == five &&
                read(13, 8, 1) == Bed{C::kTopBackRight} &&
                read(0b001000, 6, 8) == Bed{C::kLeft, C::kRight},
            "A-JOC bed channel order");
    try {
        read(0b01000, 5, 4);
        require(false, "ISF decoded as a bed");
    } catch (const dekophony::Status& e) {
        require(e.code() == DEKOPHONY_ERR_NOT_SUPPORTED, "wrong ISF status");
    }
    Stream s;
    s.iframe = s.lfe = true;
    s.inputs = 2;
    s.outputs = 5;
    s.downmix_bed = read(0b001000, 6, 2);
    s.upmix_bed = five;
    Writer w;
    auto fixed = [&](int count) {
        w.put(0b011, 3);  // L: active bed, default gain, no position
        w.put(0x60, 12);  // one byte, Far
        for (int i = 1; i <= count; ++i) {
            if (i == 3) {
                w.put(20, 10);  // LFE after L, R, C: -6 dB
                w.put(1);
                w.put(0x80, 12);  // trim bypass
            } else if (i == 4)
                w.put(6, 6);  // Ls copies the preceding LFE gain
            else
                w.put(2, 3);
        }
        w.put(1 << 2, 7);  // one alternative, individual gains
        for (int i = 0; i <= count; ++i) w.put(64 + i, 7);
        w.put(0);
    };
    w.put(0b10001, 5);  // one downmix update
    w.put(0, 8);
    fixed(s.inputs);
    w.put(0);  // no extension
    w.put(1, 11);  // no branches or matrix points, predictor reset
    w.put(0b0101, 4);  // no dialogue update, derive timing
    fixed(s.outputs);
    Bits b(w.data);
    Oamd oamd;
    MatrixParser matrices;
    Mixing mixing;
    auto events = oamd.parse(b, s, true, matrices, mixing);
    require(b.pos() == w.bit && events.size() == 1, "bed OAMD length");
    require(!events[0].states[0].binaural_mode && events[0].states[1].binaural_mode == BinauralMode::Far,
            "bed and LFE headphone commands");
    auto scene = [&](bool mixed) {
        Pipeline p;
        p.frames = 1;
        p.lfe = true;
        p.objects = 5 + mixed;
        Packet packet;
        if (mixed) {
            Stream dyn;
            dyn.inputs = dyn.outputs = 1;
            p.paths.emplace_back(dyn, p.clock);
            Event e;
            e.states.resize(1);
            packet.metadata.push_back({e});
        }
        p.paths.emplace_back(s, p.clock);
        packet.metadata.push_back(events);
        packet.pcm.resize(p.objects + 1, Reals(p.clock.length));
        Timeline timeline;
        timeline.accept(p, std::move(packet));
        timeline.finish(p, Planes(p.objects + 1, Reals(p.trim())));
        return timeline.output.back().metadata.value();
    };
    auto bed = scene(false);
    five.insert(five.begin(), C::kLfe);
    require(bed.program.bed_labels == five && bed.program.bed_mask == 63 && bed.program.content_bed &&
                bed.program.num_bed_objects == 6 && bed.program.num_dynamic_objects == -1 &&
                object_indices(bed) == std::vector<uint32_t>{1, 2, 3, 4, 5} &&
                bed.objects[0].blocks[0].render.gain_q == 2053 &&
                bed.objects[1].blocks[0].render.gain_q == 4096 &&
                bed.objects[4].blocks[0].render.gain_q == 2053 &&
                bed.trim.disable_per_object[0] && !bed.trim.disable_per_object[3],
            "fixed bed layout and LFE");
    auto mixed = scene(true);
    require(mixed.program.num_dynamic_objects == 6 && mixed.objects[2].blocks[0].render.qx == 0 &&
                mixed.objects[3].blocks[0].render.qx == 32767 &&
                mixed.objects[3].blocks[0].render.qy == 0,
            "mixed group track order and speaker positions");
}

enum class Signal { Silent, Extended, Damaged };

// A low-band pilot with two high-band intervals. Change only the final
// signal row, leaving the noise rows and object commands in place.
void extended_mono(Writer& a, bool damaged) {
    a.put(1, 2);
    a.put(0b010011110100000, 15);  // 28..44, eight signal groups
    a.put(0, 2);                   // no companding
    a.put(1, 2);                   // ASF, long window
    a.put(1, 6);
    a.put(1 << 5, 9);
    a.symbol(tables::ASF_HCB_1, 80);
    a.put(160, 8);
    a.put(0);
    a.put(0, 3);  // crossover
    a.put(0b011, 3);
    a.put(0b0100, 4);  // DF then DT, both noise rows DF
    a.put(0, 5);
    a.symbol(tables::ASPX_HCB_ENV_LEVEL_15_F0, 22);
    for (int i = 1; i < 8; ++i) a.symbol(tables::ASPX_HCB_ENV_LEVEL_15_DF, 0);
    for (int i = 0; i < 8; ++i) a.symbol(tables::ASPX_HCB_ENV_LEVEL_15_DT, damaged ? 49 : 0);
    for (int i = 0; i < 2; ++i) a.symbol(tables::ASPX_HCB_NOISE_LEVEL_F0, 7);
}

std::vector<uint8_t> mono(int x, int offset, Signal signal) {
    Writer a;
    if (signal == Signal::Silent) {
        a.put(0, 3);  // all inputs active, no A-SPX, ASF
        a.put(1);
        a.put(0, 6);
        a.put(0, 8);
        a.put(0);
    } else
        extended_mono(a, signal == Signal::Damaged);
    a.put(1);
    a.put(0);
    a.put(1, 3);
    a.put(offset, 6);
    a.put(0, 2);
    a.put(1);
    a.put(0);
    a.put(0);  // inactive downmix, no extra bytes
    a.put(0, 3);
    if (signal == Signal::Silent)
        a.put(1, 4);  // no matrix update
    else {
        a.put(0b101, 3);
        a.put(0, 11);
        a.put(0b111001, 6);  // one fine band, frequency only
        a.symbol(tables::AJOC_HCB_DRY_FINE_F0, 53);
    }
    a.put(0);
    a.put(1);  // keep dialogue matrix
    a.put(0);
    a.put(1);  // use downmix timing
    a.put(0);
    a.put(1);  // active, default gain and priority
    a.put(x, 6);
    a.put(31, 6);
    a.put(1);
    a.put(0, 4);
    a.put(1);
    a.put(1);
    a.put(0);  // default zones and size
    Writer sub;
    sub.put(int(a.data.size()), 15);
    sub.put(0);
    sub.data.insert(sub.data.end(), a.data.begin(), a.data.end());
    return sub.data;
}
std::vector<uint8_t> packet(int seq, bool swap, bool duplicate = false, bool channels = false,
                            std::array<Signal, 2> signals = {}) {
    Writer pres;
    pres.put(0);
    pres.put(80, 7);
    pres.put(0, 7);  // -20 dBFS, no DRC
    pres.put(1);
    pres.put(seq != 0);
    if (!seq) {
        pres.put(8, 6);
        pres.put(signals[0] == Signal::Silent ? 63 : 0, 6);
    }
    std::array<std::vector<uint8_t>, 3> parts = {pres.data, mono(0, 2, signals[0]),
                                                  mono(62, 0, signals[1])};
    if (swap) std::swap(parts[1], parts[2]);

    Writer toc;
    toc.put(2, 2);
    toc.put(seq, 10);
    toc.put(0);
    toc.put(1);
    toc.put(13, 4);
    toc.put(1);
    toc.put(1);
    toc.put(0, 2);
    toc.put(0);
    toc.put(0, 3);
    toc.put(2, 2);
    toc.put(0, 16);
    toc.put(1, 3);
    toc.put(0, 3);  // presentation order 1, 0
    toc.put(0, 3);
    toc.put(1);
    toc.put(0, 2);
    for (int group = 0; group < 2; ++group) {
        toc.put(5, 3);
        toc.put(channels);
        toc.put(0);  // no shared OAMD
        toc.put(1);
        toc.put(0, 2);
        toc.put(0, 4);
        toc.put(1);
        toc.put(!seq && group == 1);
        if (!seq && group == 1) {
            toc.put(7, 3);  // default ratio, distribute bed, additional data
            toc.put(0);     // one byte
            toc.put(1);
            toc.put(2, 2);
            toc.put(0, 2);
            toc.put(1, 2);
            toc.put(0);
        }
        toc.put(0, 4);
        toc.put(1);
        toc.put(0, 2);
        toc.put(1);
        toc.put(duplicate ? 1 : 1 + (group ^ int(swap)), 2);
        toc.put(0);
    }
    toc.put(3, 2);
    for (auto& part : parts) toc.put(int(part.size()), 11);
    for (auto& part : parts) toc.data.insert(toc.data.end(), part.begin(), part.end());
    return toc.data;
}
void check(const dekophony::Status& status) {
    if (!status.ok()) throw status;
}
void check_group_recovery() {
    auto decode = [](int mask) {
        Decoder decoder;
        check(decoder.open_stream());
        std::array<std::vector<float>, 2> pcm;
        int events = 0;
        for (int i = 0; i < 9; ++i) {
            std::array signals = {Signal::Extended, Signal::Extended};
            if (i == 3)
                for (int g : {0, 1})
                    if (mask & (1 << g)) signals[g] = Signal::Damaged;
            check(decoder.push_packet(packet(i, i % 2 != 0, false, false, signals)));
            if (i == 8) check(decoder.finish());
            while (decoder.ready()) {
                dekophony::audio::ObjectAudioFrame f;
                check(decoder.pull(f));
                require(f.valid() && f.object_count == 2 && f.pts_samples == pcm[0].size(),
                        "group recovery timeline");
                for (int g : {0, 1}) {
                    auto samples = f.plane(2 - g);  // presentation order 1, 0
                    pcm[g].insert(pcm[g].end(), samples, samples + f.frame_samples);
                }
                if (f.metadata) {
                    auto& scene = *f.metadata;
                    require(f.pts_samples + scene.blocks[0].block_offset_samples ==
                                uint64_t(1601 + 2048 * (events / 2) + 64 * (events % 2)) &&
                                scene.objects[0].blocks[0].render.qx == 32767 &&
                                (!events || scene.objects[1].blocks[0].render.qx == 0),
                            "lost object command after A-SPX error");
                    ++events;
                }
            }
        }
        require(pcm[0].size() == 9 * 2048 && events == 18, "incomplete group recovery");
        return pcm;
    };
    auto normal = decode(0), both = decode(3);
    for (int g : {0, 1}) {
        auto one = decode(1 << g);
        require(one[1 - g] == normal[1 - g] && one[g] == both[g] && one[g] != normal[g],
                "A-SPX error leaked into another group");
        auto tail = one[g].begin() + 6 * 2048;
        require(std::any_of(tail, one[g].end(), [](float v) { return v != 0; }) &&
                    std::equal(tail, one[g].end(), normal[g].begin() + 6 * 2048),
                "A-SPX group failed to recover");
    }
}

void check_shared_subbands() {
    Clock clock;
    Stream wide, narrow;
    wide.inputs = wide.outputs = 2;
    wide.lfe = true;
    narrow.inputs = narrow.outputs = 1;
    Path loud(wide, clock), quiet(narrow, clock);
    SubbandBuffers buffers;
    auto run = [&](Path& path, double level) {
        CoreFrame core;
        Block block{clock.length, 1, Reals(clock.length)};
        block.spectrum[0] = level;
        core.channels.assign(path.inputs + path.lfe, Channel{block});
        Target target;
        target.dry.resize(path.inputs * path.outputs);
        for (int i = 0; i < path.inputs; ++i) target.dry[i * path.inputs + i].fill(1);
        Control control;
        control.matrix = {path.inputs, path.outputs, {}, {target}};
        return path.process({}, clock, &core, std::move(control), path.inputs, buffers);
    };
    for (int i = 0; i < 4; ++i) {
        auto signal = run(loud, 1024);
        if (i)
            for (const auto& row : signal)
                require(std::any_of(row.begin(), row.end(), [](double x) { return x != 0; }),
                        "missing active group");
        auto silence = run(quiet, 0);
        require(silence.size() == 1 && silence[0] == Reals(clock.length), "leakage between groups");
    }
}
IndexProgress wait_for_index(Decoder& decoder, uint64_t minimum = UINT64_MAX) {
    using namespace std::chrono;
    auto deadline = steady_clock::now() + seconds(15);
    for (;;) {
        auto p = decoder.index_progress();
        if (p.state != IndexState::Building && p.state != IndexState::Cancelling) return p;
        if (p.indexed_packets >= minimum) return p;
        require(steady_clock::now() < deadline, "index worker stalled");
        std::this_thread::sleep_for(milliseconds(1));
    }
}
void check_background(const DecodeRequest& request, uint64_t packets) {
    Decoder decoder;
    require(!decoder.start_background_index().ok(), "index before open");
    check(decoder.open_stream());
    require(!decoder.start_background_index().ok(), "packet mode indexed");
    check(decoder.open(request));
    auto progress = decoder.index_progress();
    require(progress.state == IndexState::Idle && !progress.total_packets, "eager raw scan");
    Decoder::CheckpointPtr initial;
    check(decoder.checkpoint(initial));

    // A seek has priority even when a worker is started during its callback.
    auto status = decoder.seek(0, [&] {
        check(decoder.start_background_index());
        check(decoder.start_background_index());
        require(decoder.index_progress().state == IndexState::Building, "worker unavailable");
        decoder.cancel_background_index();
        return true;
    });
    require(status.code() == DEKOPHONY_ERR_CANCELLED &&
                wait_for_index(decoder).state == IndexState::Cancelled,
            "independent seek and index cancellation");
    check(decoder.start_background_index());
    progress = wait_for_index(decoder, 256);
    require(progress.indexed_packets >= 256 && progress.indexed_samples == progress.indexed_packets * 2048 &&
                decoder.stats().coded_frames == 1 && !decoder.stats().samples && !decoder.ready(),
            "background scan touched playback");
    decoder.cancel_background_index();
    auto partial = wait_for_index(decoder);
    require((partial.state == IndexState::Cancelled || partial.state == IndexState::Complete) &&
                partial.indexed_packets >= progress.indexed_packets,
            "published index was discarded");
    int polls = 0;
    check(decoder.seek(partial.indexed_samples - 1, [&] { return ++polls > 200; }));
    require(decoder.index_progress().total_packets == partial.total_packets,
            "covered seek counted the raw suffix");
    require(decoder.packet_count() == packets, "wrong duration after partial seek");
    dekophony::audio::ObjectAudioFrame frame;
    bool eof = false;
    check(decoder.read(frame, eof));
    require(!eof && !frame.pts_samples && frame.frame_samples == 1 && frame.metadata &&
                frame.metadata->has_trim && frame.metadata->objects[0].blocks[0].render.qx == 32767,
            "partial seek lost scene or timing");

    check(decoder.start_background_index());
    check(decoder.seek((packets - 60) * 2048 + 137));
    check(decoder.restore(initial));
    check(decoder.read(frame, eof));
    require(!eof && !frame.pts_samples && frame.metadata &&
                frame.metadata->blocks[0].block_offset_samples == 1601,
            "foreground resume lost the file cursor");
    progress = wait_for_index(decoder);
    require(progress.state == IndexState::Complete && progress.error == DEKOPHONY_OK &&
                progress.total_packets == packets && progress.indexed_packets == packets,
            "incomplete background index");
    check(decoder.start_background_index());
    require(decoder.index_progress().state == IndexState::Complete, "completed index restarted");

    auto prefix = request;
    prefix.frame_limit = 3;
    check(decoder.open(prefix));
    check(decoder.start_background_index());
    progress = wait_for_index(decoder);
    require(progress.state == IndexState::Complete && progress.indexed_packets == 3 &&
                progress.total_packets == 3 && decoder.sample_count() == 6144,
            "worker ignored frame limit");
    check(decoder.open(request));
    check(decoder.start_background_index());
    decoder.close();
    require(decoder.index_progress().state == IndexState::Idle, "worker survived close");
}
void check_seek() {
    constexpr int packets = 8300;
    constexpr uint64_t samples = packets * 2048;
    struct File {
        std::string name = "ac4-seek-" +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                           ".ac4";
        ~File() { std::remove(name.c_str()); }
    } file;
    {
        // More than one index compaction interval. Only packet zero carries
        // the common trim and group gains. The physical order alternates.
        std::ofstream out(file.name, std::ios::binary);
        for (int i = 0; i < packets; ++i) {
            auto bytes = packet(i ? 1 + (i - 1) % 1023 : 0, i % 2 != 0);
            out.write("\xac\x40", 2);
            out.put(char(bytes.size() >> 8));
            out.put(char(bytes.size()));
            out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }
        require(bool(out), "cannot write A-JOC test stream");
    }
    Decoder decoder;
    DecodeRequest request;
    request.path = file.name;
    request.options.target_level = -31;
    check_background(request, packets);
    check(decoder.open(request));
    require(decoder.sample_count() == samples, "wrong raw duration");
    int calls = 0;
    auto status = decoder.seek(samples - 1, [&] { return ++calls == 150; });
    require(status.code() == DEKOPHONY_ERR_CANCELLED && decoder.stats().coded_frames == 1,
            "cancelled seek changed the cursor");
    dekophony::audio::ObjectAudioFrame frame;
    bool eof = false;
    check(decoder.read(frame, eof));
    require(!eof && !frame.pts_samples && frame.metadata, "cancelled seek lost initial frame");
    for (auto target : {samples - 1, samples / 2 + 137, samples - 2050, uint64_t(65536)}) {
        check(decoder.seek(target));
        require(!decoder.stats().samples && decoder.ready(), "seek did not prime the next read");
        check(decoder.read(frame, eof));
        require(!eof && frame.valid() && !frame.pts_samples && frame.metadata &&
                    !frame.metadata->blocks.front().block_offset_samples &&
                    frame.metadata->has_trim && frame.metadata->trim.warp_mode == 2 &&
                    frame.metadata->objects[0].blocks[0].render.qx == 32767 &&
                    frame.metadata->objects[1].blocks[0].render.qx == 0,
                "seek lost inherited group state");
        if (target == samples - 1) require(frame.frame_samples == 1, "wrong final sample");
    }
    check(decoder.seek(samples));
    check(decoder.read(frame, eof));
    require(eof && !decoder.seek(samples + 1).ok(), "invalid EOF seek");
    check(decoder.seek(0));
    check(decoder.read(frame, eof));
    require(!eof && !frame.pts_samples && frame.metadata &&
                frame.metadata->blocks.front().block_offset_samples == 1601,
            "rewind changed the first command");
    request.frame_limit = 3;
    check(decoder.open(request));
    require(decoder.sample_count() == 6144, "frame limit ignored");
    check(decoder.seek(6143));
    check(decoder.read(frame, eof));
    require(!eof && frame.frame_samples == 1, "frame limit trim");
    check(decoder.read(frame, eof));
    require(eof, "read beyond frame limit");
    decoder.close();

    // A corrupt suffix is reported by the worker without poisoning the
    // current cursor. Normal reads before that packet must still succeed.
    {
        std::ofstream out(file.name, std::ios::binary | std::ios::app);
        out.write("\xac\x40\x00\x10", 4);
        require(bool(out), "cannot append truncated test packet");
    }
    request.frame_limit = 0;
    check(decoder.open(request));
    check(decoder.start_background_index());
    auto failure = wait_for_index(decoder);
    require(failure.state == IndexState::Failed && failure.error != DEKOPHONY_OK &&
                failure.indexed_packets > 0 && !decoder.stats().samples,
            "missing background error");
    check(decoder.read(frame, eof));
    require(!eof && frame.valid() && !frame.pts_samples, "worker failure stopped playback");
    check(decoder.seek(2048 + 137));
    check(decoder.read(frame, eof));
    require(!eof && frame.valid() && !frame.pts_samples, "corrupt suffix prevented covered seek");
}
void check_checkpoints() {
    Decoder decoder;
    Decoder::CheckpointPtr point;
    require(!decoder.checkpoint(point).ok(), "checkpoint before open");
    check(decoder.open_stream());
    require(!decoder.restore(point).ok() && !decoder.sample_count() && !decoder.seek(0).ok(),
            "invalid stream operation");
    check(decoder.push_packet(packet(0, false)));
    check(decoder.checkpoint(point));
    require(!decoder.push_packet({}).ok(), "bad packet accepted");
    for (int pass = 0; pass < 2; ++pass) {
        check(decoder.restore(point));
        require(decoder.stats().coded_frames == 1 && !decoder.ready(), "packet cursor");
        check(decoder.push_packet(packet(1, true)));
        check(decoder.finish());
        Decoder::CheckpointPtr tail;
        check(decoder.checkpoint(tail));
        dekophony::audio::ObjectAudioFrame a, b;
        check(decoder.pull(a));
        check(decoder.restore(tail));
        check(decoder.pull(b));
        require(a.pts_samples == b.pts_samples && a.pcm_planar == b.pcm_planar && a.metadata &&
                    b.metadata && b.metadata->objects[0].blocks[0].render.qx == 32767,
                "pending output was lost");
    }
    check(decoder.open_stream());
    require(!decoder.restore(point).ok(), "checkpoint survived reopen");
}
}  // namespace
int main() {
    try {
        check_seek();
        check_checkpoints();
        check_matrix_history();
        check_wet_columns();
        check_object_gains();
        check_object_timing();
        check_headphones();
        check_group_recovery();
        check_shared_subbands();
        check_beds();
        auto a = packet(0, false), b = packet(1, true);
        Levels levels;
        for (auto* data : {&a, &b}) {
            auto toc = parse_toc(*data, levels, -31);
            require(toc.streams.size() == 2 && toc.streams[0].group == 1 && toc.streams[1].group == 0,
                    "presentation order");
            require(std::abs(toc.streams[0].gain - std::pow(10., -13. / 20)) < 1e-14 &&
                        toc.streams[1].gain == 0,
                    "retained group gain");
        }
        Decoder decoder;
        check(decoder.open_stream());
        check(decoder.push_packet(a));
        check(decoder.push_packet(b));
        check(decoder.finish());
        require(!decoder.stats().lfe && decoder.stats().substreams == 2, "unexpected LFE");
        uint64_t pts = 0;
        int events = 0;
        while (decoder.ready()) {
            dekophony::audio::ObjectAudioFrame f;
            check(decoder.pull(f));
            require(f.valid() && f.object_count == 2 && f.pts_samples == pts && f.frame_samples,
                    "split PCM geometry");
            pts += f.frame_samples;
            require(std::all_of(f.pcm_planar.begin(), f.pcm_planar.end(), [](float v) { return v == 0; }),
                    "silent input");
            if (!f.metadata) continue;
            auto& scene = *f.metadata;
            require(scene.has_trim && scene.trim.warp_mode == 2 && scene.trim.global_trim_mode == 1 &&
                        scene.program.b_bed_chan_distribute,
                    "missing inline OAMD or carried trim");
            require(scene.object_count == 2 && !scene.program.lfe_present, "unexpected bed");
            int64_t expected = 1601 + 2048 * (events / 2) + 64 * (events % 2);
            require(int64_t(f.pts_samples) + scene.blocks[0].block_offset_samples == expected,
                    "asynchronous commands");
            auto& left = scene.objects[0].blocks[0].render;
            auto& right = scene.objects[1].blocks[0].render;
            require(!left.not_active && left.qx == 32767, "swapped first object");
            require(events ? (!right.not_active && right.qx == 0) : right.not_active,
                    "second object timing");
            ++events;
        }
        require(pts == 4096 && events == 4, "lost commands");
        Options causal;
        causal.retain_signal_delay = true;
        check(decoder.open_stream(causal));
        check(decoder.push_packet(a));
        check(decoder.push_packet(b));
        check(decoder.finish());
        require(decoder.stats().metadata_origin == 2337 && !decoder.stats().trimmed_samples,
                "causal origin");
        while (decoder.ready()) {
            dekophony::audio::ObjectAudioFrame f;
            check(decoder.pull(f));
            if (f.pts_samples == 0) require(!f.metadata, "early metadata in causal mode");
        }
        require(decoder.stats().samples == 4096 && decoder.stats().updates == 2, "wrong causal tail");
        check(decoder.open_stream());
        require(!decoder.push_packet(packet(0, false, true)).ok(), "duplicate audio index");
        check(decoder.open_stream());
        auto status = decoder.push_packet(packet(0, false, false, true));
        require(status.code() == DEKOPHONY_ERR_NOT_SUPPORTED && !decoder.ready(),
                "channel-based payload accepted");
    } catch (const dekophony::Status& e) {
        std::cerr << e.message() << '\n';
        return 1;
    }
}
