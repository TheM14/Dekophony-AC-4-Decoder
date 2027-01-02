#pragma once
#include "syntax.h"

namespace dekophony::ac4::test {
struct Writer {
    std::vector<uint8_t> data;
    unsigned bit = 0;
    void put(int x, int width = 1) {
        for (int i = width - 1; i >= 0; --i) {
            if (!(bit % 8)) data.push_back(0);
            data.back() |= uint8_t(((x >> i) & 1) << (7 - bit % 8));
            ++bit;
        }
    }

    void symbol(const short* tree, int value) {
        auto visit = [&](auto& self, int node, int code, int width) -> bool {
            if (node < 0) {
                if (node + 512 != value) return false;
                put(code, width);
                return true;
            }
            return self(self, tree[node], 2 * code, width + 1) ||
                   self(self, tree[node + 1], 2 * code + 1, width + 1);
        };
        detail::require(visit(visit, 0, 0, 0), "missing test Huffman symbol");
    }
};
}  // namespace dekophony::ac4::test
