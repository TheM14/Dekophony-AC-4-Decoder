#include "timeline.h"
#include "core/kaiser.h"
#include "foundation/bed_channels.h"
#include <numbers>

namespace dekophony::ac4::detail {
namespace {
using namespace dekophony::audio;

// Centre the 25:24 polyphase filter on the programme, not on packet edges.
// The finite signal is zero outside the compensated internal sample range.
double resample(const Reals& x, int64_t base, int64_t t) {
    static const auto kernel = []() {
        std::array<double, 501> h{};
        double sum = 0;
        for (int i = -250; i <= 250; ++i) {
            double u = std::numbers::pi * i / 25.;
            double w = window_i0(12 * std::sqrt(1 - i * i / 62500.));
            h[250 + i] = w * (i ? std::sin(u) / u : 1);
            sum += h[250 + i];
        }
        for (auto& value : h) value *= 25 / sum;
        return h;
    }();
    int64_t phase = 24 * t - 25 * base, center = phase / 25;
    double value = 0;
    for (auto j = std::max<int64_t>(0, center - 10); j <= center + 10 && j < int64_t(x.size()); ++j) {
        int tap = int(phase - 25 * j);
        if (std::abs(tap) <= 250) value += x[j] * kernel[250 + tap];
    }
    return value;
}
ObjectRenderState interpolate(const ObjectRenderState& a, const ObjectRenderState& b, double f) {
    auto out = b;
    auto mix = [&](int x, int y) { return int(std::lround(std::lerp(double(x), double(y), f))); };
    out.qx = mix(a.qx, b.qx);
    out.qy = mix(a.qy, b.qy);
    out.qz = mix(a.qz, b.qz);
    out.gain_q = mix(a.gain_q, b.gain_q);
    out.priority_q = mix(a.priority_q, b.priority_q);
    for (int j = 0; j < 3; ++j) out.size_q[j] = uint16_t(mix(a.size_q[j], b.size_q[j]));
    out.divergence_q = uint16_t(mix(a.divergence_q, b.divergence_q));
    return out;
}
// The shared renderers and ADM writer resolve a fixed bed in channel-mask
// order. Keep mixed groups, repeated labels and explicit permutations in
// their original PCM slots by using stationary objects in those cases.
bool fixed_bed(const Pipeline& decoder) {
    int previous = -1;
    for (const auto& path : decoder.paths) {
        if (int(path.upmix_bed.size()) != path.outputs) return false;
        for (auto label : path.upmix_bed) {
            if (int(label) <= previous) return false;
            previous = int(label);
        }
    }
    return true;
}
void set_position(ObjectRenderState& render, BedChannel label) {
    const auto& xyz = bed::spec_of(label)->xyz;
    render.qx = int(std::lround(32767 * (1 + xyz[0]) / 2));
    render.qy = int(std::lround(32767 * (1 - xyz[1]) / 2));
    render.qz = int(std::lround(32767 * xyz[2]));
    render.enable_elevation = render.qz != 0;
}
}  // namespace

Event Motion::at(int64_t sample) const {
    if (from.states.empty() || to.duration == 0 || sample >= time + to.duration) return to;
    double f = double(sample - time) / to.duration;
    Event result = to;
    for (size_t j = 0; j < to.states.size(); ++j)
        result.states[j] = interpolate(from.states[j], to.states[j], f);
    return result;
}
void Timeline::restart(const Pipeline& decoder) {
    // Keep the absolute filter and resampling clocks. Only the delivered
    // timeline is rebased at the requested presentation sample.
    next_frame_ = decoder.frames;
    received_ = next_frame_ * decoder.clock.length;
    base_ = std::max<int64_t>(0, received_ - decoder.trim());
}
void Timeline::accept(const Pipeline& decoder, Packet packet) {
    const auto clock = decoder.clock;
    if (start + delivered_ >= end) return;
    if (tracks_.empty()) tracks_.resize(decoder.paths.size());
    auto origin = clock.sample((decoder.frames - 1) * clock.length + decoder.origin());
    for (size_t i = 0; i < packet.metadata.size(); ++i)
        for (auto& event : packet.metadata[i]) {
            // The intra-frame offset and ramp are already on the delivery grid.
            int64_t time = origin + event.offset;
            // A mode at programme zero also covers transform pre-roll. Do
            // not insert another spatial target or start a gain ramp here.
            if (decoder.frames == 1 && !event.offset && start < time) {
                bool initial = std::any_of(event.states.begin(), event.states.end(), [](const auto& s) {
                    return s.binaural_mode && s.binaural_mode != BinauralMode::Mid;
                });
                if (initial) {
                    auto& modes = preroll_modes_[i];
                    modes.clear();
                    for (const auto& state : event.states) modes.push_back(state.binaural_mode);
                }
            }
            commands_[time].push_back({i, std::move(event)});
        }
    append(decoder, packet.pcm, false);
}
void Timeline::finish(const Pipeline& decoder, Planes tail) {
    if (start + delivered_ < end) append(decoder, tail, true);
    require(delivered_ > 0, "presentation contains only pre-roll");
}

void Timeline::append(const Pipeline& decoder, const Planes& data, bool last) {
    auto clock = decoder.clock;
    const int64_t n = clock.length;
    const bool convert = clock.index == 1 || clock.index == 4;
    pcm_.resize(data.size());
    auto skip = std::clamp<int64_t>(decoder.trim() - received_, 0, int64_t(data[0].size()));
    for (size_t j = 0; j < data.size(); ++j)
        pcm_[j].insert(pcm_[j].end(), data[j].begin() + skip, data[j].end());
    received_ += data[0].size();
    int64_t available = received_ - decoder.trim();
    while (next_frame_ < decoder.frames) {
        auto next = next_frame_ + 1;
        if (!preroll_modes_.empty()) {
            // A frame carrying the initial mode must reach its first spatial
            // target. Short packets and retained signal delay can cross it.
            const auto origin = commands_.begin()->first;
            while (next < decoder.frames && clock.sample(next * n) <= origin &&
                   clock.sample(next * n) < end)
                ++next;
            if (!last && clock.sample(next * n) <= origin && clock.sample(next * n) < end) break;
        }
        int64_t stop = next * n;
        if (stop + (convert && !last ? 10 : 0) > available) break;
        auto right = std::min(end, clock.sample(stop));
        if (right > start + delivered_) emit(decoder, right);
        auto erase = std::max<int64_t>(0, stop - (convert ? 10 : 0) - base_);
        for (auto& plane : pcm_) plane.erase(plane.begin(), plane.begin() + erase);
        base_ += erase;
        next_frame_ = next;
        // Consume pre-roll state without retaining the hidden programme.
        while (!commands_.empty() && commands_.begin()->first < std::min(start, clock.sample(stop))) {
            auto it = commands_.begin();
            for (auto& change : it->second) {
                auto& track = tracks_[change.path];
                track = {it->first, track.at(it->first), std::move(change.event)};
            }
            commands_.erase(it);
        }
    }
}

Scene Timeline::scene(const Pipeline& decoder, int64_t tick, int duration) {
    Scene s;
    s.object_count = decoder.objects + decoder.lfe;
    s.objects.resize(s.object_count);
    delivered_modes_.resize(s.object_count);
    s.block_count = 1;
    s.ramp_duration_samples = duration;
    s.blocks.push_back({0, uint32_t(duration)});
    auto& program = s.program;
    program.content_bed = fixed_bed(decoder);
    program.dynamic_object_only = program.content_dynamic = !program.content_bed;
    if (program.content_dynamic) program.num_dynamic_objects = decoder.objects;
    program.lfe_present = decoder.lfe;
    if (decoder.lfe) {
        program.num_bed_objects = 1;
        program.bed_labels = {BedChannel::kLfe};
        s.objects[0].kind = ObjectKind::kBed;
    }
    if (program.content_bed) {
        for (const auto& path : decoder.paths)
            program.bed_labels.insert(program.bed_labels.end(), path.upmix_bed.begin(),
                                      path.upmix_bed.end());
        program.num_bed_objects = s.object_count;
        program.bed_mask = bed::channel_mask(program);
        for (auto& object : s.objects) object.kind = ObjectKind::kBed;
    }
    int first = decoder.lfe;
    bool have_lfe = false;
    for (size_t i = 0; i < tracks_.size(); ++i) {
        auto& path = decoder.paths[i];
        auto ev = tracks_[i].at(tick);
        if (ev.states.empty()) {
            ev.states.resize(path.outputs + path.lfe);
            auto modes = preroll_modes_.find(i);
            for (size_t j = 0; j < ev.states.size(); ++j) {
                // The shared speaker renderer passes LFE at unity until
                // the first spatial target. Preserve that pre-roll feed.
                if (!preroll_modes_.empty() && path.lfe && !j) continue;
                auto& x = ev.states[j];
                x.not_active = true;
                x.gain_q = 0;
                if (modes != preroll_modes_.end() && modes->second[j] != BinauralMode::Mid)
                    x.binaural_mode = modes->second[j];
            }
        }
        program.b_bed_chan_distribute |= ev.distribute;
        if (ev.trim && !s.has_trim) {
            s.trim = *ev.trim;
            s.trim.object_count = s.object_count;
            s.has_trim = true;
            std::fill_n(s.trim.disable_per_object, kMaxSlots, false);
        }
        for (int j = 0; j < path.outputs + path.lfe; ++j) {
            bool lfe = path.lfe && !j;
            if (lfe && have_lfe) continue;
            int index = lfe ? 0 : first++;
            have_lfe |= lfe;
            s.objects[index].blocks.push_back({ev.states[j]});
            if (!lfe && !program.content_bed && j - path.lfe < int(path.upmix_bed.size()))
                set_position(s.objects[index].blocks.back().render, path.upmix_bed[j - path.lfe]);
            // Changes are discrete at the command time, even when this scene
            // describes a later ramp endpoint. Resolve holds after edit cuts.
            auto& mode = s.objects[index].blocks.back().render.binaural_mode;
            if (mode == delivered_modes_[index])
                mode.reset();
            else if (mode)
                delivered_modes_[index] = mode;
            if (ev.trim && index < kMaxSlots && j < kMaxSlots)
                s.trim.disable_per_object[index] = ev.trim->disable_per_object[j];
        }
    }
    return s;
}
void Timeline::emit(const Pipeline& decoder, int64_t until) {
    int64_t pos = start + delivered_;
    bool convert = decoder.clock.index == 1 || decoder.clock.index == 4;
    std::vector<std::pair<int64_t, Scene>> updates;
    const bool initial = !preroll_modes_.empty();
    if (initial && commands_.begin()->first >= until) {
        // The whole presentation ends in pre-roll. Send modes only.
        updates.emplace_back(pos, scene(decoder, pos, 0));
    }
    preroll_modes_.clear();
    // Each path has its own clock. Split crossing ramps at the union of
    // their breakpoints so the single BlockTiming in Scene applies to all.
    bool inherited = !delivered_ && std::any_of(tracks_.begin(), tracks_.end(),
                                                [](const auto& t) { return !t.to.states.empty(); });
    if (!delivered_ && start && (!commands_.empty() && commands_.begin()->first < start))
        inherited = true;
    if (inherited) commands_.try_emplace(start);
    while (!commands_.empty() && commands_.begin()->first < until) {
        auto it = commands_.begin();
        auto time = it->first;
        bool synchronous = it->second.size() == tracks_.size();
        int ramp = it->second.empty() ? 0 : it->second.front().event.duration;
        for (size_t i = 0; synchronous && i < tracks_.size(); ++i)
            synchronous = it->second[i].path == i && it->second[i].event.duration == ramp;
        for (auto& change : it->second) {
            auto& track = tracks_[change.path];
            track = {time, track.at(time), std::move(change.event)};
        }
        commands_.erase(it);
        if (time < start) continue;
        // When all paths agree, transmit their original endpoint and duration.
        // Consumers interrupt a ramp at the next command. Shortening it here
        // would change the slope, especially for the shorter frame families.
        if (synchronous && !(inherited && time == start)) {
            updates.emplace_back(time, scene(decoder, time + ramp, ramp));
            continue;
        }
        int64_t finish = INT64_MAX;
        for (auto& t : tracks_)
            if (t.time + t.to.duration > time && (!t.from.states.empty() || t.time == time))
                finish = std::min(finish, t.time + t.to.duration);
        if (finish == INT64_MAX) finish = time;
        if (!commands_.empty()) finish = std::min(finish, commands_.begin()->first);
        if (inherited && time == start) {
            // Initialise at the cut. A subsequent point completes a clipped ramp.
            bool crossing = std::any_of(tracks_.begin(), tracks_.end(), [&](auto& t) {
                return !t.from.states.empty() && time < t.time + t.to.duration;
            });
            if (crossing) commands_.try_emplace(time + 1);
            updates.emplace_back(time, scene(decoder, time, 0));
            continue;
        }
        for (auto& t : tracks_)
            if (!t.from.states.empty() && finish < t.time + t.to.duration && finish > time) {
                commands_.try_emplace(finish);
                break;
            }
        updates.emplace_back(time, scene(decoder, finish, int(finish - time)));
    }
    // Older master consumers read only block zero. Give each command its
    // own contiguous slice, with the exact offset inside that PCM slice.
    size_t index = 0;
    do {
        int64_t right = until;
        if (index + 1 < updates.size()) {
            auto a = updates[index].first, b = updates[index + 1].first;
            right = a + (b - a + 1) / 2;
        }
        ObjectAudioFrame frame;
        frame.pts_samples = delivered_;
        frame.frame_samples = uint32_t(right - pos);
        frame.object_count = decoder.objects;
        if (index < updates.size()) {
            auto& [time, s] = updates[index++];
            // In the shared frame contract a command coded at zero sets
            // headphone modes immediately. Spatial targets use the delay.
            if (initial && !delivered_)
                frame.object_delay_samples = uint32_t(time - pos);
            else
                s.blocks[0].block_offset_samples = uint32_t(time - pos);
            frame.metadata = std::move(s);
        }
        frame.pcm_planar.resize(pcm_.size() * frame.frame_samples);
        auto* dst = frame.pcm_planar.data();
        for (const auto& plane : pcm_) {
            if (convert) {
                for (int64_t t = pos; t < right; ++t) *dst++ = float(resample(plane, base_, t));
            } else {
                const auto* src = plane.data() + (pos - base_);
                dst = std::transform(src, src + frame.frame_samples, dst,
                                     [](double x) { return float(x); });
            }
        }
        // Validate after narrowing, keeping the conversion and finite check
        // independent so both can run over contiguous lanes.
        bool finite = true;
        for (float sample : frame.pcm_planar) finite &= std::isfinite(sample);
        require(finite, "non-finite object sample");
        output.push_back(std::move(frame));
        delivered_ += right - pos;
        pos = right;
    } while (pos < until);
}
}  // namespace dekophony::ac4::detail
