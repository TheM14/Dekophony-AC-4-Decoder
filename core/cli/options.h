#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "dekophony/ac4_ajoc_decoder.h"
#include "dekophony/atmos_master_exporter.h"
#include "dekophony/rosella_binaural.h"
#include "dekophony/speaker_renderer.h"
#include "dekophony_core.h"

namespace dekophony::cli {

enum class HelpLanguage { Automatic, Chinese, English };
enum class Output { Adm, Damf, Headphones, Speakers, Objects, Inspect };

struct Options {
    ac4::DecodeRequest input;
    atmos::Options master;
    rosella::Options phones;
    speaker::Options speakers;
    Output mode = Output::Adm;
    std::string output;
    std::uint32_t format = DEKOPHONY_FORMAT_FLOAT32;
    std::uint32_t clip_action = DEKOPHONY_CLIP_ASK;
    double tail_threshold = 1.0e-8;
    double gain_db = 0.0;
    double duration = 0.0;
    bool progress = true;
    std::uint64_t progress_every = 0;
    bool dry_run = false;
    bool quiet = false;
    std::optional<HelpLanguage> help;
    bool version = false;

    bool is_master() const { return mode == Output::Adm || mode == Output::Damf; }
    bool is_render() const { return mode == Output::Headphones || mode == Output::Speakers; }
};

Options parse_args(const std::vector<std::string>& args);
void print_usage(HelpLanguage language = HelpLanguage::Automatic);

}  // namespace dekophony::cli
