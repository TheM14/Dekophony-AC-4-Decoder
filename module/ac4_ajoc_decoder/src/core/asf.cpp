#include "asf.h"
#include "asf_tables.h"

namespace dekophony::ac4::detail {
namespace {
struct Noise {
    int a = 0, b, current, state;
    explicit Noise(int sequence)
        : b(sequence & 255), current((b * 32386) & 255), state((1 + b + 255 * b * (255 + b) / 2) & 255) {}
    double next() {
        double v = tables::snf[current] + tables::snf[state];
        // Advance the extra table position at each 255-draw boundary.
        if (++a == 255) {
            ++current;
            a = 0;
            b = (b + 1) & 255;
        }
        current = (current + a) & 255;
        state = (state + a + b + 1) & 255;
        return v;
    }
};
struct Group {
    int length, code, bands, windows;
    std::span<const int> offsets;
};
using Layout = std::vector<Group>;
Layout layout(Bits& b, int n, bool lfe = false) {
    const bool large = n >= 1536;
    const bool full = lfe || (large && b.get());
    int first = full ? 4 : b.get(2);
    int second = large && !full ? b.get(2) : first;
    Layout result;
    for (int i = 0; i < (first == second ? 1 : 2); ++i) {
        int code = i ? second : first;
        int base = n;
        while (base < 1536) base *= 2;
        int length = full ? n : std::min(n, (base / 16) << code);
        auto offsets = tables::bands(length);
        require(!offsets.empty(), "unsupported ASF transform");
        int width = lfe ? (large ? 3 : 2) : length >= 384 ? 6 : length >= 192 ? 5 : 4;
        int count = std::min(b.get(width), int(offsets.size()) - 1);
        result.push_back({length, code, count, (first == second ? n : n / 2) / length, offsets});
    }
    Layout grouped;
    for (auto g : result) {
        int windows = g.windows;
        g.windows = 1;
        grouped.push_back(g);
        for (int w = 1; w < windows; ++w) {
            if (b.get())
                ++grouped.back().windows;
            else
                grouped.push_back(g);
        }
    }
    return grouped;
}
struct Band {
    int cb;
    std::span<double> values;
    double power = 0;
};
struct SpectralBook {
    int dimension = 0;
    bool sign_bits = false;
    std::array<int8_t, 4> symbols[289]{};
};
constexpr auto spectral_books() {
    constexpr int bases[] = {0, 3, 3, 3, 3, 9, 9, 8, 8, 13, 13, 17};
    std::array<SpectralBook, 12> books{};
    for (int cb = 1; cb <= 11; ++cb) {
        int base = bases[cb];
        auto& book = books[cb];
        book.dimension = cb < 5 ? 4 : 2;
        book.sign_bits = cb > 2 && cb != 5 && cb != 6;
        int count = book.dimension == 4 ? 81 : base * base;
        for (int i = 0; i < count; ++i) {
            int sym = i;
            for (int j = book.dimension - 1; j >= 0; --j) {
                book.symbols[i][j] = int8_t(sym % base - (book.sign_bits ? 0 : base / 2));
                sym /= base;
            }
        }
    }
    return books;
}
Channel spectrum(Bits& b, const Layout& grid, Noise* noise) {
    static constexpr auto books = spectral_books();
    // Quantized lines are integers. Cache the same power for the common
    // magnitudes and leave large escape values on the full-precision path.
    static const auto powers = [] {
        std::array<double, 256> result{};
        for (size_t i = 0; i < result.size(); ++i) result[i] = std::pow(double(i), 4. / 3);
        return result;
    }();
    size_t lines = 0, count = 0;
    for (auto& g : grid) {
        lines += g.windows * g.offsets[g.bands];
        count += g.bands;
    }
    Reals coefficients(lines);
    std::span<double> remaining(coefficients);
    std::vector<Band> bands;
    bands.reserve(count);
    for (const auto& g : grid) {
        int width = g.code > 2 ? 5 : 3;
        for (int k = 0; k < g.bands;) {
            int cb = b.get(4);
            require(cb <= 11, "reserved ASF codebook");
            int end = k + 1, add;
            do {
                add = b.get(width);
                end += add;
            } while (add == (1 << width) - 1 && end < 1 << 24);
            for (; k < std::min(g.bands, end); ++k) {
                auto n = g.windows * (g.offsets[k + 1] - g.offsets[k]);
                bands.push_back({cb, remaining.first(n)});
                remaining = remaining.subspan(n);
            }
        }
    }
    for (auto& band : bands) {
        int cb = band.cb;
        if (!cb) continue;
        const auto& book = books[cb];
        for (size_t k = 0; k < band.values.size();) {
            auto q = book.symbols[huffman<tables::asf>(b, cb)];
            if (book.sign_bits)
                for (auto& x : q)
                    if (x && b.get()) x = int8_t(-x);
            for (int j = 0; j < book.dimension; ++j) {
                int x = q[j];
                if (std::abs(x) == 16) {
                    int bits = 4;
                    while (b.get()) require(++bits <= 24, "ASF escape overflow");
                    x = (x < 0 ? -1 : 1) * ((1 << bits) + b.get(bits));
                }
                if (k < band.values.size()) band.values[k++] = x;
            }
        }
    }
    int scale = b.get(8);
    bool first = true;
    double reference = -1000;
    for (auto& band : bands) {
        if (std::all_of(band.values.begin(), band.values.end(), [](double x) { return x == 0; }))
            continue;
        if (!first) scale += huffman<tables::asf>(b, 0) - 60;
        require(scale >= 0 && scale <= 255, "invalid scale factor");
        if (!noise) {
            // Only the zero/nonzero distinction determines which noise
            // symbols follow. Spectral values never carry to another packet.
            band.power = 1;
            first = false;
            continue;
        }
        double gain = std::exp2((scale - 100) * .25);
        for (double& x : band.values) {
            auto n = size_t(std::abs(x));
            double magnitude = n < powers.size() ? powers[n] : std::pow(std::abs(x), 4. / 3);
            x = gain * std::copysign(magnitude, x);
            band.power += x * x;
        }
        band.power /= double(band.values.size());
        if (first) reference = 1.44269504 * std::log(band.power);
        first = false;
    }
    if (b.get()) {
        int steps = 0;
        for (auto& band : bands) {
            if (band.power) {
                steps = 0;
                if (noise) reference = 1.44269504 * std::log(band.power);
                continue;
            }
            int index = huffman<tables::asf>(b, 12);
            if (!index || !noise) continue;
            steps += index - 17;
            // Limit only this band's relative level. Keep the full DPCM history.
            double amp = std::exp2(.5 * (reference + std::clamp(steps, -64, 56)));
            for (auto& x : band.values) x = amp * noise->next();
        }
    }
    if (!noise) return {};
    Channel result;
    int next = 0;
    for (auto& g : grid) {
        size_t start = result.size();
        for (int w = 0; w < g.windows; ++w)
            result.push_back({g.length, g.offsets[g.bands], Reals(g.length)});
        for (int j = 0; j < g.bands; ++j) {
            auto src = bands[next++].values.begin();
            int length = g.offsets[j + 1] - g.offsets[j];
            for (int w = 0; w < g.windows; ++w) {
                std::copy_n(src, length, result[start + w].spectrum.begin() + g.offsets[j]);
                src += length;
            }
        }
    }
    return result;
}
struct Stereo {
    bool active = false;
    int alpha = 0;
};
using Parameters = std::vector<std::vector<Stereo>>;
Parameters stereo(Bits& b, const Layout& grid) {
    int mode = b.get(2);
    bool all = mode == 3 && b.get();
    Parameters p;
    for (auto& g : grid) {
        auto& row = p.emplace_back(g.bands);
        for (int i = 0; i < g.bands; ++i) {
            row[i].active = mode == 1   ? b.get() != 0
                            : mode == 3 ? all || ((i & 1) ? row[i - 1].active : b.get() != 0)
                                        : mode == 2;
        }
    }
    if (mode == 3) {
        bool time = grid.size() > 1 && b.get();
        for (size_t i = 0; i < p.size(); ++i) {
            auto& row = p[i];
            for (size_t j = 0; j < row.size(); j += 2)
                if (row[j].active) {
                    int prev = time && i && row.size() == p[i - 1].size() ? p[i - 1][j].alpha
                               : j                                        ? row[j - 2].alpha
                                                                          : 0;
                    row[j].alpha = prev + huffman<tables::asf>(b, 0) - 60;
                    if (j + 1 < row.size()) row[j + 1].alpha = row[j].alpha;
                }
        }
    }
    return p;
}

void element(Bits& b, int length, int count, Noise* rng, std::vector<Channel>& out) {
    if (count == 1) require(!b.get(), "unsupported spectral frontend");
    if (count == 2 && !b.get()) {
        auto left = layout(b, length), right = layout(b, length);
        out.push_back(spectrum(b, left, rng));
        out.push_back(spectrum(b, right, rng));
        return;
    }
    auto grid = layout(b, length);
    int selector = count == 3 || count == 5 ? b.get(4) : 0;
    require(selector < 12, "invalid channel matrix");
    std::vector<Parameters> params;
    int pairs = count == 3 ? 2 : count == 2 ? 1 : count == 1 ? 0 : count;
    for (int i = 0; i < pairs; ++i) params.push_back(stereo(b, grid));
    size_t start = out.size();
    for (int i = 0; i < count; ++i) out.push_back(spectrum(b, grid, rng));
    if (!pairs || !rng) return;
    // Table 178 expressed as two ordered rotations. Tables 179 and 180
    // extend the same pairwise operation to the surround channels.
    constexpr int order[][4] = {{0, 1, 0, 2}, {1, 0, 1, 2}, {0, 2, 0, 1}, {1, 2, 0, 2},
                                {0, 2, 1, 2}, {2, 1, 0, 1}, {1, 0, 2, 0}, {0, 1, 2, 1},
                                {2, 0, 1, 0}, {2, 1, 2, 0}, {2, 0, 2, 1}, {1, 2, 1, 0}};
    int window = 0;
    for (size_t i = 0; i < grid.size(); ++i) {
        const auto& g = grid[i];
        for (int j = 0; j < g.bands; ++j) {
            auto mix = [&](int pair, int a, int c) {
                auto p = params[pair][i][j];
                if (!p.active) return;
                double gain = .1 * p.alpha;
                for (int w = window; w < window + g.windows; ++w) {
                    auto& left = out[start + a][w].spectrum;
                    auto& right = out[start + c][w].spectrum;
                    for (int k = g.offsets[j]; k < g.offsets[j + 1]; ++k) {
                        double u = left[k], v = right[k];
                        left[k] = (1 + gain) * u + v;
                        right[k] = (1 - gain) * u - v;
                    }
                }
            };
            if (count == 2)
                mix(0, 0, 1);
            else if (count == 4) {
                mix(0, 0, 1);
                mix(1, 2, 3);
                mix(2, 0, 2);
                mix(3, 1, 3);
            } else {
                auto row = order[selector];
                mix(0, row[0], row[1]);
                mix(1, row[2], row[3]);
                if (count == 5) {
                    mix(2, 3, 4);
                    mix(3, 0, 3);
                    mix(4, 1, 4);
                }
            }
        }
        window += g.windows;
    }
}
}  // namespace
Bits audio_bits(Bytes data) {
    Bits b(data);
    size_t size = b.get(15);
    if (b.get()) size += size_t(b.var(7)) << 15;
    require(size <= b.left() / 8, "invalid audio size");
    return Bits(data.subspan(b.pos() / 8, size));
}
CoreFrame decode_core(Bits& b, const Toc& toc, const Stream& s, Config& config, bool reconstruct) {
    CoreFrame frame;
    int n = toc.clock.length;
    Noise generator(toc.sequence);
    auto* rng = reconstruct ? &generator : nullptr;
    if (s.fixed)
        require(!b.get(3), "unsupported static downmix codec");
    else {
        if (b.get()) b.skip(s.inputs);
        frame.extension = b.get() != 0;
        if (frame.extension) {
            if (s.iframe)
                config = {b.get(), b.get(3), b.get(2), b.get(), b.get(),
                          b.get(), b.get(),  b.get(2), b.get(), b.get(2)};
            frame.config = config;
            if (s.inputs <= 5) {
                frame.sync = s.inputs > 1 && b.get();
                frame.compand.resize(frame.sync ? 1 : s.inputs);
                for (auto& flag : frame.compand) flag = b.get();
                if (std::find(frame.compand.begin(), frame.compand.end(), 0) != frame.compand.end())
                    frame.average = b.get() != 0;
            }
        }
    }
    auto& channels = frame.channels;
    if (s.lfe) channels.push_back(spectrum(b, layout(b, n, true), rng));
    auto read = [&](int count) { element(b, n, count, rng, channels); };
    if (s.fixed) {
        int mode = b.get(2);
        if (mode == 0 || mode == 2) {
            if (!mode) {
                bool swap = b.get() != 0;
                read(2);
                read(2);
                if (swap) std::swap(channels[s.lfe + 1], channels[s.lfe + 2]);
            } else
                read(4);
            read(1);
            std::rotate(channels.end() - 3, channels.end() - 1, channels.end());
        } else if (mode == 1) {
            read(3);
            read(2);
        } else
            read(5);
    } else {
        int left = s.inputs;
        while (left >= 4 || left == 2) {
            read(2);
            left -= 2;
        }
        if (left == 3 && b.get())
            read(3);
        else if (left) {
            if (left == 3) read(2);
            read(1);
        }
    }
    return frame;
}
}  // namespace dekophony::ac4::detail
