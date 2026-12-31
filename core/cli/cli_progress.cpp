#include "cli_progress.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace dekophony::cli {
namespace {
bool interactive_stderr() {
#ifdef _WIN32
    return _isatty(_fileno(stderr)) != 0;
#else
    return isatty(fileno(stderr)) != 0;
#endif
}
}  // namespace

Ac4Progress::Ac4Progress(bool enabled, uint64_t every)
    : enabled_(enabled), interactive_(enabled && interactive_stderr()), every_(every) {
    const dekophony_event_sink sink{sizeof(dekophony_event_sink), report, this, DEKOPHONY_EV_PROGRESS,
                                    DEKOPHONY_EV_PROGRESS};
    bus_ = telemetry::EventBus(&sink);
}
Ac4Progress::~Ac4Progress() {
    if (width_) std::fputc('\n', stderr);  // Move errors off the live progress line.
}
void Ac4Progress::start(const ac4::Decoder& decoder, bool render) {
    if (!enabled_) return;
    total_ = decoder.packet_count();
    bus_.set_totals(total_, 0);
    stage(render ? DEKOPHONY_STAGE_RENDER : DEKOPHONY_STAGE_DECODE, {});
}
void Ac4Progress::update(const ac4::Decoder& decoder) {
    if (!enabled_ || (!every_ && bus_.elapsed_seconds() < next_)) return;
    const auto info = decoder.stats();
    // One packet may yield multiple object frames, or none during pre-roll.
    const auto n = info.coded_frames;
    if (n == last_ || n == total_ || (every_ && n / every_ == last_ / every_)) return;
    last_ = n;
    bus_.progress(n, info.samples, 0, 0, 0);
}
void Ac4Progress::stage(dekophony_stage stage, const ac4::Statistics& info) {
    if (!enabled_) return;
    bus_.stage(stage);
    bus_.progress(info.coded_frames, info.samples, 0, 0, 0);
}

void DEKOPHONY_CALL Ac4Progress::report(void* user, const dekophony_event* event) noexcept {
    auto& self = *static_cast<Ac4Progress*>(user);
    const auto& e = *event;
    self.next_ = e.elapsed_seconds + (self.interactive_ ? .2 : 2.);
    const bool done = e.stage == DEKOPHONY_STAGE_DONE;
    const bool output = e.stage == DEKOPHONY_STAGE_OUTPUT;
    constexpr int cells = 16;
    char bar[cells + 4]{}, percent[16]{}, total[24] = "?", tail[48] = "ETA --";
    if (e.total_frames) {
        std::snprintf(total, sizeof(total), "%llu", static_cast<unsigned long long>(e.total_frames));
        if (self.interactive_) {
            const int filled = std::clamp(int(e.progress * cells), 0, cells);
            bar[0] = '[';
            std::fill_n(bar + 1, filled, '#');
            std::fill_n(bar + 1 + filled, cells - filled, '-');
            bar[cells + 1] = ']';
            bar[cells + 2] = ' ';
        }
        if (!output)
            std::snprintf(percent, sizeof(percent), "%5.1f%% ",
                          done ? 100. : std::min(99.9, e.progress * 100));
    }
    if (done)
        std::snprintf(tail, sizeof(tail), "%.2fs elapsed", e.elapsed_seconds);
    else if (output)
        std::snprintf(tail, sizeof(tail), "finalizing");
    else if (e.progress > 0)
        std::snprintf(tail, sizeof(tail), "ETA %.0fs",
                      std::ceil(e.elapsed_seconds * (1 - e.progress) / e.progress));

    char line[192];
    const int width = std::snprintf(
        line, sizeof(line), "[%s] %s%s%llu/%s  %.1fx realtime  %s", e.stage_name, bar, percent,
        static_cast<unsigned long long>(e.current_frame), total, e.realtime_factor, tail);
    const bool live = self.interactive_ && !done;
    std::fprintf(stderr, "%s%-*s%s", self.width_ ? "\r" : "", self.width_, line, live ? "" : "\n");
    std::fflush(stderr);
    self.width_ = live ? width : 0;
}
}  // namespace dekophony::cli
