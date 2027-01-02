#include "timeline.h"
#include <iostream>
#include <limits>

using namespace dekophony::ac4::detail;

namespace {
Pipeline programme(int index, int length) {
    Pipeline p;
    p.clock = {index, length};
    p.objects = 1;
    Stream s;
    s.inputs = s.outputs = 1;
    p.paths.emplace_back(s, p.clock);
    return p;
}
void check_clock(int index, int n) {
    auto p = programme(index, n);
    int delay = p.clock.delay();
    int step = (index == 1 || index == 4) ? 25 * n / 24 : n;
    Timeline timeline;
    // The two impulses straddle a packet boundary on the delivery clock.
    auto data = [&](int begin, int size) {
        Planes a(2, Reals(size));
        for (int t = 0; t < size; ++t) {
            int d = begin + t - delay - n;
            a[1][t] = d == -1 ? 1. : d == 0 ? -.75 : 0.;
        }
        return a;
    };
    for (int f = 0; f < 6; ++f) {
        Packet packet;
        packet.pcm = data(f * n, n);
        Event e;
        e.offset = 17;
        e.duration = 2048;
        e.states.resize(1);
        packet.metadata = {{e}};
        ++p.frames;
        timeline.accept(p, std::move(packet));
    }
    timeline.finish(p, data(6 * n, delay));
    std::vector<float> pcm;
    int commands = 0;
    int origin = step == n ? n / 2 + 577 : index == 1 ? 1601 : 1401;
    for (const auto& f : timeline.output) {
        require(f.valid() && f.pts_samples == pcm.size(), "non-contiguous programme");
        pcm.insert(pcm.end(), f.plane(1), f.plane(1) + f.frame_samples);
        if (!f.metadata) continue;
        const auto& timing = f.metadata->blocks.front();
        require(int(f.pts_samples + timing.block_offset_samples) == commands * step + origin + 17,
                "incorrect OAMD clock");
        require(timing.ramp_duration_samples == 2048, "shortened source ramp");
        ++commands;
    }
    require(int(pcm.size()) == 6 * step && commands > 0 && commands * step + origin + 17 >= 6 * step,
            "timeline end");
    if (step == n) {
        require(pcm[n - 1] == 1 && pcm[n] == -.75, "signal delay");
        return;
    }
    // Independent zero-phase Kaiser (beta 12) reference for the two impulses.
    constexpr double expected[] = {.04609314522776438,  -.06955145429579895,  .10692595152336345,
                                   .9677204762256599,   -.749999402012147,    -.04584750480458362,
                                   .041413430877944815, -.031063116053307843, .02000923179760794};
    for (int i = 0; i < 9; ++i)
        require(std::abs(pcm[step - 4 + i] - expected[i]) < 4e-8, "polyphase boundary");
}
void check_restart(int index, int n) {
    auto p = programme(index, n);
    const int64_t cut = p.clock.sample(9 * n) + 73;
    auto decode = [&](int first) {
        p.frames = first;
        Timeline timeline;
        timeline.start = cut;
        timeline.restart(p);
        auto data = [&](int size) {
            Planes a(2, Reals(size));
            for (int i = 0; i < size; ++i) a[1][i] = (p.frames * n + i) % 107 / 128.;
            return a;
        };
        while (p.frames < 12) {
            Packet packet;
            packet.pcm = data(n);
            ++p.frames;
            timeline.accept(p, std::move(packet));
        }
        timeline.finish(p, data(p.trim()));
        std::vector<float> result;
        for (const auto& frame : timeline.output) {
            require(frame.pts_samples == result.size(), "restart sample clock");
            result.insert(result.end(), frame.plane(1), frame.plane(1) + frame.frame_samples);
        }
        require(int64_t(result.size()) == p.clock.sample(12 * n) - cut, "restart length");
        return result;
    };
    auto reference = decode(0);
    require(reference == decode(4), "restart shifted the resampling phase");
}
void check_binaural_clock(int64_t start) {
    using Mode = dekophony::audio::BinauralMode;
    auto p = programme(13, 2048);
    Timeline timeline;
    timeline.start = start;
    for (int i = 0; i < 2; ++i) {
        Packet packet;
        packet.pcm = Planes(2, Reals(2048));
        Event e;
        e.duration = 512;
        e.states.resize(1);
        e.states[0].binaural_mode = i ? Mode::Far : Mode::Near;
        packet.metadata = {{e}};
        if (!i) {
            e.offset = 31;
            e.states[0].binaural_mode = Mode::Off;
            packet.metadata[0].push_back(e);
        }
        ++p.frames;
        timeline.accept(p, std::move(packet));
    }
    timeline.finish(p, Planes(2, Reals(p.clock.delay())));
    using Change = std::pair<int64_t, Mode>;
    std::vector<Change> commands;
    for (auto& frame : timeline.output) {
        if (!frame.metadata) continue;
        auto& scene = *frame.metadata;
        auto mode = scene.objects[0].blocks[0].render.binaural_mode;
        if (mode) commands.emplace_back(frame.pts_samples + scene.blocks[0].block_offset_samples, *mode);
    }
    std::vector<Change> expected{{0, Mode::Near}, {1632, Mode::Off}, {3649, Mode::Far}};
    if (start) expected = {{0, Mode::Off}, {3649 - start, Mode::Far}};
    require(commands == expected, "discrete binaural clock, pre-roll and edit cut");
}
void check_preroll(bool keep_delay, int64_t start) {
    using Mode = dekophony::audio::BinauralMode;
    for (auto mode : {Mode::Mid, Mode::Near}) {
        auto p = programme(13, 2048);
        p.options.retain_signal_delay = keep_delay;
        Stream other;
        other.inputs = other.outputs = 1;
        p.paths.emplace_back(other, p.clock);
        p.objects = 2;
        Timeline timeline;
        timeline.start = start;
        Event a, b;
        a.states.resize(1);
        a.states[0].binaural_mode = mode;
        a.states[0].qx = 31234;
        a.states[0].gain_q = 1024;
        a.distribute = true;
        a.trim.emplace();
        a.duration = 512;
        // The second path interrupts the first ramp. A synthetic starting
        // position would change the interpolated state at this breakpoint.
        b.states.resize(1);
        b.states[0].binaural_mode = Mode::Far;
        b.offset = 31;
        for (int i = 0; i < 2; ++i) {
            Packet packet;
            packet.pcm = Planes(3, Reals(2048));
            if (!i) packet.metadata = {{a}, {b}};
            ++p.frames;
            timeline.accept(p, std::move(packet));
        }
        timeline.finish(p, Planes(3, Reals(p.trim())));
        int64_t origin = (keep_delay ? 2337 : 1601) - start;
        std::vector<int64_t> times;
        for (auto& frame : timeline.output) {
            require(frame.valid(), "invalid pre-roll frame");
            if (!frame.metadata) continue;
            auto& scene = *frame.metadata;
            auto coded = frame.pts_samples + scene.blocks[0].block_offset_samples;
            auto time = int64_t(coded) + frame.object_delay_samples;
            times.push_back(time);
            auto& left = scene.objects[0].blocks[0].render;
            auto& right = scene.objects[1].blocks[0].render;
            if (time == origin)
                require(left.binaural_mode == mode && !right.binaural_mode &&
                            coded == (mode == Mode::Mid ? origin : 0),
                        "initial headphone command time");
            require(!left.not_active && left.qx == 31234 && left.gain_q == 1024 && scene.has_trim &&
                        scene.program.b_bed_chan_distribute && right.not_active == (time == origin),
                    "headphone mode changed ordinary scene or ramp");
        }
        std::vector<int64_t> expected{origin, origin + 31};
        require(times == expected, "pre-roll changed the ordinary command clock");
    }
}
void check_lfe_preroll(int ramp) {
    using Mode = dekophony::audio::BinauralMode;
    for (auto mode : {Mode::Mid, Mode::Near, Mode::Off}) {
        auto p = programme(13, 2048);
        Stream other;
        other.inputs = other.outputs = 2;
        other.lfe = p.lfe = true;
        p.paths.emplace_back(other, p.clock);
        p.objects = 3;
        Event a, b;
        a.duration = b.duration = ramp;
        a.states.resize(1);
        a.states[0].binaural_mode = mode == Mode::Off ? Mode::Far : Mode::Mid;
        b.states.resize(3);
        b.states[0].gain_q = 1024;
        b.states[1].binaural_mode = mode;
        b.states[2].binaural_mode = Mode::Mid;
        Timeline timeline;
        ++p.frames;
        timeline.accept(p, {Planes(4, Reals(2048)), {{a}, {b}}});
        timeline.finish(p, Planes(4, Reals(p.trim())));
        require(timeline.output.size() == 1, "unexpected pre-roll target");
        const auto& frame = timeline.output.front();
        require(frame.valid() && frame.metadata, "missing LFE scene");
        const auto& scene = *frame.metadata;
        auto& block = scene.blocks[0];
        auto state = [&](int i) { return scene.objects[i].blocks[0].render; };
        require(block.block_offset_samples + frame.object_delay_samples == 1601 &&
                    frame.object_delay_samples == (mode == Mode::Mid ? 0 : 1601) &&
                    block.ramp_duration_samples == uint32_t(ramp) && !state(0).binaural_mode &&
                    state(0).gain_q == 1024 && !state(1).not_active && !state(2).not_active &&
                    !state(3).not_active && state(2).binaural_mode == mode &&
                    state(3).binaural_mode == Mode::Mid,
                "first synchronous command changed");
    }
}
void check_short_preroll() {
    using Mode = dekophony::audio::BinauralMode;
    for (int end : {400, 2048}) {
        auto p = programme(10, 512);
        Timeline timeline;
        timeline.end = end;
        Event event;
        event.states.resize(1);
        event.states[0].binaural_mode = Mode::Far;
        for (int j = 0; j < 4; ++j) {
            ++p.frames;
            Packet packet;
            packet.pcm = Planes(2, Reals(512, 1.));
            if (!j) packet.metadata = {{event}};
            timeline.accept(p, std::move(packet));
        }
        timeline.finish(p, Planes(2, Reals(p.trim(), 1.)));
        require(!timeline.output.empty(), "missing short programme");
        auto& frame = timeline.output.front();
        auto& state = frame.metadata->objects[0].blocks[0].render;
        require(state.binaural_mode == Mode::Far && state.not_active == (end == 400) &&
                    !frame.metadata->blocks[0].block_offset_samples &&
                    frame.object_delay_samples == (end == 400 ? 0 : p.origin()),
                "short pre-roll mode or timing");
        int samples = 0;
        for (auto& f : timeline.output) {
            require(f.valid() && f.pts_samples == samples &&
                        std::all_of(f.pcm_planar.begin(), f.pcm_planar.end(), [](float v) { return v == 1; }),
                    "short packet continuity");
            samples += f.frame_samples;
        }
        require(samples == end, "short programme length");
    }
}
void check_nonfinite() {
    auto p = programme(13, 2048);
    p.options.retain_signal_delay = true;
    Timeline timeline;
    Packet packet;
    packet.pcm = Planes(2, Reals(2048));
    packet.pcm[1].back() = std::numeric_limits<double>::infinity();
    packet.metadata.resize(1);
    ++p.frames;
    try {
        timeline.accept(p, std::move(packet));
    } catch (const dekophony::Status& s) {
        require(s.message() == "non-finite object sample" && timeline.output.empty(),
                "published a non-finite object frame");
        return;
    }
    require(false, "accepted a non-finite object sample");
}
void check_edit() {
    auto p = programme(13, 2048);
    Timeline timeline;
    timeline.start = 3649 + 128;
    timeline.end = timeline.start + 700;
    for (int i = 0; i < 3; ++i) {
        Packet packet;
        packet.pcm = Planes(2, Reals(2048));
        Event e;
        e.states.resize(1);
        e.states.front().qx = i ? 32000 : 0;
        e.duration = 512;
        packet.metadata = {{e}};
        ++p.frames;
        timeline.accept(p, std::move(packet));
    }
    timeline.finish(p, Planes(2, Reals(p.clock.delay())));
    require(timeline.output.size() >= 2, "lost cropped ramp");
    auto& first = timeline.output[0];
    auto& next = timeline.output[1];
    require(first.pts_samples == 0 && first.metadata &&
                first.metadata->objects[0].blocks[0].render.qx == 8000,
            "missing inherited position");
    require(next.metadata && next.metadata->objects[0].blocks[0].render.qx == 32000 &&
                next.metadata->blocks[0].ramp_duration_samples + next.pts_samples +
                        next.metadata->blocks[0].block_offset_samples ==
                    384,
            "incorrect remaining ramp duration");
    auto& last = timeline.output.back();
    require(last.pts_samples + last.frame_samples == 700, "incorrect edit length");
}
}  // namespace
int main() {
    try {
        constexpr int sizes[] = {1920, 1920, 2048, 1536, 1536, 960, 960,
                                 1024, 768,  768,  512,  384,  384, 2048};
        for (int rate = 0; rate < 14; ++rate) {
            check_clock(rate, sizes[rate]);
            check_restart(rate, sizes[rate]);
        }
        check_edit();
        check_binaural_clock(0);
        check_binaural_clock(2048);
        check_preroll(false, 0);
        check_preroll(true, 123);
        check_lfe_preroll(0);
        check_lfe_preroll(512);
        check_short_preroll();
        check_nonfinite();
    } catch (const dekophony::Status& e) {
        std::cerr << e.message() << '\n';
        return 1;
    }
}
