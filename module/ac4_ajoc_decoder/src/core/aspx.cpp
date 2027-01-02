#include "aspx.h"
#include <limits>
#include <numeric>
#include "aspx_tables.h"

namespace dekophony::ac4::detail {
namespace {
double power(double level, Model model) {
    if (model != Model::Packed) return std::pow(level, 7. / 13);
    double x = level / 256;
    if (x < 0x1p-31) return 0;
    int exp;
    std::frexp(x, &exp);
    int shift = std::clamp(-exp, 0, 31);
    double m = std::ldexp(x, shift);
    return 2 * (((.065115094 * m - .24395275) * m + .56345451) * m + .11542813) *
           std::exp2((8 - shift) * (7. / 13));
}
double mean(const Reals& values) {
    return std::accumulate(values.begin(), values.end(), 0.) / double(values.size());
}

struct Predictor {
    Complex a, b;
};
Predictor predict(const Subbands& q, int k, Model model) {
    double c11 = 0, c22 = 0;
    Complex c01{}, c12{}, c02{};
    for (size_t t = 4; t < q.size(); t += 2) {
        auto x = q[t][k], y = q[t - 2][k], z = q[t - 4][k];
        c11 += std::norm(y);
        c22 += std::norm(z);
        c01 += x * std::conj(y);
        c12 += y * std::conj(z);
        c02 += x * std::conj(z);
    }
    Complex a{}, b{};
    bool first = c11 > 0;
    if (model == Model::Analytic) {
        // Project the two outer columns off the middle one. Avoid subtracting
        // nearly equal covariance products on tonal input.
        Complex p = first ? c01 / c11 : Complex{}, r = first ? std::conj(c12) / c11 : Complex{};
        double energy = 0;
        Complex cross{};
        for (size_t t = 4; t < q.size(); t += 2) {
            Complex u = q[t][k] - q[t - 2][k] * p, v = q[t - 4][k] - q[t - 2][k] * r;
            energy += std::norm(v);
            cross += u * std::conj(v);
        }
        double tolerance = double((q.size() - 3) / 2) * std::numeric_limits<double>::epsilon();
        if (energy > tolerance * tolerance * std::max(c11, c22)) b = -cross / energy;
    } else {
        double det = c11 * c22 - std::norm(c12) / (model == Model::Packed ? 1 : 1 + 0x1p-20);
        bool second = det != 0;
        if (model == Model::Packed) {
            double peak = std::max(c11, c22);
            for (auto v : {c01, c12, c02})
                peak = std::max({peak, std::abs(v.real()), std::abs(v.imag())});
            int exp;
            std::frexp(peak, &exp);
            int shift = std::clamp(46 - exp, 0, 60) - 46;
            first = std::ldexp(c11, shift) >= 0x1p-31;
            second = std::ldexp(std::abs(det), 2 * shift) >= 0x1p-31;
        }
        if (second) b = (c01 * c12 - c02 * c11) / det;
    }
    if (first) a = (-c01 - b * std::conj(c12)) / c11;
    if (std::norm(a) >= 16 || std::norm(b) >= 16) return {};
    return {a, b};
}

// Least-squares cubic in an orthogonal basis on the low subbands.
Reals flatten(const Subbands& q, int lo, int hi, int n) {
    Reals y(n), fit(n);
    for (int k = 0; k < n; ++k) {
        double sum = 0;
        for (int t = lo; t < hi; ++t) sum += std::norm(q[t + 4][k]);
        y[k] = 10 * std::log10(1 + sum / (hi - lo));
    }
    Reals basis[4];
    for (int i = 0; i < 4; ++i) {
        auto& u = basis[i];
        for (int k = 0; k < n; ++k) u.push_back(std::pow(2. * k / n - 1, i));
        auto dot = [&](const Reals& v) { return std::inner_product(u.begin(), u.end(), v.begin(), 0.); };
        for (int j = 0; j < i; ++j) {
            double d = dot(basis[j]);
            for (int k = 0; k < n; ++k) u[k] -= d * basis[j][k];
        }
        double length = std::sqrt(dot(u));
        for (auto& x : u) x /= length;
        double d = dot(y);
        for (int k = 0; k < n; ++k) fit[k] += u[k] * d;
    }
    double avg = mean(y);
    for (double& x : fit) x = std::pow(10., (x - avg) / 20);
    return fit;
}
struct Energy {
    double estimate = 0, signal = 0, gain = 0, sine = 0, noise = 0, attenuation = 1;
};
void adjust(std::array<Energy, 64>& energy, const Grid& grid, bool limiter, Model model) {
    bool published = model == Model::Published, packed = model == Model::Packed;
    if (published && !limiter) return;
    double eps = published ? 1e-12 : packed ? 0x1p-40 : 0.;
    for (size_t j = 1; j < grid.limits.size(); ++j) {
        int begin = grid.limits[j - 1], end = grid.limits[j];
        double budget = packed ? eps : 0, total = eps;
        for (int k = begin; k < end; ++k) {
            budget += energy[k].signal;
            total += energy[k].estimate;
        }
        double ceiling = published ? 1e10 : 0x1p33;
        if (total > 0)
            ceiling = std::min(ceiling, 1.41254 * 1.41254 * (limiter ? 1 : 32768) * budget / total);
        double used = published ? eps : .5;
        for (int k = begin; k < end; ++k) {
            auto& e = energy[k];
            if (e.gain > ceiling) {
                e.attenuation = ceiling / e.gain;
                e.gain = ceiling;
            }
            used += e.estimate * e.gain + e.sine + e.noise * e.attenuation;
        }
        double boost = std::min(1.584893192 * 1.584893192, (budget + (published ? eps : 0.)) / used);
        for (int k = begin; k < end; ++k) {
            auto& e = energy[k];
            e.gain *= boost;
            e.sine *= boost;
            int a, b;
            if (packed && std::frexp(e.noise, &a) * e.attenuation * std::frexp(boost, &b) <= 0x1p-15)
                e.noise = 0;
            e.noise *= boost * e.attenuation;
        }
    }
}
}  // namespace

void compand(Bank& q, int first, const Extension& control, Model model) {
    if (control.compand.empty()) return;
    int count = int(control.channels.size());
    if (control.sync)
        for (const auto& e : control.channels)
            require(e.borders.front() == control.channels.front().borders.front() &&
                        e.borders.back() == control.channels.front().borders.back(),
                    "inconsistent companding interval");
    if (!control.average && std::none_of(control.compand.begin(), control.compand.end(),
                                         [](int flag) { return flag != 0; }))
        return;
    std::vector<Reals> levels(count);
    for (int i = 0; i < count; ++i) {
        if (!control.sync && !control.average && !control.compand[i]) continue;
        int ch = input_index(i, count);
        const auto& e = control.channels[ch];
        levels[i].reserve(e.borders.back() - e.borders.front());
        for (int t = e.borders.front(); t < e.borders.back(); ++t) {
            double sum = 0;
            for (int k = 0; k < e.grid->x; ++k) {
                auto z = q[first + ch][t][k] * carrier()[k];
                double a = std::abs(z.real()), b = std::abs(z.imag());
                sum += std::max(a, b) + .5 * std::min(a, b);
            }
            levels[i].push_back(.9105 * sum / e.grid->x);
        }
    }
    Reals shared;
    if (control.sync) {
        shared.resize(levels[0].size());
        for (const auto& row : levels)
            for (size_t j = 0; j < row.size(); ++j) shared[j] += power(row[j], model) / count;
        if (!control.compand[0]) std::fill(shared.begin(), shared.end(), mean(shared));
    }
    for (int i = 0; i < count; ++i) {
        int ch = input_index(i, count);
        const auto& e = control.channels[ch];
        bool on = control.compand[control.sync ? 0 : i] != 0;
        if (!on && !control.average) continue;
        const double avg = !control.sync && !on ? mean(levels[i]) : 0.;
        for (size_t j = 0; j < levels[i].size(); ++j) {
            double gain =
                std::exp2(20. / 13) * (control.sync ? shared[j] : power(on ? levels[i][j] : avg, model));
            for (int k = 0; k < e.grid->x; ++k) q[first + ch][e.borders.front() + j][k] *= gain;
        }
    }
}

void SpxRenderer::extend(Subbands& q, const Envelope* env, const Config& c, Clock clock, Model model,
                         bool preflat, SpxWorkspace& work) {
    const int n = clock.slots();
    auto deliver = [&](int t, const Tail& row) {
        if (env && env->tic[t / clock.step()]) return;
        for (int k = 0; k < 64; ++k)
            if (row.replace[k]) q[t][k] = row.values[k] + (row.add[k] ? q[t][k] : Complex{});
    };
    if (!env) {
        for (int t = 0; t < int(tail.size()); ++t) deliver(t, tail[t]);
        tail.clear();
        low = {};
        chirp = {};
        previous_mode.clear();
        active = false;
        return;
    }
    const auto& e = *env;
    const auto& g = *e.grid;
    int start = e.borders.front(), end = e.borders.back(), count = int(e.signal.size());
    auto& x = work.source;
    x.resize(q.size() + 4);
    for (int j = 0; j < 4; ++j)
        for (int k = 0; k < g.a; ++k) x[j][k] = low[j][k];
    for (size_t t = 0; t < q.size(); ++t)
        for (int k = 0; k < g.x; ++k) x[t + 4][k] = q[t][k] * 32768.;
    // A later crossover can expose more bands. Never retain another channel's suffix.
    for (int j = 0; j < 4; ++j) {
        std::copy_n(x[n + j].begin(), g.x, low[j].begin());
        std::fill(low[j].begin() + g.x, low[j].end(), Complex{});
    }
    for (int t = 0; t < std::min(start, int(tail.size())); ++t) deliver(t, tail[t]);
    tail.clear();
    tail.resize(end - n);
    if (e.reset) noise = 0;
    constexpr double curve[4][4] = {
        {0, .6, 0, 0}, {.6, .75, .75, .75}, {.9, .9, .9, .9}, {.98, .98, .98, .98}};
    for (size_t j = 0; j < e.mode.size(); ++j) {
        double v = curve[e.mode[j]][j < previous_mode.size() ? previous_mode[j] : 0];
        double old = chirp[j];
        v = old > v ? .75 * v + .25 * old : (29 * v + 3 * old) / 32;
        chirp[j] = v < 1. / 64 ? 0 : v;
    }
    previous_mode = e.mode;
    // Patches can share a source band and leave much of the low spectrum unused.
    std::array<Predictor, 64> coefficients;
    std::bitset<64> predicted;
    auto flat = preflat && c.preflat ? flatten(x, start, end, g.x) : Reals{};
    bool published = model == Model::Published;
    auto& high = work.high;
    high.resize(end);
    std::array<int, 64> noise_group{}, onset{};
    std::bitset<64> fic;
    std::bitset<32> selected, last;
    std::array<int, 32> first;
    for (size_t j = 0; j < e.tones.size(); ++j) {
        first[j] = count;
        int key = g.offset + int(j);
        if (e.tones[j]) {
            bool carry = published ? last_tones[key] || attack : tones[key];
            first[j] = carry ? 0 : std::clamp(e.pointer, 0, count);
            selected[key] = first[j] < 5;
            last[key] = selected[key] && first[j] < count;
        }
        for (int k = g.high[j]; k < g.high[j + 1]; ++k) {
            onset[k] = first[j];
            fic[k] = e.fic[j] != 0;
        }
    }
    tones = selected;
    last_tones = last;
    for (int k = g.x, j = 0; k < g.z; ++k) {
        while (j + 1 < int(e.mode.size()) && g.noise[j + 1] <= k) ++j;
        noise_group[k] = j;
        int p = g.source[k];
        if (p < 0) {
            // A discarded short patch still contributes to the gain estimate.
            for (int t = start; t < end; ++t) high[t][k] = {};
            continue;
        }
        if (!predicted[p]) {
            coefficients[p] = predict(x, p, model);
            predicted.set(p);
        }
        double v = chirp[j];
        auto factor = carrier()[p] / carrier()[k] * (published ? 1 : .25) * (flat.empty() ? 1. : flat[p]);
        auto a = v * coefficients[p].a, b = v * v * coefficients[p].b;
        for (int t = start; t < end; ++t)
            high[t][k] = (x[t + 4][p] + a * x[t + 2][p] + b * x[t][p]) * factor;
    }
    for (int i = 0; i < count; ++i) {
        int lo = e.borders[i], hi = e.borders[i + 1];
        const auto& ratios = e.ratio[e.mid && i >= e.mid];
        if (e.signal[i].empty() || ratios.empty()) {
            // Preserve the core and advance both clocks just as in an index scan.
            noise = (noise + (hi - lo) * (g.z - g.x)) % 512;
            sine = (sine + hi - lo) % 4;
            continue;
        }
        bool transient = i == e.pointer || (!i && attack);
        const auto& edges = e.resolution[i] ? g.high : g.low;
        std::bitset<64> tonal;
        for (size_t j = 0; j < e.tones.size(); ++j)
            if (first[j] <= i) tonal[(g.high[j] + g.high[j + 1]) / 2] = true;
        std::array<Energy, 64> energy{};
        for (size_t j = 0; j + 1 < edges.size(); ++j) {
            int left = edges[j], right = edges[j + 1];
            double sum = 0;
            bool area = false;
            for (int k = left; k < right; ++k) {
                double value = 0;
                for (int t = lo; t < hi; ++t) value += std::norm(high[t][k]);
                energy[k].estimate = value / (hi - lo);
                sum += energy[k].estimate;
                area |= tonal[k];
            }
            for (int k = left; k < right; ++k) {
                auto& a = energy[k];
                if (!c.interp) a.estimate = sum / (right - left);
                a.signal = e.signal[i][j];
                double ratio = ratios[noise_group[k]];
                double tone = a.signal / (1 + ratio), floor = tone * ratio;
                a.sine = tonal[k] ? tone : 0;
                a.noise = transient || tonal[k] ? 0 : floor;
                a.gain = (area ? floor : transient ? a.signal : tone) / (1 + a.estimate);
            }
        }
        adjust(energy, g, c.limiter != 0, model);
        for (int k = g.x; k < g.z; ++k) {
            auto& a = energy[k];
            a.gain = std::sqrt(a.gain);
            a.sine = std::sqrt(a.sine);
            a.noise = std::sqrt(a.noise);
        }
        for (int t = lo; t < hi; ++t) {
            constexpr Complex wave[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
            Complex tone = wave[(sine + published) % 4];
            sine = (sine + 1) % 4;
            // Only slots beyond the frame need deferred replacement flags.
            // A TIC slot still advances both generators.
            const bool write = t < n && !e.tic[t / clock.step()];
            for (int k = g.x; k < g.z; ++k) {
                const auto& a = energy[k];
                noise = (noise + 1) % 512;
                Complex random{tables::noise[2 * noise], tables::noise[2 * noise + 1]};
                auto added = a.sine * (k % 2 ? std::conj(tone) : tone) + a.noise * random;
                auto value = (a.gain * high[t][k] + added * std::conj(carrier()[k])) / 32768.;
                bool add = fic[k] && i < onset[k];
                if (write)
                    q[t][k] = value + (add ? q[t][k] : Complex{});
                else if (t >= n) {
                    auto& row = tail[t - n];
                    row.values[k] = value;
                    row.replace[k] = true;
                    row.add[k] = add;
                }
            }
        }
    }
    attack = e.pointer == count;
    active = true;
}
}  // namespace dekophony::ac4::detail
