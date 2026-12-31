#include "dekophony_ac4_ajoc.h"
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>
#include <vector>

#define CHECK(x)                                                                                      \
    do {                                                                                              \
        if (!(x)) {                                                                                   \
            std::fprintf(stderr, "%d %s %s\n", __LINE__, #x, dekophony_ac4_ajoc_last_error(nullptr)); \
            return 1;                                                                                 \
        }                                                                                             \
    } while (0)
static uint32_t DEKOPHONY_CALL cancel(void* user) {
    return ++*static_cast<uint32_t*>(user) == 2;
}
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
    dekophony_ac4_index_progress index{};
    CHECK(dekophony_ac4_ajoc_index_progress(nullptr, &index) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    CHECK(dekophony_ac4_ajoc_index_progress(d, nullptr) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    CHECK(!dekophony_ac4_ajoc_index_progress(d, &index) && index.state == DEKOPHONY_AC4_INDEX_IDLE);
    CHECK(dekophony_ac4_ajoc_start_background_index(d) == DEKOPHONY_ERR_STATE);
    CHECK(!dekophony_ac4_ajoc_cancel_background_index(d));
    uint64_t length = 1;
    CHECK(!dekophony_ac4_ajoc_sample_count(d, &length) && !length);
    CHECK(dekophony_ac4_ajoc_seek(d, 0, nullptr, nullptr) == DEKOPHONY_ERR_STATE);
    CHECK(dekophony_ac4_ajoc_restore(d, nullptr) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    dekophony_ac4_checkpoint* point = nullptr;
    CHECK(!dekophony_ac4_ajoc_checkpoint(d, &point) && point);
    uint8_t truncated[] = {0x80, 0x00};
    CHECK(dekophony_ac4_ajoc_push(d, truncated, 2) != DEKOPHONY_OK);
    CHECK(dekophony_ac4_ajoc_finish(d) != DEKOPHONY_OK);
    CHECK(!dekophony_ac4_ajoc_restore(d, point));
    dekophony_ac4_ajoc_checkpoint_destroy(point);
    dekophony_ac4_ajoc_destroy(d);
    if (argc < 2) return 0;
    CHECK(!dekophony_ac4_ajoc_create(argv[1], 0, &d));
    std::unique_ptr<dekophony_ac4_decoder, decltype(&dekophony_ac4_ajoc_destroy)> owner(
        d, dekophony_ac4_ajoc_destroy);
    CHECK(!dekophony_ac4_ajoc_start_background_index(d));
    CHECK(!dekophony_ac4_ajoc_start_background_index(d));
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
    CHECK(!dekophony_ac4_ajoc_sample_count(d, &length) && length == pts);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    do {
        CHECK(!dekophony_ac4_ajoc_index_progress(d, &index));
        CHECK(index.error == DEKOPHONY_OK && index.indexed_samples <= length);
        if (index.state == DEKOPHONY_AC4_INDEX_COMPLETE) break;
        CHECK(index.state == DEKOPHONY_AC4_INDEX_BUILDING && std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (true);
    CHECK(index.indexed_packets == index.total_packets && index.indexed_samples == length);
    CHECK(!dekophony_ac4_ajoc_cancel_background_index(d));
    CHECK(!dekophony_ac4_ajoc_seek(d, length - 1, nullptr, nullptr));
    CHECK(!dekophony_ac4_ajoc_checkpoint(d, &point));
    std::unique_ptr<dekophony_ac4_checkpoint, decltype(&dekophony_ac4_ajoc_checkpoint_destroy)> saved(
        point, dekophony_ac4_ajoc_checkpoint_destroy);
    uint32_t calls = 0;
    CHECK(dekophony_ac4_ajoc_seek(d, 0, cancel, &calls) == DEKOPHONY_ERR_CANCELLED);
    CHECK(!dekophony_ac4_ajoc_read(d, &frame, &eof) && !eof && frame.frame_samples == 1);
    CHECK(!frame.pts_samples && !dekophony_object_frame_validate(&frame));
    std::vector<float> last(frame.pcm_planar, frame.pcm_planar + frame.pcm_count);
    CHECK(!dekophony_ac4_ajoc_seek(d, length, nullptr, nullptr));
    CHECK(!dekophony_ac4_ajoc_read(d, &frame, &eof) && eof);
    CHECK(!dekophony_ac4_ajoc_restore(d, saved.get()));
    CHECK(!dekophony_ac4_ajoc_read(d, &frame, &eof) && !eof);
    CHECK(std::vector<float>(frame.pcm_planar, frame.pcm_planar + frame.pcm_count) == last);
}
