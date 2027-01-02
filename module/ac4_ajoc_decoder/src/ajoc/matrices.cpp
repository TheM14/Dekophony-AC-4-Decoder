#include "reconstruction.h"
#include "ajoc_tables.h"

namespace dekophony::ac4::detail {
void Target::project(int inputs, int outputs, int count) {
    projection.resize(count * inputs);
    // Project the targets, before interpolation. Multiplying two moving
    // coefficients instead would turn a linear ramp into a quadratic.
    for (int o = 0; o < outputs; ++o)
        for (int j = 0; j < count; ++j) {
            const auto& w = wet[o * count + j];
            for (int c = 0; c < inputs; ++c) {
                const auto& d = dry[o * inputs + c];
                auto& p = projection[j * inputs + c];
                for (int k = 0; k < 64; ++k) p[k] += std::abs(w[k]) * d[k];
            }
        }
}
bool MatrixParser::has_disabled(Bits b) {
    int count = b.get(3);
    return count && b.get(count) != (1 << count) - 1;
}
Mixing MatrixParser::parse(Bits& b, int inputs, int outputs, bool expand, WetColumns columns) {
    Mixing m;
    m.inputs = inputs;
    m.objects = outputs;
    int count = b.get(3);
    m.enabled.reserve(count);
    for (int j = 0; j < count; ++j) m.enabled.push_back(b.get());
    struct Object {
        bool present = false, coarse = false;
        int code = 0;
        std::array<bool, 16 + 7> rows{};  // four-bit input count plus three-bit branch count
    };
    std::vector<Object> objects(outputs);
    for (auto& o : objects) o.present = b.get() != 0;
    int points = b.get(2);
    require(points <= 2, "reserved A-JOC update count");
    m.points.resize(points);
    for (auto& p : m.points) {
        p.slot = b.get(5);
        p.duration = 1 + b.get(6);
        if (!expand) continue;
        p.dry.resize(outputs * inputs);
        p.wet.resize(outputs * count);
    }
    if (points)
        for (auto& o : objects)
            if (o.present) {
                o.code = b.get(3);
                o.coarse = b.get() != 0;
                bool sparse = b.get() != 0;
                for (int i = 0; i < inputs + count; ++i) {
                    bool enabled = i < inputs || m.enabled[i - inputs];
                    o.rows[i] = sparse ? enabled && b.get() : enabled || columns == WetColumns::All;
                }
            }
    bool frequency_only = b.get() != 0;
    // A gap immediately after a two-point update selects the first point.
    // Only that case needs a second copy of the differential reference.
    if (!points && !first.empty()) history.swap(first);
    first.resize(points == 2 ? outputs : 0);
    history.resize(outputs);
    for (int i = 0; i < outputs; ++i) {
        const auto& obj = objects[i];
        auto& rows = history[i];
        rows.resize(inputs + count);
        int nb = tables::band_count[obj.code];
        for (int t = 0; t < points; ++t) {
            auto& point = m.points[t];
            for (int r = 0; r < inputs + count; ++r) {
                bool wet = r >= inputs;
                int zero = (wet ? 20 : 50) / (obj.coarse ? 2 : 1);
                auto& values = rows[r];
                if (!obj.present || !obj.rows[r]) {
                    values.assign(nb, zero);
                    continue;
                }
                int book = (wet ? 6 : 0) + !obj.coarse;
                bool time = (t || !frequency_only) && b.get();
                require(!time || int(values.size()) >= nb, "undefined A-JOC differential reference");
                values.resize(nb);
                for (int j = 0; j < nb; ++j) {
                    int delta = huffman<tables::ajoc>(b, book + (time ? 4 : j ? 2 : 0));
                    // Time differences read the old j, frequency differences the new j-1.
                    int v = time ? values[j] + delta
                                 : j ? (values[j - 1] + delta) % (2 * zero + 1) : delta;
                    require(v >= 0 && v <= 2 * zero, "A-JOC coefficient out of range");
                    values[j] = v;
                }
                // A transmitted but disabled column updates the differential
                // reference only. It must not enter the projection or the mix.
                if (!expand || (wet && !m.enabled[r - inputs])) continue;
                auto& gains = wet ? point.wet[i * count + r - inputs] : point.dry[i * inputs + r];
                for (int k = 0; k < 64; ++k) {
                    int band = tables::parameter_band[64 * obj.code + k];
                    gains[k] = (values[band] - zero) * (obj.coarse ? 205. / 1024 : 205. / 2048);
                }
            }
            if (!t && points == 2) first[i] = rows;
        }
    }
    if (expand)
        for (auto& p : m.points) p.project(inputs, outputs, count);
    return m;
}
}  // namespace dekophony::ac4::detail
