#include "dekophony/ac4_ajoc_decoder.h"
#include "foundation/fs_utf8.h"
#include "input.h"
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace dekophony;
using namespace dekophony::ac4;
using detail::require;
namespace fs = std::filesystem;
namespace {
void check(Status s) {
    if (!s.ok()) throw s;
}

struct Reference {
    std::ifstream pcm, commands;
    double error = 0, spatial = 0, gain = 0;
    std::vector<double> buffer;
    void open(fs::path stem) {
        pcm.open(fs::path(stem) += ".ref", std::ios::binary);
        commands.open(fs::path(stem) += ".meta");
        require(pcm && commands, "missing reference");
    }
    void compare(const audio::ObjectAudioFrame& frame, bool lfe) {
        if (!pcm.is_open()) return;
        size_t channels = frame.object_count + lfe;
        buffer.resize(channels * frame.frame_samples);
        pcm.read(reinterpret_cast<char*>(buffer.data()), buffer.size() * sizeof(double));
        require(bool(pcm), "truncated PCM reference");
        for (size_t j = 0; j < channels; ++j)
            for (size_t t = 0; t < frame.frame_samples; ++t)
                error = std::max(error, std::abs(frame.plane(j + !lfe)[t] - buffer[t * channels + j]));
        if (!frame.metadata) return;
        auto& scene = *frame.metadata;
        auto& block = scene.blocks.front();
        auto pos = int64_t(frame.pts_samples) + block.block_offset_samples + frame.object_delay_samples;
        for (size_t j = 0; j < channels; ++j) {
            int64_t time;
            size_t index;
            int bed;
            uint32_t ramp;
            double g, x, y, z, w, h, d;
            require(bool(commands >> time >> ramp >> index >> bed >> g >> x >> y >> z >> w >> h >> d),
                    "truncated OAMD reference");
            require(index == j && bed == int(!j && lfe), "object order");
            require(
                std::max<int64_t>(time, 0) == pos && (time < 0 ? 0 : ramp) == block.ramp_duration_samples,
                "command timing");
            auto& state = scene.objects[j].blocks[0].render;
            gain = std::max(gain, std::abs(g - state.gain_q / 4096.));
            if (!bed && !state.not_active) {
                auto test = [&](int q, double v, double lower = 0.) {
                    spatial = std::max(spatial, std::abs(q / 32767. - std::clamp(v, lower, 1.)));
                };
                test(state.qx, x);
                test(state.qy, y);
                test(state.qz, z, -1.);
                test(state.size_q[0], w);
                test(state.size_q[1], h);
                test(state.size_q[2], d);
            }
        }
    }
    void finish(uint64_t samples) {
        if (!pcm.is_open()) return;
        std::cout << " PCM " << error << " Q15 " << spatial << " Q12 " << gain << std::endl;
        require(pcm.peek() == EOF && error < 1e-6, "object PCM mismatch");
        require(spatial <= .500001 / 32767. && gain <= .500001 / 4096., "object state mismatch");
        int64_t t = 0;
        require(!(commands >> t) || t >= int64_t(samples), "missing commands");
    }
};
void test(const fs::path& path, const char* refs) {
    auto name = fs_utf8::from_path(path);
    std::cout << fs_utf8::from_path(path.filename()) << std::flush;
    Decoder decoder, stream;
    DecodeRequest req;
    req.path = name;
    check(decoder.open(req));
    Decoder::CheckpointPtr initial;
    check(decoder.checkpoint(initial));
    auto packets = decoder.packet_count();
    require(packets && decoder.stats().coded_frames == 1, "packet count consumed input");
    Reference reference;
    if (refs) reference.open(fs::path(refs) / path.stem());
    auto info = decoder.stats();
    auto input = path.extension() == ".ac4" ? detail::open_input(name) : nullptr;
    if (input) check(stream.open_stream());
    bool drained = false;
    uint64_t pts = 0;
    audio::ObjectAudioFrame frame;
    std::vector<float> first, tail;
    const auto length = decoder.sample_count();
    const auto cut = length > 4097 ? length - 4097 : 0;
    auto collect = [&](auto& dst, uint64_t pos) {
        for (uint32_t i = 0; i < frame.frame_samples; ++i)
            if (pos + i >= cut)
                for (uint32_t j = 0; j <= frame.object_count; ++j) dst.push_back(frame.plane(j)[i]);
    };
    bool eof = false;
    std::vector<uint8_t> bytes;
    for (;;) {
        check(decoder.read(frame, eof));
        if (eof) break;
        require(frame.valid() && frame.pts_samples == pts && frame.object_count == info.object_count &&
                    !frame.outer_offset &&
                    (!frame.object_delay_samples ||
                     (!pts && frame.metadata && !frame.metadata->blocks[0].block_offset_samples &&
                      int64_t(frame.object_delay_samples) == info.metadata_origin &&
                      frame.object_delay_samples < frame.frame_samples)),
                "invalid frame");
        if (frame.metadata) {
            auto& scene = *frame.metadata;
            require(scene.block_count == 1 &&
                        scene.blocks[0].block_offset_samples < frame.frame_samples &&
                        scene.object_count == info.object_count + info.lfe &&
                        audio::is_lfe_bed_object(scene, 0) == info.lfe,
                    "scene geometry");
            auto indices = audio::object_indices(scene);
            require(indices.size() == info.object_count, "slot count");
            for (size_t i = 0; i < indices.size(); ++i)
                require(indices[i] == i + info.lfe, "wrong PCM slot");
        }
        if (input) {
            while (!stream.ready() && !drained) {
                if (input->read(bytes))
                    check(stream.push_packet(bytes));
                else {
                    check(stream.finish());
                    drained = true;
                }
            }
            audio::ObjectAudioFrame next;
            check(stream.pull(next));
            require(next.pts_samples == pts && next.pcm_planar == frame.pcm_planar &&
                        next.object_delay_samples == frame.object_delay_samples &&
                        bool(frame.metadata) == bool(next.metadata),
                    "packet/file mismatch");
        }
        if (!pts) first = frame.pcm_planar;
        if (pts + frame.frame_samples > cut) collect(tail, pts);
        reference.compare(frame, info.lfe);
        pts += frame.frame_samples;
    }
    require(pts && decoder.stats().samples == pts && decoder.sample_count() == pts && !stream.ready(),
            "missing tail");
    require(decoder.stats().coded_frames == packets && decoder.packet_count() == packets &&
                !stream.packet_count(),
            "incorrect file or stream packet count");
    Decoder prefix;
    req.frame_limit = 3;
    check(prefix.open(req));
    require(prefix.packet_count() == std::min(packets, req.frame_limit), "ignored packet limit");
    check(decoder.read(frame, eof));
    require(eof, "unstable EOF");
    std::cout << " " << pts << " samples " << decoder.stats().updates << " commands";
    reference.finish(pts);
    require(!prefix.restore(initial).ok(), "checkpoint accepted by another decoder");
    check(decoder.restore(initial));
    check(decoder.read(frame, eof));
    require(!eof && !frame.pts_samples && frame.pcm_planar == first, "file checkpoint");
    check(decoder.seek(cut));
    auto saved = decoder.stats();
    Decoder::CheckpointPtr point;
    check(decoder.checkpoint(point));
    int calls = 0;
    auto status = decoder.seek(length - 1, [&] { return ++calls == 3; });
    require(status.code() == DEKOPHONY_ERR_CANCELLED && !decoder.seek(length + 1).ok(),
            "failed seek status");
    std::vector<float> result;
    for (int pass = 0; pass < 2; ++pass) {
        if (pass) check(decoder.restore(point));
        require(!decoder.stats().samples && decoder.stats().coded_frames == saved.coded_frames,
                "unexpected seek statistics");
        uint64_t pos = 0;
        std::vector<float> replay;
        for (;;) {
            check(decoder.read(frame, eof));
            if (eof) break;
            require(frame.valid() && frame.pts_samples == pos, "seek discontinuity");
            collect(replay, cut + pos);
            pos += frame.frame_samples;
        }
        require(pos == length - cut && replay.size() == tail.size(), "missing seek tail");
        if (!pass)
            result = std::move(replay);
        else
            require(replay == result, "checkpoint changed PCM");
    }
    double peak = 0;
    for (size_t i = 0; i < tail.size(); ++i)
        peak = std::max(peak, std::abs(double(tail[i]) - result[i]));
    std::cout << " seek " << peak << std::endl;
    require(peak < 1e-6, "seek PCM error");
}
}  // namespace
int main(int argc, char** argv) {
    if (argc < 2) return 1;
    try {
        size_t count = 0;
        for (auto& file : fs::directory_iterator(argv[1])) {
            auto& p = file.path();
            if (p.extension() != ".ac4" && p.extension() != ".mp4") continue;
            test(p, argc > 2 ? argv[2] : nullptr);
            ++count;
        }
        require(count, "empty directory");
    } catch (const Status& e) {
        std::cerr << " " << e.message() << '\n';
        return 1;
    }
}
