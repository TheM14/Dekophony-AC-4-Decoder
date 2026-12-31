#include "filterbank.h"
#include <map>
#include <numbers>
#include "fft.h"
#include "kaiser.h"
#include "simd/simd.h"
#include "qwin.h"

namespace dekophony::ac4::detail {
namespace {
using namespace dekophony::hrtf::dsp;
using ComplexVector = std::vector<Complex>;
namespace simd = dekophony::hrtf::simd;
void multiply(Complex* out, const Complex* a, const Complex* b, size_t n) {
    simd::complex_multiply(reinterpret_cast<double*>(out), reinterpret_cast<const double*>(a),
                           reinterpret_cast<const double*>(b), n);
}
constexpr double pi = std::numbers::pi;
Complex phase(double x) {
    return std::polar(1., pi * x);
}
ComplexVector phases(int n, double scale, double bias = 0) {
    ComplexVector z(n);
    for (int i = 0; i < n; ++i) z[i] = phase(scale * (i + bias));
    return z;
}
// The 48-band analysis and short IMDCTs repeat the same non-radix-2
// lengths. Keep fft_any's chirp, convolution length and scaling order.
struct Bluestein {
    ComplexVector chirp, kernel, work;
    FftPlan forward, backward;

    explicit Bluestein(size_t n)
        : chirp(n),
          kernel(next_power_of_two(2 * n + 1)),
          work(kernel.size()),
          forward(kernel.size(), false),
          backward(kernel.size(), true) {
        for (size_t i = 0; i < n; ++i) {
            double angle = pi * double(i * i % (2 * n)) / double(n);
            chirp[i] = {std::cos(angle), std::sin(angle)};
            kernel[i] = std::conj(chirp[i]);
            if (i) kernel[kernel.size() - i] = kernel[i];
        }
        fft_radix2(&kernel, forward);
    }
    void apply(ComplexVector& x) {
        const auto n = x.size();
        multiply(work.data(), x.data(), chirp.data(), n);
        std::fill(work.begin() + n, work.end(), Complex{});
        fft_radix2(&work, forward);
        multiply(work.data(), work.data(), kernel.data(), work.size());
        fft_radix2(&work, backward);
        multiply(x.data(), work.data(), chirp.data(), n);
        for (auto& value : x) value /= double(n);
    }
};
void inverse(ComplexVector& x) {
    if (std::has_single_bit(x.size())) {
        static thread_local std::map<size_t, FftPlan> plans;
        fft_radix2(&x, plans.try_emplace(x.size(), x.size(), true).first->second);
    } else {
        static thread_local std::map<size_t, Bluestein> plans;
        plans.try_emplace(x.size(), x.size()).first->second.apply(x);
    }
}
Reals resize_centres(std::span<const double> in, int size, double left, double right, bool packed) {
    Reals result(size);
    int n = int(in.size());
    for (int i = 0; i < size; ++i) {
        double t = (i + .5) * n / size - .5;
        if (packed) {
            auto step = (int64_t(n) << 20) / size;
            t = double(step * i + step / 2) / 1048576. - .5;
        }
        int j = int(std::floor(t));
        double a = j < 0 ? left : in[j], b = j + 1 >= n ? right : in[j + 1];
        result[i] = a + (b - a) * (t - j);
    }
    return result;
}
const Reals& window(int n, int m) {
    static thread_local std::map<std::pair<int, int>, Reals> windows;
    auto& w = windows[{n, m}];
    if (!w.empty()) return w;
    int full = n * 64 / m;
    double alpha = full >= 1536 ? 3 : full >= 768 ? 4 : full >= 384 ? 4.5 : full >= 192 ? 5 : 6;
    double total = 0;
    for (int i = 0; i <= full; ++i) {
        double t = 2. * i / full - 1;
        total += window_i0(pi * alpha * std::sqrt(1 - t * t));
        if (i < full) w.push_back(total);
    }
    if (m < 64) total = w.back();
    for (auto& v : w) v = std::sqrt(v / total);
    if (m < 64) w = resize_centres(w, n, w.front(), w.back(), false);
    return w;
}
int choose(Analysis& state, int length, const Channel& channel, int crossover, bool lfe) {
    if (lfe) return 8;
    int largest = 0, scale = 1;
    for (auto& b : channel) largest = std::max(largest, b.length);
    while (largest * scale <= 1024) scale *= 2;
    int lines = largest * crossover / 64;
    for (auto& b : channel) lines = std::max(lines, b.lines * (largest / b.length));
    lines *= scale;
    const int family = largest * scale;
    int high = 64, low = 64;
    for (int d : family == 1536 ? std::array{1024, 704, 320} : std::array{1280, 864, 416})
        if (lines <= d) high -= 16;
    for (int a : {3 * family / 4, family / 2, family / 4})
        if (lines < a) low -= 16;
    if (!state.bands || state.bands < low) {
        state.pending = high;
        state.elapsed = 0;
        return !state.bands ? high : low;
    }
    int target = std::min(high, state.bands);
    if (state.pending != target || target == state.bands) {
        state.pending = target;
        state.elapsed = 0;
    } else
        state.elapsed += length;
    if (state.elapsed > (family == 1536 ? 2208 : family == 1920 ? 2784 : 2976)) {
        state.elapsed = 0;
        return target;
    }
    return state.bands;
}
struct Modulation {
    Reals w;
    ComplexVector pre, post;
    explicit Modulation(int m)
        : w(10 * m), pre(phases(2 * m, .5 / m)), post(phases(m, .5 / m - 1. / 64, .5)) {
        for (int i = 0; i < 10 * m; ++i) {
            int p = 64 * i / m;
            w[i] =
                std::lerp(tables::qwin[p], p == 639 ? 0 : tables::qwin[p + 1], (64 * i % m) / double(m));
        }
        for (auto& z : post) z *= 128;
        // Read each polyphase row in increasing PCM address order. Reverse
        // the accumulated row once, leaving the five additions in tap order.
        for (int j = 0; j < 10 * m; j += 2 * m)
            std::reverse(w.begin() + j, w.begin() + j + 2 * m);
    }
};
}  // namespace

const Slot& carrier() {
    static const Slot value = [] {
        Slot c;
        for (int k = 0; k < 64; ++k) c[k] = -phase((k + .5) / 128);
        return c;
    }();
    return value;
}
const Reals& AnalysisWorkspace::imdct(const Block& block, int m) {
    int n = block.length * m / 64, half = n / 2, q = n / 4;
    const auto& x = block.spectrum;
    require(n > 0 && n % 2 == 0 && std::all_of(x.begin() + n, x.end(), [](double a) { return a == 0; }),
            "core spectrum exceeds analysis bandwidth");
    auto& result = time;
    result.resize(2 * n);
    if (n % 8) {
        std::fill(result.begin(), result.end(), 0.);
        for (int i = 0; i < 2 * n; ++i)
            for (int j = 0; j < n; ++j)
                result[i] += x[j] * std::cos(pi / n * (i + .5 + half) * (j + .5)) / block.length;
        return result;
    }
    struct Rotations {
        ComplexVector pre, post;
        Rotations(int size, int length) : pre(phases(size / 2, 1. / size, .125)), post(pre) {
            const double scale = double(size / 2) / length;
            for (auto& phase : post) phase *= scale;
        }
    };
    // Equal transform sizes can have different coded block lengths and post scales.
    static thread_local std::map<std::pair<int, int>, Rotations> rotations;
    const auto& rotation =
        rotations.try_emplace(std::pair{n, block.length}, n, block.length).first->second;
    auto& z = spectrum;
    z.resize(half);
    for (int i = 0; i < half; ++i) z[i] = {x[n - 1 - 2 * i], x[2 * i]};
    multiply(z.data(), z.data(), rotation.pre.data(), half);
    inverse(z);
    multiply(z.data(), z.data(), rotation.post.data(), half);
    for (int i = 0; i < q; ++i) {
        result[2 * i] = z[q + i].imag();
        result[2 * i + 1] = -z[q - i - 1].real();
        result[half + 2 * i] = z[i].real();
        result[half + 2 * i + 1] = -z[half - i - 1].imag();
        result[n + 2 * i] = z[q + i].real();
        result[n + 2 * i + 1] = -z[q - i - 1].imag();
        result[n + half + 2 * i] = -z[i].imag();
        result[n + half + 2 * i + 1] = z[half - i - 1].real();
    }
    return result;
}
void AnalysisWorkspace::analyse(std::span<const double> pcm, int m, std::span<Slot> output) {
    static thread_local std::map<int, Modulation> banks;
    const auto& bank = banks.try_emplace(m, m).first->second;
    const int width = 2 * m;
    auto& z = modulation;
    z.resize(width);
    const auto taps = simd::kernels().qmf_analysis_taps;
    for (int t = 0; t < int(output.size()); ++t) {
        double sums[128]{};
        for (int j = 0; j < 5; ++j) {
            const auto* src = pcm.data() + (t + 8 - 2 * j) * m;
            const auto* w = bank.w.data() + j * width;
            if (width % 64 == 0) {
                // Each 64-band half uses a different window slice.
                for (int r = 0; r < width; r += 64) taps(sums + r, src + r, w + r, 1);
            } else
                for (int r = 0; r < width; ++r) sums[r] += src[r] * w[r];
        }
        for (int r = 0; r < width; ++r) z[r] = bank.pre[r] * sums[width - 1 - r];
        inverse(z);
        multiply(output[t].data(), z.data(), bank.post.data(), m);
        std::fill(output[t].begin() + m, output[t].end(), Complex{});
    }
}
void Analysis::process(Clock clock, const Channel* channel, int crossover, bool lfe, Model model,
                       std::span<Slot> output, AnalysisWorkspace& work) {
    const int m = channel ? choose(*this, clock.length, *channel, crossover, lfe) : bands;
    if (!m) {
        std::fill(output.begin(), output.end(), Slot{});
        return;
    }
    const int size = m * clock.slots(), delay = m * clock.pcm_delay() / 64;
    const bool packed = model == Model::Packed;
    if (m != bands) {
        Reals updated(size);
        if (previous) {
            // Unfold the previous right half on its own sample centres.
            int next = previous * m / bands, start = (int(overlap.size()) - previous) / 2,
                dest = (size - next) / 2;
            if (dest) {
                auto head = resize_centres(std::span(overlap).first(start), dest, history.back() * 32768,
                                           overlap[start], packed);
                std::copy(head.begin(), head.end(), updated.begin());
            }
            Reals folded(overlap.begin() + start, overlap.begin() + start + previous / 2);
            std::reverse(folded.begin(), folded.end());
            auto half = resize_centres(folded, next / 2, folded.front(), edge, packed);
            std::reverse_copy(half.begin(), half.end(), updated.begin() + dest);
            std::copy(half.begin(), half.end(), updated.begin() + dest + next / 2);
            previous = next;
        }
        overlap.swap(updated);
    }
    // Only a bandwidth change needs the first new sample before the old
    // delay line can be resampled. Otherwise append straight into history.
    const bool changing = bands && bands != m;
    if (!bands) history.resize(9 * m + delay);
    Reals pending_pcm;
    auto& pcm = changing ? pending_pcm : history;
    size_t write = pcm.size();
    pcm.resize(write + size);
    auto append = [&](const Block& block) {
        const auto& x = work.imdct(block, m);
        int n = int(x.size()) / 2;
        require(write + n <= pcm.size(), "ASF blocks exceed frame length");
        if (!previous) previous = n;
        int w = std::min(previous, n), start = (size - n) / 2, center = (size - w) / 2;
        const auto& win = window(w, m);
        for (int j = 0; j < w; ++j)
            overlap[center + j] = overlap[center + j] * win[w - j - 1] + x[(n - w) / 2 + j] * win[j];
        for (int j = center + w; j < std::max((size + n) / 2, (size + previous) / 2); ++j)
            overlap[j] = j < start + n ? x[j - start] : 0;
        for (int j = 0; j < n; ++j) pcm[write + j] = overlap[j] / 32768;
        write += n;
        std::copy_n(overlap.begin() + n, start, overlap.begin());
        std::copy(x.begin() + n, x.end(), overlap.begin() + start);
        std::fill(overlap.begin() + start + n, overlap.end(), 0.);
        edge = x[n - 1];
        previous = n;
    };
    if (channel) {
        for (const auto& block : *channel) append(block);
    } else
        append({clock.length, 0, Reals(clock.length)});
    require(write == pcm.size(), "incomplete ASF frame");
    if (changing) {
        int split = 9 * bands;
        auto past = resize_centres(std::span(history).first(split), 9 * m, history.front(),
                                   history[split], packed);
        auto fifo = resize_centres(std::span(history).subspan(split), delay, history[split - 1],
                                   pcm.front(), packed);
        past.reserve(past.size() + fifo.size() + size);
        past.insert(past.end(), fifo.begin(), fifo.end());
        past.insert(past.end(), pcm.begin(), pcm.end());
        history.swap(past);
    }
    bands = m;
    work.analyse(history, m, output);
    history.erase(history.begin(), history.begin() + size);
}
Reals Synthesis::process(const Subbands& input, double gain) {
    static const auto demod = phases(64, -255. / 128, .5), post = phases(128, 1. / 128);
    static const FftPlan plan(128, true);
    Reals pcm(input.size() * 64);
    const auto taps = simd::kernels().qmf_analysis_taps;
    size_t offset = 0;
    for (const auto& slot : input) {
        std::array<Complex, 128> z{};
        multiply(z.data(), slot.data(), demod.data(), 64);
        for (int k = 0; k < 64; ++k) z[k] *= 2 * gain;
        fft_radix2(&z, plan);
        auto& row = history[index];
        for (int r = 0; r < 128; ++r)
            row[r] = z[r].real() * post[r].real() - z[r].imag() * post[r].imag();
        for (int j = 0; j < 10; ++j) {
            const auto& tap = history[(index + 10 - j) % 10];
            taps(pcm.data() + offset, tap.data() + (j % 2) * 64, tables::qwin + j * 64, 1);
        }
        index = (index + 1) % 10;
        offset += 64;
    }
    return pcm;
}
}  // namespace dekophony::ac4::detail
