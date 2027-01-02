#pragma once
#include "pipeline.h"
#include <map>

namespace dekophony::ac4::detail {
struct Motion {
    int64_t time = 0;
    Event from, to;
    Event at(int64_t sample) const;
};
class Timeline {
public:
    int64_t start = 0, end = INT64_MAX;
    std::deque<audio::ObjectAudioFrame> output;
    void restart(const Pipeline& decoder);
    void accept(const Pipeline& decoder, Packet packet);
    void finish(const Pipeline& decoder, Planes tail);

private:
    struct Change {
        size_t path;
        Event event;
    };
    std::map<int64_t, std::vector<Change>> commands_;
    std::vector<Motion> tracks_;
    std::map<size_t, std::vector<std::optional<audio::BinauralMode>>> preroll_modes_;
    std::vector<std::optional<audio::BinauralMode>> delivered_modes_;
    int64_t base_ = 0, received_ = 0, delivered_ = 0, next_frame_ = 0;
    Planes pcm_;
    void append(const Pipeline& decoder, const Planes& data, bool last);
    void emit(const Pipeline& decoder, int64_t until);
    audio::Scene scene(const Pipeline& decoder, int64_t tick, int duration);
};
}  // namespace dekophony::ac4::detail
