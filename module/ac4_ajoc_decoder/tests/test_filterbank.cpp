#include "core/filterbank.h"
#include "core/qwin.h"
#include "simd/simd.h"
#include <iostream>
#include <numbers>
#include <string_view>

using namespace dekophony::ac4::detail;
namespace {
constexpr double pi = std::numbers::pi;

void check(double error, double& maximum) {
    require(std::isfinite(error), "non-finite filterbank output");
    maximum = std::max(maximum, error);
}

// Evaluate the modulated window directly, including the non-radix-2 48-band bank.
double analysis_error(AnalysisWorkspace& work) {
    double error = 0;
    for (int m : {64, 48, 32, 16, 8, 64}) {
        Reals pcm(12 * m);
        for (int i = 0; i < int(pcm.size()); ++i) pcm[i] = ((i * 37) % 97 - 48) / 128.;
        Subbands slots(3);
        work.analyse(pcm, m, slots);
        for (int t = 0; t < 3; ++t)
            for (int k = 0; k < 64; ++k) {
                Complex expected{};
                if (k < m)
                    for (int j = 0; j < 10 * m; ++j) {
                        int p = 64 * j / m, r = j % (2 * m);
                        double f = (64 * j % m) / double(m);
                        double w = (1 - f) * tables::qwin[p] + f * (p == 639 ? 0 : tables::qwin[p + 1]);
                        double angle = pi * (k + .5) * ((r + .5) / m - 1. / 64);
                        expected += pcm[(t + 10) * m - 1 - j] * w * std::polar(1., angle);
                    }
                check(std::abs(slots[t][k] - expected * (64. / m)), error);
            }
    }
    return error;
}

double synthesis_error() {
    double error = 0;
    Synthesis synthesis;
    std::array<std::array<double, 128>, 14> reference{};
    // Change the gain at a packet boundary and wrap the ten-slot history.
    for (int packet = 0; packet < 2; ++packet) {
        double gain = packet ? .375 : 1.25;
        Subbands input(7);
        for (int t = 0; t < 7; ++t) {
            int slot = packet * 7 + t;
            for (int k = 0; k < 64; ++k) {
                Complex value{((k + slot * 7) % 19 - 9) * .125, ((k * 13 + slot) % 23 - 11) * .0625};
                input[t][k] = value;
                for (int r = 0; r < 128; ++r) {
                    double angle = pi * (k + .5) * (2 * r - 255) / 128;
                    reference[slot][r] += (value * std::polar(gain / 64, angle)).real();
                }
            }
        }
        auto pcm = synthesis.process(input, gain);
        for (int t = 0; t < 7; ++t)
            for (int r = 0; r < 64; ++r) {
                int slot = packet * 7 + t;
                double expected = 0;
                for (int j = 0; j <= std::min(9, slot); ++j)
                    expected += tables::qwin[64 * j + r] * reference[slot - j][64 * (j % 2) + r];
                check(std::abs(pcm[t * 64 + r] - expected), error);
            }
    }
    return error;
}

double imdct_error(AnalysisWorkspace& work) {
    double error = 0;
    for (int m : {64, 48, 32, 16, 8}) {
        Block block{2048, 0, Reals(2048)};
        const int n = block.length * m / 64;
        const int bins[] = {0, 1, n / 3, n - 1};
        for (int k : bins) block.spectrum[k] = k % 2 ? -45. : 79.;
        const auto& time = work.imdct(block, m);
        for (int i = 0; i < 2 * n; ++i) {
            double expected = 0;
            for (int k : bins)
                expected += block.spectrum[k] * std::cos(pi / n * (i + .5 + n / 2) * (k + .5));
            check(std::abs(time[i] - expected / block.length), error);
        }
    }
    return error;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        namespace simd = dekophony::hrtf::simd;
        const auto* isa = simd::isa_name(simd::selected_isa());
        if (argc > 1) require(std::string_view(argv[1]) == isa, "requested SIMD path was not selected");
        AnalysisWorkspace work;
        double a = analysis_error(work), b = synthesis_error(), c = imdct_error(work);
        std::cout << isa << " maximum absolute errors, analysis " << a << ", synthesis " << b
                  << ", IMDCT " << c << '\n';
        require(std::max({a, b, c}) < 1e-11, "filterbank reference mismatch");
    } catch (const dekophony::Status& s) {
        std::cerr << s.message() << '\n';
        return 1;
    }
}
