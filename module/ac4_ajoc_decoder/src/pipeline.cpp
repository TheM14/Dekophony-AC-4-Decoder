#include "pipeline.h"
#include <numeric>

namespace dekophony::ac4::detail {
namespace {
int bandwidth(Bandwidth mode, int rate) {
    if (mode == Bandwidth::Full) return 64;
    bool extended = mode == Bandwidth::Extended;
    if (rate == 13) return extended ? 53 : 48;
    if (rate == 2 || rate == 7 || rate == 10) return extended ? 50 : 45;
    return extended ? 55 : 50;
}
void join(Planes& dest, Planes part, bool lfe) {
    if (lfe) {
        for (size_t t = 0; t < dest.front().size(); ++t) dest[0][t] += part[0][t];
    }
    for (size_t i = lfe; i < part.size(); ++i) dest.push_back(std::move(part[i]));
}
}  // namespace
Path::Path(const Stream& s, Clock clock)
    : group(s.group),
      slot(s.slot),
      inputs(s.inputs),
      outputs(s.outputs),
      fixed(s.fixed),
      lfe(s.lfe),
      cores(inputs + lfe),
      generators(inputs + lfe),
      past(inputs + lfe, Subbands(clock.history())),
      queue(clock.controls()),
      synthesis(outputs + lfe) {}

Planes Path::process(const Options& options, Clock clock, const CoreFrame* core, Control control,
                     int next, SubbandBuffers& buffers) {
    int width = std::max(inputs, next) + lfe;
    cores.resize(width);
    generators.resize(width);
    if (int(past.size()) < width) past.resize(width, Subbands(clock.history()));
    Ints take(width);
    std::iota(take.begin(), take.end(), 0);
    if (next != inputs) {
        // Scatter new analysis into the previous physical order so that the
        // delayed interval is consumed with the old matrices, including retired columns.
        for (int i = 0; i < width - lfe; ++i) {
            int dest = i < next ? input_index(i, next) : i;
            take[dest + lfe] = (i < inputs ? input_index(i, inputs) : i) + lfe;
        }
    }
    auto& q = buffers.analysis;
    if (int(q.size()) < width) q.resize(width);
    for (int i = 0; i < width; ++i) {
        int source = take[i];
        auto* ch = core && i < next + lfe ? &core->channels[i] : nullptr;
        int cross = ch && core->extension && i >= int(lfe) ? control.spx.channels[i - lfe].grid->x : 64;
        auto& row = q[source];
        row.resize(clock.history() + clock.slots());
        std::copy(past[source].begin(), past[source].end(), row.begin());
        cores[source].process(clock, ch, options.adaptive ? cross : 64, options.adaptive && lfe && !i,
                              options.model, std::span(row).subspan(clock.history()), buffers.transforms);
    }
    queue.push_back(std::move(control));
    auto ready = std::move(queue.front());
    queue.pop_front();
    bool valid = ready.matrix.inputs != 0;
    const bool active = !ready.spx.channels.empty();
    if (valid) {
        if (mode && *mode != active) rebuilder = {};
        mode = active;
        compand(q, lfe, ready.spx, options.model);
    }
    for (int i = 0; i < width; ++i) {
        past[i].assign(q[i].end() - clock.history(), q[i].end());
        if (valid && options.apply_aspx && i >= int(lfe)) {
            auto* env = active && i < ready.matrix.inputs + lfe ? &ready.spx.channels[i - lfe] : nullptr;
            generators[i].extend(q[i], env, ready.spx.config, clock, options.model, options.preflatten,
                                 buffers.spx);
        }
    }
    if (next != inputs) {
        auto old = std::move(cores);
        auto histories = std::move(past);
        auto spx_states = std::move(generators);
        cores.resize(next + lfe);
        past.resize(next + lfe);
        generators.resize(width);
        for (int i = 0; i < width; ++i) {
            generators[i] = std::move(spx_states[take[i]]);
            if (i >= next + lfe) continue;
            cores[i] = std::move(old[take[i]]);
            past[i] = std::move(histories[take[i]]);
        }
        inputs = next;
    }
    if (valid)
        rebuilder.render(q, ready.matrix, clock.slots(), lfe, fixed,
                         bandwidth(options.bandwidth, clock.index), options.model, options.inclusive_ramps,
                         buffers.objects);
    Subbands silence(valid ? 0 : clock.slots());
    Planes pcm;
    pcm.reserve(outputs + lfe);
    for (int i = 0; i < outputs + lfe; ++i)
        pcm.push_back(synthesis[i].process(valid ? buffers.objects[i] : silence, ready.gain));
    return pcm;
}
Packet Pipeline::decode(Bytes payload) {
    auto info = parse_toc(payload, levels, options.target_level);
    if (!frames) {
        clock = info.clock;
        for (auto& s : info.streams) {
            paths.emplace_back(s, clock);
            lfe |= s.lfe;
            objects += s.outputs;
        }
    }
    require(clock.index == info.clock.index && paths.size() == info.streams.size(),
            "A-JOC geometry changed");
    dialnorm = info.dialnorm;
    Packet packet;
    packet.pcm.emplace_back(clock.length);
    for (size_t i = 0; i < paths.size(); ++i) {
        auto& path = paths[i];
        auto& s = info.streams[i];
        require(path.group == s.group && path.slot == s.slot && path.outputs == s.outputs &&
                    path.lfe == s.lfe && path.fixed == s.fixed,
                "A-JOC layout changed");
        if (s.inputs != path.inputs) {
            require(
                options.adaptive && s.iframe && clock.index == 13 && s.lfe && !s.fixed && s.outputs > 17,
                "unsupported A-JOC input change");
            path.matrices = {};
        }
        auto b = audio_bits(s.audio);
        auto core = decode_core(b, info, s, path.config);
        Control control;
        control.spx = path.spx.parse(b, core, clock, s, options.model);
        control.gain = s.gain;
        packet.metadata.push_back(path.oamd.parse(b, s, info.alternative, path.matrices, control.matrix));
        bool skip = options.skip_first_frame && !frames;
        auto pcm = path.process(options, clock, skip ? nullptr : &core,
                                skip ? Control{} : std::move(control), s.inputs, buffers);
        join(packet.pcm, std::move(pcm), s.lfe);
    }
    ++frames;
    return packet;
}
Planes Pipeline::drain() {
    Planes tail(objects + 1);
    if (!trim()) return tail;
    for (int offset = 0; offset < clock.delay(); offset += clock.length) {
        Planes pcm(1, Reals(clock.length));
        for (auto& path : paths)
            join(pcm, path.process(options, clock, nullptr, {}, path.inputs, buffers), path.lfe);
        int count = std::min(clock.length, clock.delay() - offset);
        for (int i = 0; i <= objects; ++i)
            tail[i].insert(tail[i].end(), pcm[i].begin(), pcm[i].begin() + count);
    }
    return tail;
}
}  // namespace dekophony::ac4::detail
