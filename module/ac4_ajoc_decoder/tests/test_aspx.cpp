#include "bit_writer.h"
#include "core/aspx.h"
#include "core/aspx_tables.h"
#include <iostream>

using namespace dekophony::ac4;
using namespace dekophony::ac4::detail;
using dekophony::ac4::test::Writer;

namespace {
struct Row {
    int value;
    bool time = false;
    int last_delta = 0;
};
struct ChannelData {
    std::array<Row, 4> signal = {{{22}, {22}, {22}, {22}}};
    std::array<Row, 2> noise = {{{7}, {7}}};
};

// Four equal signal intervals and two noise intervals. The 28..44 grid
// has eight high-resolution groups and one noise group.
Extension parse(SpxParser& parser, const ChannelData& left, const ChannelData* right = nullptr,
                bool balance = false, int quant = 0, bool truncate = false) {
    Writer w;
    auto framing = [&] { w.put(0b0101, 4); };
    Stream s;
    s.inputs = right ? 2 : 1;
    s.iframe = parser.state[0].xover < 0;
    if (s.iframe) w.put(0, 3);  // crossover
    framing();
    if (right) {
        w.put(balance);
        if (!balance) framing();
    }
    for (auto ch : {&left, right}) {
        if (!ch) continue;
        for (auto row : ch->signal) w.put(row.time);
        for (auto row : ch->noise) w.put(row.time);
    }
    w.put(0, right ? (balance ? 6 : 8) : 5);  // inverse filtering, tones, FIC and TIC
    auto rows = [&](const auto& data, int book, int bands) {
        for (auto row : data) {
            w.symbol(tables::aspx[book + (row.time ? 2 : 0)], row.value);
            for (int j = 1; j < bands; ++j) {
                int delta = j == bands - 1 ? row.last_delta : 0;
                w.symbol(tables::aspx[book + (row.time ? 2 : 1)], row.time ? row.value : delta);
            }
        }
    };
    rows(left.signal, 6 * quant, 8);
    if (right) rows(right->signal, 6 * quant + 3 * balance, 8);
    rows(left.noise, 12, 1);
    if (right) rows(right->noise, 12 + 3 * balance, 1);
    if (truncate) w.data.pop_back();
    Bits b(w.data);
    CoreFrame frame;
    frame.extension = true;
    frame.config = {quant, 4, 3, 1, 1, 0, 1, 0, 1, 0};
    auto ext = parser.parse(b, frame, {}, s, Model::Analytic);
    require(b.pos() == w.bit, "A-SPX envelope length");
    return ext;
}

void check_limits() {
    for (int q : {0, 1}) {
        for (bool noise : {false, true}) {
            for (bool pan : {false, true}) {
                // The balance codebook carries half the reconstructed index.
                int lo = noise ? 0 : (q ? -12 : -24) / (pan ? 2 : 1);
                int hi = noise ? (pan ? 12 : 29) : (pan ? 24 : 70) / (q ? 2 : 1);
                for (int v : {lo - 1, lo, hi, hi + 1}) {
                    SpxParser parser;
                    ChannelData left, right;
                    right.signal.fill({6});
                    right.noise.fill({6});
                    auto& target = pan ? right : left;
                    Row* data = noise ? target.noise.data() : target.signal.data();
                    data[0] = {v > 0 ? 1 : 0};
                    data[1] = {v - data[0].value, true};
                    auto ext = parse(parser, left, &right, true, q);
                    for (const auto& e : ext.channels) {
                        const auto& rows = noise ? e.ratio : e.signal;
                        require(!rows[0].empty() && rows[1].empty() == (v < lo || v > hi),
                                "A-SPX reconstructed index boundary");
                        if (!noise) require(!rows[2].empty(), "independent row after bad balance");
                    }
                }
            }
        }
    }
}

void check_references() {
    // One bad band invalidates the row, including a dependent row that
    // would otherwise have referenced its valid prefix.
    ChannelData data;
    data.signal = {{{22, false, 48}, {22, false, 49}, {0, true}, {22, false, -46}}};
    SpxParser frequency;
    auto rows = parse(frequency, data).channels.front().signal;
    require(!rows[0].empty() && rows[1].empty() && rows[2].empty() && !rows[3].empty(),
            "A-SPX frequency accumulation and refresh");

    SpxParser parser;
    ChannelData left, right;
    left.signal[3] = {49, true};  // 22 + 49 exceeds 70
    auto ext = parse(parser, left, &right);
    require(ext.channels[0].signal[3].empty() && !ext.channels[1].signal[3].empty(),
            "independent A-SPX channel lost");
    auto saved = parser;
    left = {};
    left.signal[0] = {-49, true};
    left.noise[0] = {0, true};
    left.noise[1] = {23, true};  // 7 + 23 exceeds 29
    ext = parse(parser, left, &right);
    const auto& e = ext.channels[0];
    require(e.signal[0].empty() && !e.signal[1].empty() && !e.ratio[0].empty() && e.ratio[1].empty(),
            "A-SPX signal and noise history crossed");
    left = {};
    left.signal[0] = {0, true};
    left.noise[0] = {-1, true};
    ext = parse(parser, left, &right);
    require(!ext.channels[0].signal[0].empty() && ext.channels[0].ratio[0].empty() &&
                !ext.channels[0].ratio[1].empty(), "lost A-SPX noise reference");
    bool rejected = false;
    try {
        parse(saved, left, &right, false, 0, true);
    } catch (const dekophony::Status& s) {
        rejected = s.code() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED;
    }
    require(rejected, "lost A-SPX reference concealed truncated syntax");
}

void check_balance_switch() {
    SpxParser parser;
    ChannelData level, pan;
    pan.signal.fill({12});
    pan.signal[3] = {13, true};  // 2 * (12 + 13) exceeds 48
    auto coupled = parse(parser, level, &pan, true);
    for (const auto& ch : coupled.channels)
        require(ch.signal[3].empty(), "balance failure did not affect the pair");
    // The level was still valid. After uncoupling only the former balance
    // channel needs a new reference, and a frequency row supplies it.
    level.signal[0] = pan.signal[0] = {0, true};
    auto separate = parse(parser, level, &pan);
    require(!separate.channels[0].signal[0].empty() && separate.channels[1].signal[0].empty() &&
                !separate.channels[1].signal[1].empty(), "A-SPX balance transition");
}

void check_intervals() {
    SpxParser parser;
    auto good = parse(parser, {}).channels.front();
    ChannelData data;
    data.signal[1] = {49, true};
    data.signal[2] = {-49, true};  // still needs a valid predecessor
    auto bad = parse(parser, data).channels.front();
    require(bad.signal[1].empty() && bad.signal[2].empty(), "dependent A-SPX signal survived");
    // An uneven interval tests both the four-slot sine and 512-value noise clocks.
    good.borders = bad.borders = {0, 6, 14, 20, 32};
    SpxWorkspace work;
    SpxRenderer normal, damaged;
    auto render = [&](SpxRenderer& renderer, const Envelope& e) {
        Subbands q(38);
        for (auto& slot : q) {
            slot[0] = 1;
            slot[28] = 2;
        }
        renderer.extend(q, &e, {}, {}, Model::Analytic, false, work);
        return q;
    };
    auto a = render(normal, good), b = render(damaged, bad);
    for (int t = 0; t < 32; ++t) {
        require(a[t][28] != Complex(2) && b[t][0] == Complex(1), "A-SPX pilot");
        if (t >= 6 && t < 20)
            require(b[t][28] == Complex(2), "damaged interval replaced core audio");
        else
            require(a[t] == b[t], "A-SPX recovery changed a valid interval");
    }
    require(normal.noise == damaged.noise && normal.sine == damaged.sine &&
                render(normal, good) == render(damaged, good), "A-SPX generator phase after recovery");

    // A missing second noise row affects two signal intervals, including the
    // deferred slots. The first row in the next packet can still be valid.
    data = {};
    data.noise[1] = {23, true};
    bad = parse(parser, data).channels.front();
    good.borders = bad.borders = {0, 8, 16, 24, 34};
    a = render(normal, good);
    b = render(damaged, bad);
    for (int t = 0; t < 32; ++t)
        require(t < 16 ? a[t] == b[t] : b[t][28] == Complex(2), "A-SPX noise interval");
    good.borders = {2, 8, 16, 24, 32};
    a = render(normal, good);
    b = render(damaged, good);
    require(a[0][28] != Complex(2) && b[0][28] == Complex(2) && b[1][28] == Complex(2) &&
                std::equal(a.begin() + 2, a.end(), b.begin() + 2), "A-SPX tail after loss");
}
}  // namespace

int main() {
    try {
        check_limits();
        check_references();
        check_balance_switch();
        check_intervals();
    } catch (const dekophony::Status& s) {
        std::cerr << s.message() << '\n';
        return 1;
    }
}
