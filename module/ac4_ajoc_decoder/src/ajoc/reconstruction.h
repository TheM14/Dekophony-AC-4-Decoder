#pragma once
#include "core/filterbank.h"

namespace dekophony::ac4::detail {
using Gains = std::array<double, 64>;
struct Target {
    int slot = 0, duration = 1;
    std::vector<Gains> dry, wet, projection;
    void project(int inputs, int outputs, int count);
};
struct Mixing {
    int inputs = 0, objects = 0;
    Ints enabled;
    std::vector<Target> points;
};
struct MatrixParser {
    using Rows = std::vector<Ints>;
    std::vector<Rows> history, first;
    enum class WetColumns { Enabled, All };
    static bool has_disabled(Bits b);
    Mixing parse(Bits& b, int inputs, int outputs, bool expand = true,
                 WetColumns columns = WetColumns::Enabled);
};
struct Ramp {
    Gains value{}, slope{}, target{};
    int active = 0, target_bands = 0;
    void arm(const Gains& gains, int length, bool added = false);
    void mix(const Slot* x, Slot* out, int count, int remaining, bool snap, int bands);
};
struct Decorrelator {
    std::array<Slot, 15> input{};
    std::array<Slot, 7> output{};
    struct Transient {
        double peak = 0, smooth = 0, difference = 0;
    };
    std::array<Transient, 15> transient{};
    int xi = 0, yi = 0;
    Slot process(int branch, const Slot& x, Model model);
};
struct Rebuilder {
    int inputs = 0, remaining = 0, continuous = 0;
    std::vector<Ramp> dry, wet, projection;
    std::vector<Decorrelator> filters;
    void render(const Bank& q, const Mixing& m, int slots, bool lfe, bool fixed, int bands, Model model,
                bool inclusive, Bank& out);
};
}  // namespace dekophony::ac4::detail
