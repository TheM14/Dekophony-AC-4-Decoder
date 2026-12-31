#pragma once
#include <cmath>

namespace dekophony::ac4::detail {
// I0 for the KBD and sample-rate conversion windows (0 <= x <= 6 pi).
// All terms are positive. Beyond the peak they decrease monotonically.
inline double window_i0_series(double x) {
    double sum = 1., term = 1.;
    for (int k = 1; k <= 64; ++k) {
        const double ratio = x / (2 * k);
        term *= ratio * ratio;
        const double next = sum + term;
        if (next == sum) break;
        sum = next;
    }
    return sum;
}

inline double window_i0(double x) {
#ifdef __cpp_lib_math_special_functions
    return std::cyl_bessel_i(0., x);
#else
    return window_i0_series(x);
#endif
}
}  // namespace dekophony::ac4::detail
