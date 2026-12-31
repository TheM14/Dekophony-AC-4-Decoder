#pragma once
#include "syntax.h"
namespace dekophony::ac4::detail {
struct Block {
    int length = 0, lines = 0;
    Reals spectrum;
};
using Channel = std::vector<Block>;
struct Config {
    int quant = 0, start = 0, stop = 0, scale = 0, interp = 0, preflat = 0, limiter = 0, noise = 0,
        env = 0, res = 0;
    bool operator==(const Config&) const = default;
};
struct CoreFrame {
    std::vector<Channel> channels;
    bool extension = false, sync = false, average = false;
    Ints compand;
    Config config;
};
Bits audio_bits(Bytes data);
CoreFrame decode_core(Bits& b, const Toc& toc, const Stream& s, Config& config,
                      bool reconstruct = true);
}  // namespace dekophony::ac4::detail
