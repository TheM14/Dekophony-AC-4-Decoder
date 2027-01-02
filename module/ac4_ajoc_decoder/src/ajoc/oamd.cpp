#include "oamd.h"

namespace dekophony::ac4::detail {
namespace {
// bed_render_info precedes headphone in the common extension. Follow the
// variable-length downmix fields even though object PCM bypasses this mix.
void skip_bed_render_info(Bits& b) {
    if (!b.get()) return;
    if (b.get()) {
        b.skip(6);
        if (b.get()) b.skip(6);
        if (b.get()) b.skip(5);
        b.skip(2);
    }
    if (!b.get()) return;
    if (b.get()) b.skip(3);
    if (b.get()) b.skip(3);
    bool front_or_back = false;
    for (int layer = 0; layer < 3; ++layer) {
        if (!b.get()) continue;
        front_or_back |= layer != 0;
        if (b.get()) {
            if (!b.get()) b.skip(1);
            b.skip(3);
        }
        if (b.get()) b.skip(4);
    }
    if (front_or_back && b.get()) b.skip(3);
}
}  // namespace

OamdCommon read_common(Bits& b) {
    using audio::TrimConfigKind;
    OamdCommon state;
    state.forced_mode = audio::BinauralMode::Mid;
    if (!b.get()) b.skip(5);
    state.distribute = b.get() != 0;
    if (!b.get()) return state;
    int bytes = 1 + b.ext(1);
    size_t end = b.pos() + 8u * bytes;
    if (b.get()) {
        auto& trim = state.trim.emplace();
        trim.warp_mode = b.get(2);
        b.skip(2);
        trim.global_trim_mode = b.get(2);
        if (trim.global_trim_mode == 2)
            for (auto& cfg : trim.configs) {
                if (b.get()) {
                    cfg.kind = TrimConfigKind::kDefault;
                    continue;
                }
                if (b.get()) {
                    cfg.kind = TrimConfigKind::kDisabled;
                    continue;
                }
                cfg.kind = TrimConfigKind::kExplicit;
                cfg.presence = uint8_t(b.get(5));
                constexpr double db[] = {6,  3,    1.5, .75,   -.75, -1.5,  -3,  -4.5,
                                         -6, -7.5, -9,  -10.5, -12,  -13.5, -15, -36};
                if (cfg.presence & 1) cfg.centre = db[b.get(4)];
                // Surround and height reserve codes 0..3. They never signal boost.
                auto reduction = [&] {
                    int code = b.get(4);
                    return code >= 4 ? db[code] : 0.;
                };
                if (cfg.presence & 2) cfg.surround = reduction();
                if (cfg.presence & 4) cfg.height = reduction();
                auto balance = [&] {
                    int sign = b.get() ? 1 : -1;
                    return sign * (b.get(4) + 1) / 16.;
                };
                if (cfg.presence & 8) cfg.balance_overhead = balance();
                if (cfg.presence & 16) cfg.balance_listener = balance();
            }
    }
    if (b.pos() < end) skip_bed_render_info(b);
    if (b.pos() < end && b.get()) {
        // Table 120a uses three bits. 3 selects manual control here, but
        // the two-bit per-object field in Table 121 uses 3 for Mid.
        int operation = b.get(3);
        require(operation < 4, "reserved AC-4 headphone operation", DEKOPHONY_ERR_NOT_SUPPORTED);
        if (operation == 3)
            state.forced_mode.reset();
        else
            state.forced_mode = static_cast<audio::BinauralMode>(operation);
        if (operation == 1 || operation == 2) b.skip(1);
    }
    b.finish(end);
    return state;
}
namespace {
using namespace dekophony::audio;
int q15(double x) {
    return int(std::lround(32767 * std::clamp(x, -1., 1.)));
}
std::vector<Oamd::Timing> read_timing(Bits& b) {
    int offset = !b.get() ? 0 : b.get() ? b.get(5) : !b.get() ? 16 : b.get() ? 24 : 8;
    std::vector<Oamd::Timing> result(b.get(3));
    constexpr int ramps[] = {32,   64,   128,  256,  320,  480,  1000, 1001,
                             1024, 1600, 1601, 1602, 1920, 2000, 2002, 2048};
    for (auto& x : result) {
        x.offset = offset + 32 * b.get(6);
        int code = b.get(2);
        x.ramp = code == 3 ? (b.get() ? ramps[b.get(4)] : b.get(11)) : code == 2 ? 1536 : code * 512;
    }
    return result;
}

void properties(Bits& b, ObjectRenderState& r) {
    int mask = b.get() ? 0 : b.get(4);
    r.size_mode = 0;
    std::fill_n(r.size_q, 3, uint16_t(0));
    if (mask & 1) {
        r.size_mode = uint8_t(1 + b.get());
        for (int i = 0; i < 3; ++i)
            r.size_q[i] = i && r.size_mode == 1 ? r.size_q[0] : uint16_t(q15(b.get(5) / 31.));
    }
    if (mask & 2) b.skip(5);
    if ((mask & 4) && !b.get()) b.skip(4);
    if (mask & 8) {
        constexpr double divergence[] = {
            0,       0,       .004026, .00716,  .012731, .020173, .028485, .04021,  .050582, .063601,
            .079914, .100299, .125666, .140532, .157027, .175282, .195417, .217536, .241718, .268002,
            .296377, .326766, .359017, .392895, .428081, .464184, .500755, .537316, .573389, .608529,
            .642346, .674524, .704833, .733123, .75932,  .783416, .805451, .825506, .843686, .860112,
            .874914, .888222, .900168, .910875, .920461, .929035, .936698, .943544, .949656, .955112,
            .95998,  .964322, .968195, .974729, .979923, .98405,  .98733,  .989935, .992874, .994955,
            .996817, .99821,  .998993, 1};
        constexpr int quick[] = {26, 29, 32, 63};
        int mode = b.get(2);
        if (mode != 1) r.divergence_q = uint16_t(q15(divergence[mode ? b.get(6) : quick[b.get(2)]]));
    } else
        r.divergence_q = 0;
}
bool block(Bits& b, Oamd::Object& obj, int previous_gain, bool independent, bool dynamic) {
    auto& r = obj.render;
    auto mode = r.binaural_mode;
    if (independent) mode = BinauralMode::Mid;
    bool inactive = b.get() != 0;
    if (inactive)
        obj.gain = obj.priority = 0;
    else if (independent || !b.get()) {
        obj.gain = 4096;
        obj.priority = 32767;
        if (!b.get()) {
            int md = !b.get() ? 0 : b.get() ? 3 : 2;
            if (md != 3) {
                if (!b.get()) {
                    int index = b.get(6);
                    double db = index < 15 ? 15 - index : 14 - index;
                    obj.gain = int(std::lround(4096 * std::pow(10., db / 20)));
                } else
                    obj.gain = b.get() ? previous_gain : 0;
            }
            if (md) obj.priority = q15(b.get(5) / 31.);
        }
    }
    bool delta = false;
    if (inactive || !dynamic) {
        r = {};
        r.enable_elevation = false;
        obj.x = obj.y = 31;
        obj.z = 0;
    } else if (independent || !b.get()) {
        int fields = independent || !b.get() ? 7 : b.get(3);
        if (fields & 1) {
            delta = !independent && b.get();
            if (delta) {
                auto diff = [&]() {
                    int v = b.get(3);
                    return v < 4 ? v : v - 8;
                };
                obj.x += diff();
                obj.y += diff();
                obj.z += diff();
            } else {
                obj.x = std::min(62, b.get(6));
                obj.y = std::min(62, b.get(6));
                int sign = b.get() ? 1 : -1;
                obj.z = sign * b.get(4);
            }
        }
        if (fields & 2) {
            int flags = b.get() ? 0 : b.get(3);
            r.zone_idx = uint8_t(flags & 1 ? b.get(3) : 0);
            r.enable_elevation = !(flags & 2);
            r.snap = (flags & 4) != 0;
        }
        if (fields & 4) properties(b, r);
    }
    r.not_active = inactive;
    r.gain_q = obj.gain;
    r.priority_q = obj.priority;
    int ext[3]{};
    bool disable = false;
    if (b.get()) {
        int bytes = b.get(4) + 1;
        size_t end = b.pos() + 8 * bytes;
        disable = b.get() != 0;
        if (!inactive && dynamic && b.get()) {
            int mask = b.get(3);
            constexpr int refine[] = {1, 2, -1, -2};
            for (int i = 0; i < 3; ++i)
                if (mask & (1 << i)) ext[i] = refine[b.get(2)];
        }
        if (b.get()) {
            mode = static_cast<BinauralMode>(b.get(2));
            b.skip(1);
        }
        b.finish(end);
    }
    r.binaural_mode = mode;
    r.qx = q15(std::max(0, 5 * obj.x + ext[0]) / 310.);
    r.qy = q15(std::max(0, 5 * obj.y + ext[1]) / 310.);
    r.qz = q15((5 * obj.z + ext[2]) / 75.);
    if (delta) {
        obj.x = std::clamp(obj.x, 0, 62);
        obj.y = std::clamp(obj.y, 0, 62);
        obj.z = std::clamp(obj.z, -15, 15);
    }
    return disable;
}

void alternatives(Bits& b, int count, int fixed) {
    b.skip(1);
    b.ext(2);
    for (int sets = b.ext(2); sets; --sets) {
        if (!b.get()) {
            int points = b.get() ? 1 : count;
            for (int j = 0; j < points; ++j) {
                if (b.get()) b.skip(6);
                if (j >= fixed && b.get()) b.skip(17);
            }
        }
        if (b.get()) b.skip(8u * (1 + b.var(2)));
    }
}
}  // namespace

std::vector<Event> Oamd::parse(Bits& b, const Stream& s, bool alternative, MatrixParser& matrices,
                               Mixing& mixing, bool expand) {
    if (s.common) common = *s.common;
    if (!s.metadata.empty()) {
        Bits header(s.metadata);
        if (header.get()) common = read_common(header);
        if (header.get()) timing = read_timing(header);
    }
    // A present timing table may have zero updates on a dependent frame.
    const auto* shared = timing ? &*timing : nullptr;
    const auto* down = shared;
    std::vector<Timing> local;
    if (!s.fixed) {
        if (b.get()) {
            local = read_timing(b);
            down = &local;
        }
        require(down && (!s.iframe || !down->empty()), "missing downmix timing");
        int fixed = int(s.downmix_bed.size()) + s.lfe;
        for (int j = 0; j < s.inputs + s.lfe; ++j) {
            Object unused;
            for (size_t i = 0; i < down->size(); ++i)
                block(b, unused, 0, !i && s.iframe, j >= fixed);
        }
        if (alternative) alternatives(b, s.inputs + s.lfe, fixed);
        if (b.get()) b.skip(8u * (b.var(3) + 1));
    }
    auto compact = [&] {
        mixing = matrices.parse(b, s.inputs, s.outputs, expand);
        return upmix(b, s, alternative, down);
    };
    if (!MatrixParser::has_disabled(b)) return compact();

    // Some encoders omit disabled columns even in dense matrices. Section
    // 6.2.5.3 instead codes all columns. Prefer the compact syntax and only
    // retry from the original predictors if the complete suffix fails.
    auto cursor = b;
    auto parser = matrices;
    auto state = *this;
    try {
        return compact();
    } catch (const Status& error) {
        try {
            auto matrix = parser.parse(cursor, s.inputs, s.outputs, expand, MatrixParser::WetColumns::All);
            auto events = state.upmix(cursor, s, alternative, down);
            require(cursor.left() < 8, "unexpected data after A-JOC upmix");
            b = cursor;
            matrices = std::move(parser);
            mixing = std::move(matrix);
            *this = std::move(state);
            return events;
        } catch (const Status&) {
            throw error;
        }
    }
}

std::vector<Event> Oamd::upmix(Bits& b, const Stream& s, bool alternative,
                               const std::vector<Timing>* down) {
    bool cfg = b.get() != 0, keep = b.get() != 0;
    if (s.iframe || cfg) dialogue = 0;
    if (cfg) {
        b.skip(2);
        for (int j = 0; j < s.outputs; ++j) dialogue += b.get();
    }
    if (!keep)
        for (int i = 0; i < dialogue * s.inputs; ++i)
            if (b.get() && b.get(3) != 7) b.skip(1);
    std::vector<Timing> local;
    const auto* shared = timing ? &*timing : nullptr;
    const auto* up = shared;
    if (b.get()) {
        local = read_timing(b);
        up = &local;
    } else if (b.get() || !shared)
        up = down;
    require(up && (!s.iframe || !up->empty()), "missing upmix timing");
    objects.resize(s.outputs + s.lfe);
    std::vector<Event> events;
    for (auto t : *up) {
        auto& ev = events.emplace_back();
        ev.offset = t.offset;
        ev.duration = t.ramp;
        ev.trim = common.trim;
        ev.distribute = common.distribute;
        if (ev.trim) ev.trim->object_count = uint32_t(objects.size());
    }
    int fixed = int(s.upmix_bed.size()) + s.lfe;
    // Sections 5.7.2.3 and 6.3.9.4.1: OAMD follows the reconstructed signals.
    // LFE follows the declared front speakers, before the rest of the bed.
    size_t lfe = 0;
    if (s.lfe && !s.upmix_bed.empty()) {
        using C = audio::BedChannel;
        for (auto label : {C::kLeft, C::kRight, C::kCenter})
            if (std::find(s.upmix_bed.begin(), s.upmix_bed.end(), label) != s.upmix_bed.end()) ++lfe;
    }
    for (size_t j = 0; j < objects.size(); ++j)
        for (size_t i = 0; i < events.size(); ++i) {
            auto& ev = events[i];
            auto& obj = objects[j];
            // Table 101 copies the adjacent object's resolved gain at this update.
            int previous = ev.states.empty() ? 0 : ev.states.back().gain_q;
            bool disable = block(b, obj, previous, !i && s.iframe, int(j) >= fixed);
            if (s.lfe && j == lfe)
                obj.render.binaural_mode.reset();
            else if (common.forced_mode)
                obj.render.binaural_mode = common.forced_mode;
            ev.states.push_back(obj.render);
            if (disable && j < audio::kMaxSlots) {
                if (!ev.trim) ev.trim.emplace().object_count = uint32_t(objects.size());
                ev.trim->disable_per_object[j] = true;
            }
        }
    if (alternative) alternatives(b, int(objects.size()), fixed);
    // Keep prediction and gain copies in bitstream order. Only the delivered
    // events use the decoder's LFE-first PCM order.
    if (lfe)
        for (auto& ev : events) {
            auto first = ev.states.begin();
            std::rotate(first, first + lfe, first + lfe + 1);
            if (ev.trim) {
                auto flags = ev.trim->disable_per_object;
                std::rotate(flags, flags + lfe, flags + lfe + 1);
            }
        }
    return events;
}
}  // namespace dekophony::ac4::detail
