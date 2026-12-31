#pragma once
#include "asf.h"
#include "dekophony/ac4_ajoc_decoder.h"
#include <complex>
namespace dekophony::ac4::detail {
using Complex = std::complex<double>;
using Slot = std::array<Complex, 64>;
using Subbands = std::vector<Slot>;
using Bank = std::vector<Subbands>;
using ac4::Model;
const Slot& carrier();
struct AnalysisWorkspace {
    Reals time;
    std::vector<Complex> spectrum, modulation;
    const Reals& imdct(const Block& block, int m);
    void analyse(std::span<const double> pcm, int m, std::span<Slot> output);
};
struct Analysis {
    int bands = 0, pending = 0, elapsed = 0, previous = 0;
    double edge = 0;
    Reals overlap, history;
    void process(Clock clock, const Channel* channel, int crossover, bool lfe, Model model,
                 std::span<Slot> output, AnalysisWorkspace& work);
};
struct Synthesis {
    std::array<std::array<double, 128>, 10> history{};
    int index = 0;
    Reals process(const Subbands& input, double gain);
};
}  // namespace dekophony::ac4::detail
