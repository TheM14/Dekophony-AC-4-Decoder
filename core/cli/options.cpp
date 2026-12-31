#include "options.h"

#include <charconv>
#include <cmath>
#include <filesystem>
#include <stdexcept>

#include "cli/platform.h"
#include "dekophony/dolby_equal_power_speaker.h"
#include "foundation/fs_utf8.h"

namespace dekophony::cli {
namespace {
namespace fs = std::filesystem;
using fs_utf8::from_path;
using fs_utf8::to_path;

void ensure(bool ok, const std::string& error) {
    if (!ok) throw std::invalid_argument(error);
}

template <class T>
T number(const std::string& token) {
    T result{};
    auto end = token.data() + token.size();
    auto r = std::from_chars(token.data(), end, result);
    ensure(r.ec == std::errc{} && r.ptr == end, "invalid integer " + token);
    return result;
}

double decimal(const std::string& token) {
    std::size_t end = 0;
    double result;
    try {
        result = std::stod(token, &end);
    } catch (const std::exception&) {
        throw std::invalid_argument("invalid number " + token);
    }
    ensure(end == token.size() && std::isfinite(result), "invalid number " + token);
    return result;
}

void resolve_output(Options& a) {
    const auto base = to_path(executable_path()).parent_path();
    if (a.mode == Output::Headphones && a.phones.model_path.empty())
        a.phones.model_path = from_path(base / "HRTF" / "binaural.personalized_headphone");
    if (a.output.empty()) {
        auto name = base / "output" / to_path(a.input.path).stem();
        name += a.mode == Output::Adm          ? ".adm.wav"
                : a.mode == Output::Damf       ? ".atmos"
                : a.mode == Output::Headphones ? ".binaural.wav"
                : a.mode == Output::Speakers   ? "." + a.speakers.layout + ".wav"
                                               : ".objects.wav";
        a.output = from_path(name);
    } else {
        a.output = from_path(fs::absolute(to_path(a.output)));
    }
    if (a.mode == Output::Damf) a.output = atmos::damf_manifest_path(a.output);
    auto guard = [&](const std::string& path) {
        const auto dest = to_path(path);
        if (!fs::exists(dest)) return;
        for (const auto& source : {a.input.path, a.phones.model_path}) {
            if (!source.empty() && fs::exists(to_path(source)))
                ensure(!fs::equivalent(to_path(source), dest), "output would overwrite an input file");
        }
    };
    guard(a.output);
    if (a.mode == Output::Damf) {
        guard(a.output + ".audio");
        guard(a.output + ".metadata");
    }
}
}  // namespace

Options parse_args(const std::vector<std::string>& args) {
    Options a;
    auto& options = a.input.options;
    bool selected = false, target = false, profile = false;
    bool headphone_options = false, speaker_options = false, clip = false, trajectory = false;
    auto select = [&](Output mode) {
        ensure(!selected, "select a single output mode");
        a.mode = mode;
        selected = true;
    };
    for (size_t i = 1; i < args.size(); ++i) {
        auto arg = args[i];
        if (arg == "--model")
            arg = "--personalized-headphone";
        else if (arg == "--mode")
            arg = "--binaural-mode";
        else if (arg == "--filterbank")
            arg = "--rosella-filterbank";
        else if (arg == "--tail-seconds")
            arg = "--binaural-tail-seconds";
        auto value = [&]() -> const std::string& {
            ensure(i + 1 < args.size() && !args[i + 1].empty(), "missing value for " + arg);
            return args[++i];
        };
        if (arg == "-h" || arg == "--help")
            a.help = HelpLanguage::Automatic;
        else if (arg.starts_with("--help=")) {
            ensure(arg == "--help=zh" || arg == "--help=en", "--help expects zh or en");
            a.help = arg == "--help=zh" ? HelpLanguage::Chinese : HelpLanguage::English;
        } else if (arg == "--version")
            a.version = true;
        else if (arg == "--dry-run")
            a.dry_run = true;
        else if (arg == "--quiet")
            a.quiet = true;
        else if (arg == "--adm")
            select(Output::Adm);
        else if (arg == "--damf") {
            select(Output::Damf);
            a.master.format = atmos::Format::Damf;
        } else if (arg == "--objects")
            select(Output::Objects);
        else if (arg == "--inspect")
            select(Output::Inspect);
        else if (arg == "--speaker-layout") {
            select(Output::Speakers);
            a.speakers.layout = value();
        } else if (arg == "--binaural")
            select(Output::Headphones);
        else if (arg == "-o" || arg == "--output" || arg == "--speaker-output" ||
                 arg == "--binaural-output") {
            ensure(a.output.empty(), "select a single output path");
            speaker_options |= arg == "--speaker-output";
            headphone_options |= arg == "--binaural-output";
            a.output = value();
        } else if (arg == "--bed-layout")
            a.master.bed_layout = value();
        else if (arg == "--trajectory-mode") {
            trajectory = true;
            const auto& v = value();
            ensure(v == "compact" || v == "dense64", "invalid trajectory mode");
            a.master.trajectory_mode =
                v == "compact" ? atmos::TrajectoryMode::Compact : atmos::TrajectoryMode::Dense64;
        } else if (arg == "--speaker-metadata-offset") {
            speaker_options = true;
            a.speakers.metadata_offset = number<uint32_t>(value());
        } else if (arg == "--speaker-format" || arg == "--binaural-format") {
            speaker_options |= arg == "--speaker-format";
            headphone_options |= arg == "--binaural-format";
            const auto& v = value();
            ensure(v == "float32" || v == "int24", arg + " expects float32 or int24");
            a.format = v == "int24" ? DEKOPHONY_FORMAT_PCM24 : DEKOPHONY_FORMAT_FLOAT32;
        } else if (arg == "--clip-action") {
            clip = true;
            const auto& v = value();
            if (v == "ask")
                a.clip_action = DEKOPHONY_CLIP_ASK;
            else if (v == "continue")
                a.clip_action = DEKOPHONY_CLIP_CONTINUE;
            else if (v == "abort")
                a.clip_action = DEKOPHONY_CLIP_ABORT;
            else if (v == "float32")
                a.clip_action = DEKOPHONY_CLIP_FLOAT32;
            else
                ensure(false, "invalid clip action");
        } else if (arg == "--personalized-headphone") {
            headphone_options = true;
            // A bare flag keeps the executable-relative model. Leave a lone
            // trailing positional argument available for the input file.
            if (i + 1 < args.size() && !args[i + 1].starts_with("-") &&
                (!a.input.path.empty() || i + 2 < args.size()))
                a.phones.model_path = value();
        } else if (arg == "--rosella-filterbank") {
            headphone_options = true;
            const auto v = number<int>(value());
            ensure(v == 1 || v == 2, "--rosella-filterbank expects 1 or 2");
            a.phones.filterbank = static_cast<rosella::Filterbank>(v);
        } else if (arg == "--binaural-tail-seconds" || arg == "--binaural-tail-threshold") {
            headphone_options = true;
            const double v = decimal(value());
            ensure(v >= 0, arg + " must be non-negative");
            if (arg == "--binaural-tail-seconds")
                a.phones.tail_seconds = v;
            else
                a.tail_threshold = v;
        } else if (arg == "--gain-db") {
            a.gain_db = decimal(value());
            ensure(std::abs(a.gain_db) <= 200, "--gain-db must be in [-200, 200]");
        } else if (arg == "--duration") {
            a.duration = decimal(value());
            ensure(a.duration > 0 && a.duration * audio::kSampleRate < static_cast<double>(UINT64_MAX),
                   "--duration expects a positive, representable number of seconds");
        } else if (arg == "--binaural-mode") {
            auto& v = value();
            profile = true;
            if (v == "near") {
                a.master.binaural_mode = atmos::BinauralMode::Near;
                a.phones.profile = rosella::Profile::Near;
            } else if (v == "far") {
                a.master.binaural_mode = atmos::BinauralMode::Far;
                a.phones.profile = rosella::Profile::Far;
            } else if (v == "mid") {
                a.master.binaural_mode = atmos::BinauralMode::Mid;
                a.phones.profile = rosella::Profile::Mid;
            } else if (v == "off")
                a.master.binaural_mode = atmos::BinauralMode::Off;
            else
                ensure(false, "invalid binaural mode");
        } else if (arg == "--limit") {
            a.input.frame_limit = number<uint64_t>(value());
            ensure(a.input.frame_limit > 0, "expected a positive limit");
        } else if (arg == "--no-progress") {
            a.progress = false;
        } else if (arg == "--progress-every") {
            a.progress_every = number<uint64_t>(value());
            ensure(a.progress_every > 0, "expected a positive progress interval");
        } else if (arg == "--dialnorm" || arg == "--ac4-target-level") {
            ensure(!target, "select a single dialnorm target");
            target = true;
            options.target_level = arg == "--dialnorm" ? -31 : number<int>(value());
            ensure(options.target_level >= -31 && options.target_level <= 0,
                   "--ac4-target-level must be in [-31, 0]");
        } else if (arg == "--bandwidth") {
            auto& v = value();
            ensure(v == "full" || v == "extended" || v == "objects", "invalid bandwidth");
            options.bandwidth = v == "full"       ? ac4::Bandwidth::Full
                                : v == "extended" ? ac4::Bandwidth::Extended
                                                  : ac4::Bandwidth::Objects;
        } else if (arg == "--dsp-mode") {
            auto& v = value();
            ensure(v == "analytic" || v == "packed" || v == "published", "invalid DSP mode");
            options.model = v == "analytic" ? ac4::Model::Analytic
                            : v == "packed" ? ac4::Model::Packed
                                            : ac4::Model::Published;
        } else if (arg == "--core-mode") {
            auto& v = value();
            ensure(v == "adaptive" || v == "full", "invalid core mode");
            options.adaptive = v == "adaptive";
        } else if (arg == "--signalled-preflat")
            options.preflatten = true;
        else if (arg == "--lowband-only")
            options.apply_aspx = false;
        else if (arg == "--keep-delay")
            options.retain_signal_delay = true;
        else if (arg == "--skip-first-frame")
            options.skip_first_frame = true;
        else if (!arg.starts_with("-") && a.input.path.empty())
            a.input.path = arg;
        else
            ensure(false, "unexpected argument " + arg);
    }
    if (a.help || a.version || a.input.path.empty()) return a;
    ensure(a.progress || !a.progress_every, "--no-progress conflicts with --progress-every");
    ensure(a.duration == 0 || !a.input.frame_limit, "--duration conflicts with --limit");
    ensure(a.is_master() || !a.master.bed_layout, "--bed-layout requires a master");
    ensure(a.mode == Output::Adm || !trajectory, "--trajectory-mode requires ADM BWF");
    ensure(a.mode == Output::Speakers || !speaker_options, "speaker options require --speaker-layout");
    ensure(a.mode == Output::Headphones || !headphone_options, "headphone options require --binaural");
    ensure(a.is_render() || !clip, "--clip-action requires speaker or binaural rendering");
    ensure(a.is_master() || !profile ||
               (a.mode == Output::Headphones && a.master.binaural_mode != atmos::BinauralMode::Off),
           "incompatible binaural mode");
    if (a.is_master()) {
        for (const auto& error : atmos::validation_errors(a.master))
            throw std::invalid_argument(error.stage() + ": " + error.message());
    }
    if (a.mode == Output::Speakers)
        ensure(dolby_equal_power::find_layout(a.speakers.layout) != nullptr,
               "invalid speaker layout " + a.speakers.layout);
    if (a.mode == Output::Inspect)
        ensure(a.output.empty(), "--inspect has no output file");
    else
        resolve_output(a);
    return a;
}

}  // namespace dekophony::cli
