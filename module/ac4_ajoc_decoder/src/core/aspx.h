#pragma once
#include "filterbank.h"
#include <bitset>
#include <memory>

namespace dekophony::ac4::detail {
struct Grid {
    int a = 0, x = 0, z = 0, offset = 0;
    Ints high, low, noise, limits;
    std::array<int, 64> source;
};
Grid frequency(const Config& c, int xover);
struct Envelope {
    std::shared_ptr<const Grid> grid;
    Ints borders, resolution, mode, tones, fic, tic;
    int pointer = -1, mid = 0, quant = 0;
    bool reset = false;
    // An empty row keeps its interval but supplies no high-band replacement.
    std::vector<Reals> signal, ratio;
};
struct Extension {
    Config config;
    std::vector<Envelope> channels;
    Ints compand;
    bool sync = false, average = false;
};
struct SpxParser {
    struct History {
        int xover = -1, stop = 0;
        bool high = true, signal_lost = false, noise_lost = false;
        Ints signal, noise;
    };
    std::array<History, 16> state;
    std::array<std::shared_ptr<const Grid>, 8> grids;
    Config previous;
    Extension parse(Bits& b, const CoreFrame& frame, Clock clock, const Stream& s, Model model);
};
inline int input_index(int i, int count) {
    return count > 3 ? (i + count - 2 - count % 2) % count : i;
}
struct SpxWorkspace {
    Subbands source, high;
};
struct SpxRenderer {
    struct Tail {
        Slot values;
        std::bitset<64> replace, add;
    };
    std::vector<Tail> tail;
    std::array<Slot, 4> low{};
    std::array<double, 5> chirp{};
    Ints previous_mode;
    std::bitset<32> tones, last_tones;
    int noise = 0, sine = 0;
    bool attack = false, active = false;
    void extend(Subbands& q, const Envelope* env, const Config& config, Clock clock, Model model,
                bool preflat, SpxWorkspace& work);
};
void compand(Bank& q, int first, const Extension& control, Model model);
}  // namespace dekophony::ac4::detail
