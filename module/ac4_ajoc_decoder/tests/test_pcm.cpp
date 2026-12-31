#include "pipeline.h"
#include "input.h"
#include "foundation/fs_utf8.h"
#include <iostream>
#include <filesystem>
#include <fstream>

using namespace dekophony::ac4::detail;
namespace fs = std::filesystem;

int main(int argc, char** argv) {
    if (argc < 2) return 1;
    try {
        int files = 0;
        for (const auto& file : fs::directory_iterator(argv[1])) {
            if (file.path().extension() != ".ac4" && file.path().extension() != ".mp4") continue;
            ++files;
            auto input = open_input(dekophony::fs_utf8::from_path(file.path()));
            std::vector<uint8_t> bytes;
            Pipeline pipeline;
            std::ifstream reference;
            if (argc > 2) {
                auto path = fs::path(argv[2]) / file.path().stem();
                path += ".ref";
                reference.open(path, std::ios::binary);
                require(bool(reference), "cannot open PCM reference");
            }
            int64_t cursor = 0, compared = 0, at = 0;
            double error = 0, peak = 0;
            Reals expected;
            auto check = [&](const Planes& pcm) {
                // Fractional clocks are checked against the resampled reference
                // by test_frames. Here we inspect native synthesis samples.
                const auto clock = pipeline.clock;
                const bool converted = clock.sample(clock.length) != clock.length;
                if (converted && reference.is_open()) reference.close();
                const auto delay = clock.delay();
                const auto length = int64_t(pcm.front().size());
                auto boundary = [&](int64_t position) {
                    return position >= cursor + length - delay
                               ? length
                               : std::max<int64_t>(0, position - (cursor - delay));
                };
                const auto begin = converted ? boundary(0) : boundary(input->start);
                const auto stop = converted ? length : boundary(input->end);
                cursor += length;
                size_t index = 0;
                if (reference.is_open() && stop > begin) {
                    expected.resize((stop - begin) * (pcm.size() - !pipeline.lfe));
                    reference.read(reinterpret_cast<char*>(expected.data()),
                                   expected.size() * sizeof(double));
                    require(bool(reference), "short reference");
                }
                for (auto j = begin; j < stop; ++j) {
                    for (size_t channel = !pipeline.lfe; channel < pcm.size(); ++channel) {
                        double sample = pcm[channel][j];
                        require(std::isfinite(sample), "nonfinite object");
                        peak = std::max(peak, std::abs(sample));
                        if (reference.is_open()) {
                            const double value = expected[index++];
                            require(std::isfinite(value), "nonfinite reference");
                            if (std::abs(sample - value) > error) {
                                error = std::abs(sample - value);
                                at = compared;
                            }
                        }
                        ++compared;
                    }
                }
            };
            while (input->read(bytes)) {
                check(pipeline.decode(bytes).pcm);
                if (input->step)
                    require(input->step == pipeline.clock.sample(pipeline.clock.length), "track clock");
            }
            require(pipeline.frames > 0, "empty file");
            check(pipeline.drain());
            require(cursor == pipeline.frames * pipeline.clock.length + pipeline.clock.delay(),
                    "wrong tail length");
            std::cout << dekophony::fs_utf8::from_path(file.path().filename()) << " peak " << peak
                      << " abs " << error << " at " << at << '\n';
            if (reference.is_open())
                require(reference.peek() == EOF && error < 1e-7, "PCM comparison failed");
        }
        require(files > 0, "no input files");
    } catch (const dekophony::Status& e) {
        std::cerr << e.message() << '\n';
        return 1;
    }
}
