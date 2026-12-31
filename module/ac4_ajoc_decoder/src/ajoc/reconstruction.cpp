#include "reconstruction.h"
#include "core/aspx.h"
#include "ajoc_tables.h"

namespace dekophony::ac4::detail {
namespace {
struct Section {
    int length;
    double a[8], b[8];
};
struct Filters {
    Section sections[3][3] = {
        {{7, {1, .5306, -.4533, -.6248, .0424, .4237, .4311, .1688}, {}},
         {7, {1, -.4178, .1082, -.2368, -.1014, -.1052, -.3528, .4665}, {}},
         {7, {1, .4007, .4747, .2611, -.1211, -.4248, -.2989, -.1932}, {}}},
        {{4, {1, .5561, -.3039, -.5024, -.1850}, {}},
         {4, {1, .0425, .3235, -.1556, .4958}, {}},
         {4, {1, -.4361, .0345, .5215, -.4178}, {}}},
        {{2, {1, .5773, .3321}, {}}, {2, {1, .2327, -.3901}, {}}, {2, {1, -.6057, .3804}, {}}}};
    explicit Filters(bool packed) {
        for (auto& region : sections)
            for (auto& s : region) {
                int n = s.length;
                std::reverse_copy(s.a, s.a + n + 1, s.b);
                if (!packed) continue;
                auto q = [](double v) { return std::nearbyint(v * 16384) / 16384; };
                for (int j = 1; j <= n; ++j)
                    s.b[j] = q(std::nearbyint((s.a[n - j] - s.a[n] * s.a[j]) * 1e4) / 1e4);
                for (auto& x : s.a) x = q(x);
                s.b[0] = s.a[n];
                for (int j = 1; j <= n; ++j) s.b[j] += s.a[n] * s.a[j];
            }
    }
};
}  // namespace
Slot Decorrelator::process(int branch, const Slot& x, Model model) {
    static const Filters exact(false), packed(true);
    const auto& filters = model == Model::Packed ? packed : exact;
    int module = (branch * 2) % 3;
    // Table 197 coincides with the 15-band A-JOC column.
    const auto* group = tables::parameter_band + 64;
    double energy[15]{}, gain[15];
    for (int k = 0; k < 64; ++k) energy[group[k]] += std::norm(x[k]);
    for (int j = 0; j < 15; ++j) {
        auto& v = transient[j];
        double e = energy[j];
        if (model == Model::Packed) e = std::min(e, 65536.);
        v.peak = std::max(.76592833836465 * v.peak, e);
        v.smooth = .75 * v.smooth + .25 * e;
        v.difference = .75 * v.difference + .25 * (v.peak - e);
        gain[j] = 1.5 * v.difference > v.smooth
                      ? v.smooth / (1.5 * (v.difference + (model == Model::Published ? 1e-9 : 0.)))
                      : 1;
    }
    input[xi] = x;
    Slot out{};
    // Within a section, all bands share the same taps and ring addresses.
    // Keep the original tap order and read the oldest feedback before writing yi.
    auto section = [&](int region, int begin, int end) {
        const auto& f = filters.sections[region][module];
        const int start = xi + 1 + f.length;
        const auto& first = input[start % 15];
        for (int k = begin; k < end; ++k) out[k] = f.b[0] * first[k];
        for (int l = 1; l <= f.length; ++l) {
            const auto& u = input[(start - l) % 15];
            const auto& v = output[(yi + 7 - l) % 7];
            for (int k = begin; k < end; ++k) out[k] = out[k] + f.b[l] * u[k] - f.a[l] * v[k];
        }
    };
    section(0, 0, 7);
    section(1, 7, 23);
    section(2, 23, 64);
    output[yi] = out;
    for (int k = 0; k < 64; ++k) out[k] = gain[group[k]] * out[k];
    xi = (xi + 1) % 15;
    yi = (yi + 1) % 7;
    return out;
}
void Ramp::arm(const Gains& gains, int length, bool added) {
    target = gains;
    if (added) value = target;
    // A suffix can be skipped only when both ends of the ramp are zero.
    target_bands = 64;
    while (target_bands && target[target_bands - 1] == 0) --target_bands;
    active = 64;
    while (active > target_bands && value[active - 1] == 0) --active;
    for (int k = 0; k < active; ++k) slope[k] = (target[k] - value[k]) / length;
}
void Ramp::mix(const Slot* x, Slot* out, int count, int remaining, bool snap, int bands) {
    if (!active) return;
    // The snap slot uses the exact target. Earlier slots must accumulate
    // each increment separately, including inaudible bands and disabled jobs.
    const int moving = std::clamp(remaining - int(snap), 0, count);
    const int n = out ? std::min(active, bands) : 0;
    int t = 0;
    for (; t + 4 <= moving; t += 4) {
        for (int k = 0; k < n; ++k) {
            double v = value[k], step = slope[k];
            v += step;
            out[t][k] += v * x[t][k];
            v += step;
            out[t + 1][k] += v * x[t + 1][k];
            v += step;
            out[t + 2][k] += v * x[t + 2][k];
            v += step;
            out[t + 3][k] += v * x[t + 3][k];
            value[k] = v;
        }
        for (int k = n; k < active; ++k) {
            const double step = slope[k];
            value[k] = (((value[k] + step) + step) + step) + step;
        }
    }
    for (; t < moving; ++t) {
        for (int k = 0; k < n; ++k) {
            value[k] += slope[k];
            out[t][k] += value[k] * x[t][k];
        }
        for (int k = n; k < active; ++k) value[k] += slope[k];
    }
    if (snap && remaining > 0 && remaining <= count) {
        value = target;
        active = target_bands;
    }
    if (!out) return;
    const int used = std::min(active, bands);
    for (; t < count; ++t)
        for (int k = 0; k < used; ++k) out[t][k] += value[k] * x[t][k];
}
void Rebuilder::render(const Bank& q, const Mixing& m, int slots, bool lfe, bool fixed, int bands,
                       Model model, bool inclusive, Bank& out) {
    const int n = m.inputs, o = m.objects, jobs = int(m.enabled.size());
    if (int(out.size()) < o + lfe) out.resize(o + lfe);
    for (int h = lfe; h < o + lfe; ++h) out[h].assign(slots, Slot{});
    if (lfe) out[0].assign(q[0].begin(), q[0].begin() + slots);
    int shared = inputs ? std::min(n, inputs) : n;
    auto resize = [&](auto& matrix, int rows) {
        std::vector<Ramp> next(n * rows);
        for (int i = 0; inputs && i < rows; ++i)
            std::copy_n(matrix.begin() + i * inputs, shared, next.begin() + i * n);
        matrix.swap(next);
    };
    if (n != inputs) {
        resize(dry, o);
        resize(projection, 7);
        inputs = n;
    }
    wet.resize(o * 7);
    if (int(filters.size()) < jobs) filters.resize(jobs);
    auto arm = [&](int t) {
        for (const auto& p : m.points)
            if (p.slot == t) {
                for (int i = 0; i < o * n; ++i) dry[i].arm(p.dry[i], p.duration, i % n >= shared);
                for (int i = 0; i < o; ++i)
                    for (int j = 0; j < jobs; ++j) wet[7 * i + j].arm(p.wet[i * jobs + j], p.duration);
                for (int i = 0; i < jobs * n; ++i)
                    projection[i].arm(p.projection[i], p.duration, i % n >= shared);
                shared = n;
                remaining = p.duration;
                continuous = jobs;
                if (inclusive) break;
            }
    };
    // Reuse each ramp over a small run of slots. Split at every command
    // and keep input and wet-branch additions in their original order.
    constexpr int block = 8;
    std::array<const Slot*, 16> sources;
    for (int i = 0; i < n; ++i) sources[i] = q[lfe + (fixed ? i : input_index(i, n))].data();
    for (int t = 0; t < slots;) {
        if (inclusive) arm(t);
        int end = std::min(slots, t + block);
        for (auto& p : m.points) {
            int boundary = p.slot + !inclusive;
            if (boundary > t) end = std::min(end, boundary);
        }
        const int count = end - t;
        if (remaining) continuous = std::min(continuous, jobs);
        auto input = [&](int i) { return sources[i] + t; };
        auto output = [&](int h) { return out[lfe + h].data() + t; };
        for (int h = 0; h < o; ++h)
            for (int i = 0; i < n; ++i)
                dry[h * n + i].mix(input(i), output(h), count, remaining, true, bands);
        for (int j = 0; j < jobs; ++j) {
            std::array<Slot, block> projected{};
            bool enabled = m.enabled[j] != 0, snap = j < continuous;
            for (int i = 0; i < n; ++i)
                projection[j * n + i].mix(input(i), enabled ? projected.data() : nullptr, count,
                                          remaining, snap, bands);
            if (enabled)
                for (int u = 0; u < count; ++u)
                    projected[u] = filters[j].process(j, projected[u], model);
            for (int h = 0; h < o; ++h)
                wet[h * 7 + j].mix(projected.data(), enabled ? output(h) : nullptr, count, remaining,
                                   snap, 64);
        }
        remaining = std::max(0, remaining - count);
        t = end;
        if (!inclusive) arm(t - 1);
    }
}
}  // namespace dekophony::ac4::detail
