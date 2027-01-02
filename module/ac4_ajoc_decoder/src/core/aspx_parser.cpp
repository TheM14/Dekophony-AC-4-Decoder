#include "aspx.h"
#include "aspx_tables.h"
#include <set>

namespace dekophony::ac4::detail {
Grid frequency(const Config& c, int xover) {
    constexpr int high[] = {18, 19, 20, 21, 22, 23, 24, 26, 28, 30, 32, 34,
                            36, 38, 40, 42, 44, 47, 50, 53, 56, 59, 62};
    constexpr int low[] = {10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20,
                           22, 24, 26, 28, 30, 32, 35, 38, 42, 46};
    const int* master = (c.scale ? high : low) + 2 * c.start;
    int n = (c.scale ? 22 : 20) - 2 * (c.start + c.stop);
    require(xover >= 0 && xover <= n && n > 0, "invalid A-SPX crossover");
    Grid g;
    g.offset = 2 * c.start + xover;
    g.a = master[0];
    g.x = master[xover];
    g.z = master[n];
    g.high.assign(master + xover, master + n + 1);
    g.low.push_back(g.x);
    for (int i = xover + 2 - (n - xover) % 2; i <= n; i += 2) g.low.push_back(master[i]);
    int noise = std::max(1, int(std::round(c.noise * std::log2(double(g.z) / g.x))));
    require(noise <= 5, "too many A-SPX noise groups");
    g.noise.push_back(g.x);
    for (int j = 0; noise > 0; --noise) {
        j += (int(g.low.size()) - 1 - j) / noise;
        g.noise.push_back(g.low[j]);
    }
    // Construct the patches first. The final gain region still reaches z
    // when the last short patch is discarded.
    std::set<int> fixed{g.x, g.z};
    g.source.fill(-1);
    int goal = 0;
    while (goal < n && master[goal] < 43) ++goal;
    int msb = g.a, usb = g.x;
    for (int guard = 0; usb < g.z; ++guard) {
        require(guard < 128, "invalid A-SPX patch sequence");
        int j = goal;
        while (j && master[j] > g.a - (c.scale ? 4 : 2) + msb - ((master[j] + g.a) % 2)) --j;
        int stop = master[j], size = stop - usb;
        if (size > 0) {
            if (usb > g.x && stop == g.z && size < 3) break;
            fixed.insert(usb);
            int p = g.a - (stop + g.a) % 2 - size;
            require(p >= 0 && p + size <= g.a, "invalid A-SPX source");
            for (int k = 0; k < size; ++k) g.source[usb + k] = p + k;
            usb = msb = stop;
        } else
            msb = g.x;
        if (master[goal] - stop < 3) goal = n;
        if (!j) break;
    }
    std::set<int> edges = fixed;
    edges.insert(g.low.begin(), g.low.end());
    for (int edge : edges) {
        if (g.limits.empty() || std::log2(double(edge) / g.limits.back()) >= .245)
            g.limits.push_back(edge);
        else if (fixed.contains(edge)) {
            if (fixed.contains(g.limits.back()))
                g.limits.push_back(edge);
            else
                g.limits.back() = edge;
        }
    }
    return g;
}

namespace {
Ints read(Bits& b, size_t count, int bits = 1) {
    Ints result(count);
    for (int& x : result) x = b.get(bits);
    return result;
}
void framing(Bits& b, Envelope& e, const Config& c, int previous, Clock clock, bool iframe) {
    int type = !b.get() ? 0 : !b.get() ? 1 : !b.get() ? 2 : 3;
    int n = clock.slots() / clock.step(), bits = n > 8 ? 2 : 1;
    int count;
    auto& edges = e.borders;
    if (!type) {
        count = 1 << b.get(1 + c.env);
        require(count <= 4, "reserved A-SPX envelope count");
        for (int i = 0; i <= count; ++i) edges.push_back((i * n + count / 2) / count);
        if (n == 6 && count == 4) edges[3] = 4;
        e.mid = count / 2;
        e.quant = count == 1 ? 0 : c.quant;
    } else {
        auto relative = [&]() {
            auto v = read(b, b.get(bits), bits);
            for (auto& x : v) x = 2 * x + 2;
            return v;
        };
        int start = type == 1 ? 0 : iframe ? b.get(2) : previous;
        auto left = type == 1 ? Ints{} : relative();
        int stop = n + (type == 2 ? 0 : b.get(2));
        auto right = type == 2 ? Ints{} : relative();
        count = 1 + int(left.size() + right.size());
        require(count <= 5, "invalid A-SPX envelope count");
        e.pointer = b.get(std::bit_width(unsigned(count + 1))) - 1;
        require(e.pointer <= count, "invalid A-SPX transient pointer");
        edges.push_back(start);
        for (int x : left) edges.push_back(edges.back() + x);
        for (auto& x : right) {
            int step = x;
            x = stop;
            stop -= step;
        }
        edges.push_back(stop);
        edges.insert(edges.end(), right.rbegin(), right.rend());
        if (count > 1)
            e.mid = type == 2       ? (e.pointer < 0 ? 1 : count - 1)
                    : e.pointer < 0 ? count - 1
                                    : std::clamp(e.pointer, 1, count - 1);
        e.quant = c.quant;
    }
    for (int i = 0; i < count; ++i) {
        require(edges[i] >= 0 && edges[i] < edges[i + 1], "invalid A-SPX time grid");
        int res = c.res == 0   ? b.get()
                  : c.res == 1 ? 0
                               : c.res == 3 || ((i < e.pointer && n > 8) ||
                                                edges[i + 1] - edges[i] > n / 6. + 3.25);
        e.resolution.push_back(res);
        if (!type) {
            e.resolution.resize(count, res);
            break;
        }
    }
    for (auto& t : edges) t *= clock.step();
}
double truncate_power(double x) {
    int exponent;
    double m = std::frexp(x, &exponent);
    return std::ldexp(std::floor(m * 512), exponent - 9);
}
void envelope_data(Bits& b, Envelope& e, SpxParser::History& h, const Ints& direction, bool noise,
                   bool balance) {
    // Bounds are on the accumulated index, after doubling balance codes.
    const int scale = noise || e.quant ? 1 : 2;
    const int minimum = noise ? 0 : -12 * scale;
    const int maximum = (balance ? 24 : noise ? 29 : 35) * scale;
    auto& history = noise ? h.noise : h.signal;
    auto& lost = noise ? h.noise_lost : h.signal_lost;
    auto& out = noise ? e.ratio : e.signal;
    const auto& g = *e.grid;
    int book = (noise ? 12 : 6 * e.quant) + (balance ? 3 : 0);
    for (size_t i = 0; i < direction.size(); ++i) {
        bool high = !noise && e.resolution[i];
        const auto& borders = noise ? g.noise : high ? g.high : g.low;
        Ints row(borders.size() - 1);
        bool valid = !direction[i] || !lost;
        int value = 0;
        for (size_t j = 0; j < row.size(); ++j) {
            int kind = direction[i] ? 2 : j ? 1 : 0;
            int delta = huffman<tables::aspx>(b, book + kind) * (balance ? 2 : 1);
            if (!valid) continue;  // consume the entire row even after an invalid index
            if (direction[i]) {
                size_t k = j;
                if (!noise && high != h.high) {
                    const auto& other = high ? g.low : g.high;
                    k = std::upper_bound(other.begin(), other.end(), borders[j]) - other.begin() - 1;
                }
                value = k < history.size() ? history[k] : 0;
            }
            value += delta;
            valid = value >= minimum && value <= maximum;
            row[j] = value;
        }
        auto& power = out.emplace_back();
        lost = !valid;
        if (lost) {
            // Only a fresh frequency-coded row can restore this predictor.
            history.clear();
            continue;
        }
        history = row;
        if (!noise) {
            h.high = high;
            if (!direction[i] && row.size() > 1 && row[0] == 0 && row[1] < 0) row[0] = row[1];
        }
        for (int q : row) {
            double index = q * (noise || e.quant ? 1. : .5);
            double x = std::exp2(balance ? index - 12 : noise ? 6 - index : 6 + index);
            require(std::isfinite(x), "invalid A-SPX envelope power");
            power.push_back(x);
        }
    }
}
void scale(std::vector<Reals>& level, std::vector<Reals>* pan, bool signal, Model model) {
    for (size_t i = 0; i < level.size(); ++i) {
        if (pan && (level[i].empty() || (*pan)[i].empty())) {
            // Neither channel can be separated without both level and balance.
            level[i].clear();
            (*pan)[i].clear();
            continue;
        }
        for (size_t j = 0; j < level[i].size(); ++j) {
            auto& x = level[i][j];
            if (pan) {
                double& p = (*pan)[i][j];
                if (model == Model::Packed && signal) {
                    p = truncate_power(p);
                    double right = 2 * truncate_power(x) / (1 + p);
                    int er, ep;
                    double mr = std::frexp(right, &er), mp = std::frexp(p, &ep);
                    x = std::ldexp(std::floor(mr * mp * 512), er + ep - 9);
                    p = truncate_power(right);
                    continue;
                }
                double right = 2 * x / (1 + p);
                x = 2 * x / (1 + 1 / p);
                p = model == Model::Packed ? truncate_power(right) : right;
            }
            if (model == Model::Packed) x = truncate_power(x);
        }
    }
}
}  // namespace

Extension SpxParser::parse(Bits& b, const CoreFrame& frame, Clock clock, const Stream& s, Model model) {
    Extension ext;
    if (!frame.extension) return ext;
    const auto& c = frame.config;
    bool reset =
        s.iframe && (previous.start != c.start || previous.stop != c.stop || previous.scale != c.scale);
    // Delayed envelopes retain the old layout until their own slots are rendered.
    if (previous != c) grids = {};
    previous = c;
    ext.config = c;
    ext.sync = frame.sync;
    ext.average = frame.average;
    ext.compand = frame.compand;
    ext.channels.resize(s.inputs);
    int n = clock.slots() / clock.step();
    for (int i = 0; i < s.inputs; i += 2) {
        auto* h = &state[i];
        auto* e = &ext.channels[i];
        int count = std::min(2, s.inputs - i);
        if (s.iframe) {
            int crossover = b.get(3);
            for (int j = 0; j < count; ++j) h[j].xover = crossover;
        }
        require(h->xover >= 0 && h->xover < int(grids.size()), "invalid A-SPX crossover");
        auto& grid = grids[h->xover];
        if (!grid) grid = std::make_shared<Grid>(frequency(c, h->xover));
        e->grid = grid;
        e->reset = reset;
        framing(b, *e, c, h->stop, clock, s.iframe);
        bool balance = count == 2 && b.get();
        if (count == 2) {
            if (balance)
                e[1] = e[0];
            else {
                e[1].grid = e->grid;
                e[1].reset = reset;
                framing(b, e[1], c, h[1].stop, clock, s.iframe);
            }
        }
        Ints signal[2], noise[2];
        for (int j = 0; j < count; ++j) {
            h[j].stop = e[j].borders.back() / clock.step() - n;
            signal[j] = read(b, e[j].resolution.size());
            noise[j] = read(b, signal[j].size() > 1 ? 2 : 1);
        }
        for (int j = 0; j < count; ++j)
            e[j].mode = j && balance ? e->mode : read(b, grid->noise.size() - 1, 2);
        size_t groups = grid->high.size() - 1;
        for (int j = 0; j < count; ++j) {
            e[j].tones = b.get() ? read(b, groups) : Ints(groups);
            e[j].fic.resize(groups);
            e[j].tic.resize(n);
        }
        if (count == 1 || b.get())
            for (int j = 0; j < count; ++j)
                if (b.get()) e[j].fic = read(b, groups);
        if (b.get()) {
            bool copy = count == 2 && b.get();
            bool left = count == 1 || copy || b.get(), right = count == 2 && !copy && b.get();
            if (left) e->tic = read(b, n);
            if (right) e[1].tic = read(b, n);
            if (copy) e[1].tic = e->tic;
        }
        for (int j = 0; j < count; ++j) envelope_data(b, e[j], h[j], signal[j], false, balance && j);
        for (int j = 0; j < count; ++j) envelope_data(b, e[j], h[j], noise[j], true, balance && j);
        for (int j = 0; j < (balance ? 1 : count); ++j) {
            scale(e[j].signal, balance ? &e[1].signal : nullptr, true, model);
            scale(e[j].ratio, balance ? &e[1].ratio : nullptr, false, model);
        }
    }
    return ext;
}
}  // namespace dekophony::ac4::detail
