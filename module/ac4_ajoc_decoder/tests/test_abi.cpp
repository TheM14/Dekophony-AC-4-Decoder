#include "dekophony_ac4_ajoc.h"
#include <cstdio>
#include <memory>

#define CHECK(x)                                                                                      \
    do {                                                                                              \
        if (!(x)) {                                                                                   \
            std::fprintf(stderr, "%d %s %s\n", __LINE__, #x, dekophony_ac4_ajoc_last_error(nullptr)); \
            return 1;                                                                                 \
        }                                                                                             \
    } while (0)
int main(int argc, char** argv) {
    CHECK(dekophony_ac4_ajoc_abi_version() == DEKOPHONY_AC4_AJOC_ABI_VERSION);
    dekophony_ac4_decoder* d = nullptr;
    CHECK(dekophony_ac4_ajoc_create(nullptr, 1, &d) == DEKOPHONY_ERR_INVALID_ARGUMENT && !d);
    const char* stage = nullptr;
    CHECK(*dekophony_ac4_ajoc_last_error(&stage) && stage && *stage);
    CHECK(!dekophony_ac4_ajoc_create(nullptr, -31, &d));
    CHECK(!dekophony_ac4_ajoc_ready(d));
    dekophony_object_frame frame{};
    CHECK(dekophony_ac4_ajoc_pull(d, &frame) == DEKOPHONY_ERR_STATE);
    CHECK(dekophony_ac4_ajoc_push(d, nullptr, 1) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    uint8_t truncated[] = {0x80, 0x00};
    CHECK(dekophony_ac4_ajoc_push(d, truncated, 2) != DEKOPHONY_OK);
    CHECK(dekophony_ac4_ajoc_finish(d) != DEKOPHONY_OK);
    dekophony_ac4_ajoc_destroy(d);
    if (argc < 2) return 0;
    CHECK(!dekophony_ac4_ajoc_create(argv[1], 0, &d));
    std::unique_ptr<dekophony_ac4_decoder, decltype(&dekophony_ac4_ajoc_destroy)> owner(
        d, dekophony_ac4_ajoc_destroy);
    uint64_t pts = 0;
    uint32_t eof = 0;
    bool updates = false, modes = false;
    while (!eof) {
        CHECK(!dekophony_ac4_ajoc_read(d, &frame, &eof));
        if (eof) break;
        CHECK(dekophony_object_frame_validate(&frame) == DEKOPHONY_OK);
        CHECK(frame.pts_samples == pts);
        pts += frame.frame_samples;
        updates |= frame.metadata != nullptr;
        if (frame.metadata && frame.abi_version == DEKOPHONY_OBJECT_AUDIO_ABI_VERSION) {
            for (uint64_t i = 0; i < frame.metadata->state_count; ++i) {
                if (frame.metadata->states[i].has_binaural_mode) modes = true;
            }
        }
    }
    CHECK(pts && updates && modes && !frame.pcm_planar);
}
