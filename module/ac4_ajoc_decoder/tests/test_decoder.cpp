#include "bit_writer.h"
#include "core/aspx.h"
#include "core/asf_tables.h"
#include "core/aspx_tables.h"
#include "core/qwin.h"
#include "core/kaiser.h"
#include "ajoc/ajoc_tables.h"
#include "ajoc/oamd.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
using namespace dekophony::ac4::detail;
using dekophony::ac4::test::Writer;

namespace {
void check_kaiser() {
    require(window_i0_series(0) == 1. && std::abs(window_i0_series(12) - 18948.92534929631) < 1e-10,
            "Kaiser window scale");
#ifdef __cpp_lib_math_special_functions
    const double peak = 6 * std::acos(-1.);
    const double reference = std::cyl_bessel_i(0., peak), series = window_i0_series(peak);
    for (int i = 0; i <= 1024; ++i) {
        const double x = peak * i / 1024;
        require(std::abs(window_i0_series(x) / series - std::cyl_bessel_i(0., x) / reference) < 1e-13,
                "normalized Kaiser window");
    }
#endif
}

// Evaluate the reset addresses at draw n without stepping the generator.
double noise_at(int sequence, int n) {
    int64_t pos = 255 * (sequence % 256) + n;
    auto a = pos % 255, b = pos / 255;
    auto current = a * (a + 1) / 2 + 32386 * b;
    auto state = ((a + 1) * (a + 2 + 2 * b) + 255 * b * (255 + b)) / 2;
    return tables::snf[current % 256] + tables::snf[state % 256];
}

CoreFrame noise_frame(int sequence, const Ints& codes) {
    Writer w;
    auto spectrum = [&](const Ints& bands) {
        // One section per band. A negative code selects a unit-power reference.
        for (int code : bands) w.put((code < 0) << 5, 9);
        int references = 0;
        for (size_t i = 0; i < bands.size(); ++i) {
            if (bands[i] >= 0) continue;
            ++references;
            for (int k = tables::sfb2048[i]; k < tables::sfb2048[i + 1]; k += 4)
                w.symbol(tables::ASF_HCB_1, 80);  // four +1 coefficients
        }
        w.put(100, 8);
        for (int i = 1; i < references; ++i) w.symbol(tables::ASF_HCB_SCALEFAC, 60);
        w.put(1);
        for (int code : bands)
            if (code >= 0) w.symbol(tables::ASF_HCB_SNF, code);
    };
    w.put(0, 2);
    w.put(2, 3);
    spectrum({-1, 17});  // four draws in the LFE before the stereo pair
    w.put(3, 2);         // shared long window
    w.put(int(codes.size()), 6);
    w.put(0, 2);  // no stereo prediction
    spectrum(codes);
    spectrum(codes);
    Stream stream;
    stream.inputs = 2;
    stream.lfe = true;
    Toc toc;
    toc.sequence = sequence;
    Config config;
    Bits b(w.data), scan(w.data);
    auto frame = decode_core(b, toc, stream, config);
    decode_core(scan, toc, stream, config, false);
    require(scan.pos() == w.bit && b.pos() == w.bit, "noise fill scan length");
    return frame;
}

void check_noise_sequence() {
    Ints codes(32, 17);
    codes[0] = -1;
    codes[2] = 0;
    for (int seed : {0, 1, 255, 256, 1020}) {
        auto frame = noise_frame(seed, codes);
        int draw = 0;
        for (int k = 4; k < 8; ++k)
            require(frame.channels[0][0].spectrum[k] == noise_at(seed, draw++), "LFE noise fill");
        for (int ch : {1, 2}) {
            const auto& spectrum = frame.channels[ch][0].spectrum;
            for (int k = 4; k < tables::sfb2048[32]; ++k) {
                double expected = k >= 8 && k < 12 ? 0. : noise_at(seed, draw++);
                require(spectrum[k] == expected, "noise fill sequence or channel order");
            }
        }
    }
}

void check_noise_level() {
    auto check = [](const Ints& codes, const Ints& steps) {
        auto frame = noise_frame(1, codes);
        const auto& spectrum = frame.channels[1][0].spectrum;
        int draw = 4;  // LFE
        for (size_t i = 0; i < codes.size(); ++i) {
            for (int k = tables::sfb2048[i]; k < tables::sfb2048[i + 1]; ++k) {
                double expected = codes[i] < 0 ? 1. : 0.;
                if (codes[i] > 0) expected = noise_at(1, draw++) * std::exp2(.5 * steps.at(i));
                require(spectrum[k] == expected, "noise fill gain or differential history");
            }
        }
    };
    // Accumulate to +64, skip one band and return via +56 and +48.
    // The first nonempty band supplies the initial reference and resets the sum.
    Ints codes(16, 21), steps;
    for (int i = 1; i <= 14; ++i) steps.push_back(4 * i);
    codes.insert(codes.end(), {0, 9, 9, -1, 17});
    steps.insert(steps.end(), {56, 56, 0, 56, 48, 0, 0});
    check(codes, steps);
    // Reach -80. It takes five +4 steps to rise above the floor again.
    check({-1, 1, 1, 1, 1, 1, 21, 21, 21, 21, 21},
          {0, -16, -32, -48, -64, -64, -64, -64, -64, -64, -60});
}

void check_spx_workspace() {
    SpxWorkspace work;
    Slot residue;
    residue.fill({3, 4});
    work.source.assign(42, residue);
    work.high.assign(38, residue);
    Envelope e;
    auto grid = std::make_shared<Grid>();
    grid->a = grid->x = 4;
    grid->z = 7;
    grid->high = grid->limits = {4, 7};
    grid->source.fill(-1);
    grid->source[4] = grid->source[5] = 0;
    e.grid = grid;
    e.borders = {0, 34};
    e.resolution = {1};
    e.mode = e.tones = e.fic = {0};
    e.tic.resize(16);
    e.tic[0] = 1;
    e.signal = {{4}};
    e.ratio = {{0}};
    Subbands q(38);
    q[0][4] = 12;
    q[2][0] = q[32][0] = 1;
    SpxRenderer renderer;
    renderer.extend(q, &e, {}, {}, Model::Analytic, false, work);
    require(q[0][4] == Complex(12) && renderer.noise == 34 * 3, "TIC generator clock");
    require(q[2][4] != Complex{} && q[2][6] == Complex{}, "short patch retained energy");
    for (const auto& row : renderer.low) require(row == Slot{}, "A-SPX history suffix");
    Subbands next(38);
    renderer.extend(next, nullptr, {}, {}, Model::Analytic, false, work);
    require(next[0][4] == q[2][4] && next[0][6] == Complex{}, "A-SPX tail delivery");
}

void check_ramp(bool snap, bool enabled, int remaining) {
    constexpr int slots = 11, bands = 45;
    Subbands source(slots), expected(slots);
    for (int t = 0; t < slots; ++t) {
        source[t].fill({t / 7., -.1});
        expected[t].fill({.3, -.25});
    }
    auto actual = expected;
    Ramp ramp;
    ramp.value.fill(.9);
    Gains target{};
    std::fill_n(target.begin(), 31, -.4);
    ramp.arm(target, 13);
    auto reference = ramp;
    for (int t = 0; t < slots; ++t) {
        if (snap && t + 1 == remaining) {
            reference.value = target;
            reference.active = 31;
        } else if (t < remaining)
            for (int k = 0; k < 64; ++k) reference.value[k] += reference.slope[k];
        if (enabled)
            for (int k = 0; k < std::min(reference.active, bands); ++k)
                expected[t][k] += reference.value[k] * source[t][k];
    }
    ramp.mix(source.data(), enabled ? actual.data() : nullptr, slots, remaining, snap, bands);
    require(actual == expected && ramp.value == reference.value && ramp.active == reference.active,
            "ramp changed a gain, muted band or disabled branch");
}

void check_mixing(bool inclusive) {
    constexpr int slots = 13;
    Bank signal(2, Subbands(slots));
    for (int t = 0; t < slots; ++t) {
        signal[0][t].fill(Complex(t - 1, .5));
        signal[1][t].fill(Complex(2 - t, t));
    }
    Rebuilder batched, single;
    Bank block, one;
    for (int frame = 0; frame < 3; ++frame) {
        Mixing matrix{2, 1, {1, frame != 1}, {}};
        for (int slot : {3, 10}) {
            Target p{slot, 9, {Gains{}, Gains{}}, {Gains{}, Gains{}}, {}};
            p.dry[0].fill(.5);
            if (slot == 3) std::fill_n(p.dry[1].begin(), 42, .25);
            p.wet[0].fill(-.3);
            if (!frame) p.wet[1].fill(.2);
            p.project(2, 1, 2);
            matrix.points.push_back(p);
        }
        batched.render(signal, matrix, slots, false, true, 50, Model::Analytic, inclusive, block);
        for (int t = 0; t < slots; ++t) {
            Mixing step{2, 1, matrix.enabled, {}};
            for (auto p : matrix.points)
                if (p.slot == t) {
                    p.slot = 0;
                    step.points.push_back(p);
                }
            Bank in{{signal[0][t]}, {signal[1][t]}};
            single.render(in, step, 1, false, true, 50, Model::Analytic, inclusive, one);
            require(block[0][t] == one[0][0], "mixing crossed an update or a frame boundary");
        }
    }
}
template <auto& books>
void check_prefixes() {
    for (int book = 0; book < int(std::size(books)); ++book) {
        auto visit = [&](auto& recurse, int node, uint64_t code, unsigned length) -> void {
            if (node >= 0) {
                for (int bit : {0, 1})
                    recurse(recurse, books[book][node + bit], 2 * code + bit, length + 1);
                return;
            }
            for (unsigned offset = 0; offset < 8; ++offset) {
                std::array<uint8_t, 8> bytes{};
                for (unsigned j = 0; j < length; ++j) {
                    int bit = (code >> (length - 1 - j)) & 1;
                    bytes[(offset + j) / 8] |= uint8_t(bit << (7 - (offset + j) % 8));
                }
                Bits b(bytes);
                b.skip(offset);
                require(huffman<books>(b, book) == node + 512 && b.pos() == offset + length,
                        "Huffman prefix or length mismatch");
            }
        };
        visit(visit, 0, 0, 0);
    }
}
}  // namespace

int main(int argc, char** argv) {
    try {
        check_kaiser();
        check_noise_sequence();
        check_noise_level();
        check_spx_workspace();
        for (int remaining = 0; remaining <= 13; ++remaining)
            for (bool snap : {false, true})
                for (bool enabled : {false, true}) check_ramp(snap, enabled, remaining);
        check_mixing(true);
        check_mixing(false);
        check_prefixes<tables::asf>();
        check_prefixes<tables::aspx>();
        check_prefixes<tables::ajoc>();
        const uint8_t suffix[] = {1};
        Bits last(suffix);
        last.skip(7);
        require(huffman<tables::asf>(last, 0) == 60 && last.left() == 0, "short Huffman suffix");
        bool truncated = false;
        try {
            huffman<tables::asf>(last, 0);
        } catch (const dekophony::Status& s) {
            truncated = s.code() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED;
        }
        require(truncated, "accepted a missing Huffman code");
        for (int rate = 0; rate < 14; ++rate) {
            constexpr int lengths[] = {1920, 1920, 2048, 1536, 1536, 960, 960,
                                       1024, 768,  768,  512,  384,  384, 2048};
            constexpr int delays[] = {288,  288, 352, 96,   96,  960, 960,
                                      1056, 672, 672, 1312, 864, 864, 352};
            require(Clock{rate, lengths[rate]}.pcm_delay() == delays[rate], "wrong PCM delay");
        }
        Reals impulse(64 * 41);
        impulse[9 * 64] = 1;
        Subbands analysis(32);
        AnalysisWorkspace transforms;
        transforms.analyse(impulse, 64, analysis);
        auto wave = Synthesis{}.process(analysis, 1);
        require(std::max_element(wave.begin(), wave.end()) - wave.begin() == 577, "QMF clock");
        // Excite both halves of each 128-sample row. The prototype indices
        // differ by 64 even when the two inputs have identical amplitudes.
        Reals probe(640);
        for (int j = 13; j < 640; j += 64) probe[639 - j] = 1;
        Subbands response(1);
        transforms.analyse(probe, 64, response);
        for (int k = 0; k < 64; ++k) {
            Complex expected{};
            for (int j = 13; j < 640; j += 64) {
                double angle = std::acos(-1.) * (k + .5) * (j % 128 - .5) / 64;
                expected += tables::qwin[j] * std::polar(1., angle);
            }
            require(std::abs(response[0][k] - expected) < 1e-12, "QMF analysis window");
        }
        transforms.analyse(Reals(320), 32, response);
        require(response[0] == Slot{}, "narrow analysis retained previous high bands");
        for (int m : {8, 16, 32, 48, 64}) {
            Block block{1920, 1, Reals(1920)};
            block.spectrum[0] = 1920;
            auto result = transforms.imdct(block, m);
            int n = 1920 * m / 64;
            for (int j = 0; j < 2 * n; ++j)
                require(
                    std::abs(result[j] - std::cos(std::acos(-1.) / n * (j + .5 + n / 2) * .5)) < 1e-11,
                    "IMDCT scale");
        }
        // Exercise plan reuse with non-zero data, then a silent block. No
        // transformed tail from a previous convolution may enter the next.
        for (int n : {1536, 1920, 2048}) {
            Block block{n, 1, Reals(n)};
            block.spectrum[0] = 1;
            auto x = transforms.imdct(block, 48);
            block.spectrum[0] = 0;
            auto silent = transforms.imdct(block, 48);
            block.spectrum[0] = 1;
            require(std::all_of(silent.begin(), silent.end(), [](double s) { return s == 0; }) &&
                        x == transforms.imdct(block, 48),
                    "IMDCT retained convolution history");
        }
        // Both produce a 512-line transform, with different coded block scales.
        Block wide{1024, 1, Reals(1024)}, narrow{512, 1, Reals(512)};
        wide.spectrum[0] = 1024;
        narrow.spectrum[0] = 512;
        const auto scaled = transforms.imdct(wide, 32);
        require(scaled == transforms.imdct(narrow, 64) && scaled == transforms.imdct(wide, 32),
                "IMDCT rotation scale reused across bandwidths");
        // A direct (non-FFT) short transform accumulates into the same storage.
        Block short_block{120, 1, Reals(120)};
        short_block.spectrum[0] = 1;
        transforms.imdct(short_block, 48);
        short_block.spectrum[0] = 0;
        require(transforms.imdct(short_block, 48) == Reals(180), "short IMDCT retained samples");
        Config cfg;
        Extension disabled;
        disabled.sync = true;
        disabled.compand = {0};
        disabled.channels.resize(2);
        disabled.channels[0].borders = {0, 2};
        disabled.channels[1].borders = {0, 3};
        Bank silent(2, Subbands(3));
        bool mismatched = false;
        try {
            compand(silent, 0, disabled, Model::Analytic);
        } catch (const dekophony::Status&) {
            mismatched = true;
        }
        require(mismatched, "disabled companding lost interval validation");
        cfg.scale = 1;
        cfg.start = 2;
        cfg.noise = 2;
        for (int stop = 0; stop <= 7; ++stop) {
            cfg.stop = stop;
            auto grid = frequency(cfg, 1);
            require(grid.limits.back() == grid.z, "short patch coverage");
        }
        SpxRenderer spx;
        SpxWorkspace work;
        Subbands q(38);
        q[0][51] = {1, 2};
        spx.tail.resize(1);
        spx.tail[0].replace.set(51);
        spx.tail[0].add.set(51);
        spx.tail[0].values[51] = {2, 1};
        spx.extend(q, nullptr, cfg, {}, Model::Analytic, false, work);
        spx.extend(q, nullptr, cfg, {}, Model::Analytic, false, work);
        require(q[0][51] == Complex(3, 3), "extension tail consumed twice");
        Target point;
        point.dry.resize(1);
        point.dry[0].fill(-2);
        point.wet.resize(1);
        point.wet[0].fill(-.5);
        point.project(1, 1, 1);
        require(point.projection.front()[0] == -1, "target projection");
        Mixing matrix{1, 1, {1}, {point}};
        Rebuilder rebuild;
        Bank bank(1, Subbands(1));
        bank.front().front().fill(1);
        Bank mixed;
        rebuild.render(bank, matrix, 1, false, false, 64, Model::Analytic, true, mixed);
        require(mixed[0][0][63] == Complex(-2), "inclusive ramp");
        for (int j = 0; j < 7; ++j) {
            Decorrelator filter;
            Slot x{};
            x.fill(1);
            for (int t = 0; t < 1024; ++t) {
                auto y = filter.process(j, x, Model::Analytic);
                if (t == 1023)
                    for (auto z : y) require(std::abs(z - Complex(1)) < 1e-12, "all-pass DC gain");
            }
        }
        const uint8_t packet[] = {0xac, 0x40, 0, 1, 42};
        Bytes input(packet);
        require(sync_payload(input).front() == 42 && input.empty(), "sync size");
        bool caught = false;
        try {
            sync_payload(input);
        } catch (const dekophony::Status&) {
            caught = true;
        }
        require(caught, "accepted truncated packet");
        if (argc > 1) {
            int files = 0;
            for (const auto& file : std::filesystem::directory_iterator(argv[1])) {
                if (file.path().extension() != ".ac4") continue;
                ++files;
                std::ifstream stream(file.path(), std::ios::binary);
                std::vector<uint8_t> bytes(std::istreambuf_iterator<char>{stream}, {});
                Bytes data(bytes);
                Levels levels;
                struct PathState {
                    Config config;
                    SpxParser parser;
                    Oamd state;
                    MatrixParser matrices;
                };
                std::map<std::pair<int, int>, PathState> paths;
                require(!data.empty(), "empty stream");
                while (!data.empty()) {
                    auto toc = parse_toc(sync_payload(data), levels, -31);
                    for (const auto& part : toc.streams) {
                        auto& [config, parser, state, matrices] = paths[{part.group, part.slot}];
                        auto bits = audio_bits(part.audio);
                        auto scan = bits;
                        auto previous = config;
                        auto core = decode_core(bits, toc, part, config);
                        auto header = decode_core(scan, toc, part, previous, false);
                        require(scan.pos() == bits.pos() && previous == config &&
                                    header.extension == core.extension && header.compand == core.compand,
                                "ASF scan diverged from decode");
                        auto control = parser.parse(bits, core, toc.clock, part, Model::Analytic);
                        Mixing mixing;
                        auto updates = state.parse(bits, part, toc.alternative, matrices, mixing);
                        require(bits.left() < 8, "A-JOC payload not fully consumed");
                        require(int(updates.at(0).states.size()) == part.outputs + part.lfe,
                                "OAMD object count");
                        for (auto& ch : control.channels)
                            require(ch.grid->limits.back() == ch.grid->z, "A-SPX limiter coverage");
                        require(int(core.channels.size()) == part.inputs + part.lfe,
                                "channel count mismatch");
                    }
                    require(!toc.streams.empty() && toc.streams.front().gain >= 0, "bad presentation");
                }
            }
            require(files > 0, "no AC-4 files");
        }
    } catch (const dekophony::Status& s) {
        std::cerr << s.message() << '\n';
        return 1;
    }
}
