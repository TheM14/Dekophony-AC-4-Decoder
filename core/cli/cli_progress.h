#pragma once

#include "dekophony/ac4_ajoc_decoder.h"
#include "task/event_bus.h"

namespace dekophony::cli {
class Ac4Progress {
public:
    Ac4Progress(bool enabled, uint64_t every);
    ~Ac4Progress();
    Ac4Progress(const Ac4Progress&) = delete;
    Ac4Progress& operator=(const Ac4Progress&) = delete;

    void start(const ac4::Decoder& decoder, bool render);
    void update(const ac4::Decoder& decoder);
    void stage(dekophony_stage stage, const ac4::Statistics& info);

private:
    static void DEKOPHONY_CALL report(void* user, const dekophony_event* event) noexcept;
    telemetry::EventBus bus_;
    bool enabled_, interactive_;
    uint64_t every_, total_ = 0, last_ = 0;
    double next_ = 0;
    int width_ = 0;
};
}  // namespace dekophony::cli
