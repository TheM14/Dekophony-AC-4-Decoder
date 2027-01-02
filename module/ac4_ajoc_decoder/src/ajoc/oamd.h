#pragma once
#include "reconstruction.h"
#include "dekophony/object_audio.h"
namespace dekophony::ac4::detail {
struct Event {
    int offset = 0, duration = 0;
    std::vector<audio::ObjectRenderState> states;
    std::optional<audio::ProgramTrim> trim;
    bool distribute = false;
};
struct Oamd {
    struct Object {
        int x = 31, y = 31, z = 0, gain = 0, priority = 0;
        audio::ObjectRenderState render;
    };
    struct Timing {
        int offset = 0, ramp = 0;
    };
    std::optional<std::vector<Timing>> timing;
    OamdCommon common;
    std::vector<Object> objects;
    int dialogue = 0;
    std::vector<Event> parse(Bits& b, const Stream& s, bool alternative, MatrixParser& matrices,
                             Mixing& mixing, bool expand = true);

private:
    std::vector<Event> upmix(Bits& b, const Stream& s, bool alternative,
                             const std::vector<Timing>* down);
};
}  // namespace dekophony::ac4::detail
