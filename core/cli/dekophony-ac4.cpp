#include "options.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>

#include "cli/platform.h"
#include "cli_progress.h"
#include "dekophony/dolby_equal_power_speaker.h"
#include "dekophony_ac4_ajoc.h"
#include "dekophony_version.h"
#include "foundation/fs_utf8.h"
#include "task/pcm_spool.h"
#include "task/wav_writer.h"

namespace dekophony::cli {
namespace {

void check(Status status) {
    if (!status.ok()) throw status;
}

void run(const Options& a) {
    Ac4Progress progress(a.progress && !a.quiet && !a.dry_run, a.progress_every);
    ac4::Decoder decoder;
    check(decoder.open(a.input));
    if (a.duration > 0) {
        // AC-4 packet length is signalled in the TOC. Round up to whole packets.
        auto request = a.input;
        request.frame_limit = static_cast<uint64_t>(
            std::ceil(a.duration * audio::kSampleRate / decoder.stats().frame_length));
        check(decoder.open(request));
    }
    if (a.dry_run) {
        if (!a.quiet) {
            std::cout << decoder.packet_count() << " packets, " << decoder.stats().object_count
                      << " objects at 48000 Hz\n";
            if (!a.output.empty()) std::cout << a.output << '\n';
        }
        return;
    }
    progress.start(decoder, a.is_render());
    if (!a.output.empty()) std::filesystem::create_directories(fs_utf8::to_path(a.output).parent_path());
    auto info = decoder.stats();
    atmos::MasterExporter exporter;
    dolby_equal_power::Renderer speakers;
    std::unique_ptr<binaural::Renderer> phones;
    io::WavWriter wav;
    uint32_t channels = 0;
    if (a.is_master())
        check(exporter.open(a.output, a.master));
    else if (a.mode == Output::Speakers) {
        check(speakers.open(a.speakers));
        channels = speakers.output_channels();
    } else if (a.mode == Output::Headphones) {
        check(rosella::create(a.phones, phones));
        channels = 2;
    } else if (a.mode == Output::Objects)
        channels = info.object_count + 1;
    // Only rendered audio needs the shared clipping decision and tail handling.
    task::RenderedPcmSpool spool;
    if (a.is_render()) {
        const std::string path = a.output + ".spool.f32";
        if (fs_utf8::exists(path)) throw std::runtime_error("PCM spool already exists: " + path);
        check(spool.open(path, channels, phones != nullptr, a.tail_threshold));
    } else if (channels) {
        check(wav.open(a.output, channels, audio::kSampleRate, io::SampleFormat::Float32,
                       io::WavWriter::kUnknownFrames));
    }
    audio::ObjectAudioFrame frame;
    std::vector<double> rendered;
    std::vector<float> samples;
    auto write_render = [&]() {
        samples.resize(rendered.size());
        std::transform(rendered.begin(), rendered.end(), samples.begin(),
                       [](double x) { return static_cast<float>(x); });
        check(spool.write(samples.data(), samples.size() / channels));
    };
    const double gain = std::pow(10.0, a.gain_db / 20.0);
    float peak = 0;
    for (;;) {
        bool eof = false;
        check(decoder.read(frame, eof));
        if (eof) break;
        for (float& x : frame.pcm_planar) {
            if (gain != 1.0) x = static_cast<float>(x * gain);
            peak = std::max(peak, std::abs(x));
        }
        if (a.is_master())
            check(exporter.write_view(frame.view()));
        else if (phones) {
            check(phones->render_view(frame.view(), rendered));
            write_render();
        } else if (a.mode == Output::Speakers) {
            check(speakers.render_view(frame.view(), rendered));
            write_render();
        } else if (a.mode == Output::Objects) {
            samples.resize(frame.pcm_planar.size());
            for (uint32_t c = 0; c < channels; ++c)
                for (uint32_t t = 0; t < frame.frame_samples; ++t)
                    samples[t * channels + c] = frame.plane(c)[t];
            check(wav.write(samples.data(), frame.frame_samples));
        }
        progress.update(decoder);
    }
    info = decoder.stats();
    if (a.mode != Output::Inspect) progress.stage(DEKOPHONY_STAGE_OUTPUT, info);
    if (phones) {
        check(phones->finish(rendered));
        write_render();
    }
    if (a.is_render()) {
        const auto keep = spool.frames_to_keep(info.samples);
        uint32_t format = a.format;
        check(io::select_wav_format(a.format, a.clip_action, spool.peak(), spool.over_unity_frames(),
                                    &format));
        const auto encoding =
            format == DEKOPHONY_FORMAT_PCM24 ? io::SampleFormat::Int24 : io::SampleFormat::Float32;
        check(wav.open(a.output, channels, audio::kSampleRate, encoding, keep));
        check(spool.copy_to(&wav, keep));
    }
    if (channels) {
        check(wav.finalize());
        if (wav.frames_written() < info.samples || (!phones && wav.frames_written() != info.samples))
            throw std::runtime_error("rendered sample count mismatch");
    }
    if (a.is_master()) check(exporter.finalize());
    progress.stage(DEKOPHONY_STAGE_DONE, info);
    if (a.quiet) return;
    if (phones) std::cout << "Binaural tail " << wav.frames_written() - info.samples << " samples\n";
    if (a.is_master()) {
        auto& stats = exporter.stats();
        std::cout << stats.tracks << " tracks, " << stats.transitions << " transitions, attenuation "
                  << stats.attenuation_db << " dB\n";
    }
    std::cout << info.coded_frames << " packets, " << info.substreams << " A-JOC substreams, "
              << info.object_count << " objects" << (info.lfe ? " + LFE" : "") << ", " << info.samples
              << " samples at 48000 Hz\n"
              << info.updates << " scene updates, metadata origin " << info.metadata_origin
              << ", trimmed delay " << info.trimmed_samples << ", object peak " << peak;
    if (info.dialnorm_bits >= 0) std::cout << ", last dialnorm " << (-.25 * info.dialnorm_bits) << " dBFS";
    std::cout << '\n';
    if (!a.output.empty()) std::cout << a.output << '\n';
}

}  // namespace
}  // namespace dekophony::cli

int main(int argc, char** argv) {
    using namespace dekophony::cli;
    configure_console();
    try {
        const Options options = parse_args(command_line_arguments(argc, argv));
        if (options.version) {
            std::cout << "dekophony-ac4 " AC4_VERSION " (ac4_ajoc_decoder ABI "
                      << DEKOPHONY_AC4_AJOC_ABI_VERSION << ", Dekophony " << DEKOPHONY_VERSION_STRING
                      << ")\n";
            return 0;
        }
        if (options.help || options.input.path.empty()) {
            print_usage(options.help.value_or(HelpLanguage::Automatic));
            return options.help ? 0 : 2;
        }
        run(options);
        return 0;
    } catch (const std::invalid_argument& error) {
        std::cerr << "dekophony-ac4: error: " << error.what() << '\n';
        return 2;
    } catch (const dekophony::Status& s) {
        std::cerr << "dekophony-ac4: " << s.stage() << " (" << s.code() << ") " << s.message() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "dekophony-ac4: " << error.what() << '\n';
    }
    return 1;
}
