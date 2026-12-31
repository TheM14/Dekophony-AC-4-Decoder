#pragma once
#include "ajoc/oamd.h"
#include "core/aspx.h"
#include <deque>
namespace dekophony::ac4::detail {
using Planes = std::vector<Reals>;
struct Control {
    Extension spx;
    Mixing matrix;
    double gain = 1;
};
// Paths run serially. Share only temporary subbands, never filter history
// or controls, and keep capacity for the widest group in the programme.
struct SubbandBuffers {
    Bank analysis, objects;
    AnalysisWorkspace transforms;
    SpxWorkspace spx;
};
struct Path {
    int group = 0, slot = 0, inputs = 0, outputs = 0;
    bool fixed = false, lfe = false;
    Config config;
    SpxParser spx;
    Oamd oamd;
    MatrixParser matrices;
    std::vector<Analysis> cores;
    std::vector<SpxRenderer> generators;
    Bank past;
    std::deque<Control> queue;
    std::optional<bool> mode;
    Rebuilder rebuilder;
    std::vector<Synthesis> synthesis;

    Path(const Stream& s, Clock clock);
    Planes process(const Options& options, Clock clock, const CoreFrame* core, Control control, int next,
                   SubbandBuffers& buffers);
};

struct Packet {
    Planes pcm;
    std::vector<std::vector<Event>> metadata;
};
struct PipelineState {
    Options options;
    Clock clock;
    Levels levels;
    std::vector<Path> paths;
    int objects = 0, dialnorm = -1;
    bool lfe = false;
    int64_t frames = 0;
};
struct Pipeline : PipelineState {
    SubbandBuffers buffers;
    int trim() const { return options.retain_signal_delay ? 0 : clock.delay(); }
    int origin() const { return clock.length / 2 + 577 + clock.delay() - trim(); }
    Packet decode(Bytes payload);
    Planes drain();
};
}  // namespace dekophony::ac4::detail
