#include "dekophony_ac4_ajoc.h"

#include "dekophony/ac4_ajoc_decoder.h"
#include "dekophony/object_audio_abi.h"
#include "foundation/module_api.h"

using dekophony::Status;
using dekophony::module_api::invalid;
using dekophony::module_api::invoke;

struct dekophony_ac4_decoder {
    dekophony::ac4::Decoder impl;
    dekophony::audio::ObjectAudioFrame frame;
    dekophony::audio::abi::FrameWriter writer;

    Status publish(dekophony_object_frame& out) {
        auto code = writer.write(frame.view(), out);
        return code == DEKOPHONY_OK ? Status::success()
                                    : Status::fail(code, "ac4", "invalid AC-4 object frame");
    }
};
extern "C" {
uint32_t DEKOPHONY_CALL dekophony_ac4_ajoc_abi_version(void) {
    return DEKOPHONY_AC4_AJOC_ABI_VERSION;
}
const char* DEKOPHONY_CALL dekophony_ac4_ajoc_last_error(const char** stage) {
    return dekophony::module_api::last_error(stage);
}
int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_create(const char* path, int32_t target_level,
                                                 dekophony_ac4_decoder** out) {
    return invoke([&] {
        if (!out) return invalid("missing decoder output");
        *out = nullptr;
        auto decoder = std::make_unique<dekophony_ac4_decoder>();
        dekophony::ac4::DecodeRequest request;
        request.options.target_level = target_level;
        if (path) request.path = path;
        auto status = path ? decoder->impl.open(request) : decoder->impl.open_stream(request.options);
        if (status.ok()) *out = decoder.release();
        return status;
    });
}
void DEKOPHONY_CALL dekophony_ac4_ajoc_destroy(dekophony_ac4_decoder* decoder) {
    delete decoder;
}
int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_read(dekophony_ac4_decoder* decoder,
                                               dekophony_object_frame* frame, uint32_t* eof) {
    return invoke([&] {
        if (!decoder || !frame || !eof) return invalid("missing decoder, frame or EOF");
        *frame = {};
        bool done = false;
        auto status = decoder->impl.read(decoder->frame, done);
        *eof = done;
        return done || !status.ok() ? status : decoder->publish(*frame);
    });
}
int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_push(dekophony_ac4_decoder* decoder, const uint8_t* packet,
                                               uint32_t bytes) {
    return invoke([&] {
        if (!decoder || !packet || !bytes || bytes > 0xffffffu)
            return invalid("missing decoder or invalid packet");
        return decoder->impl.push_packet({packet, bytes});
    });
}
int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_finish(dekophony_ac4_decoder* decoder) {
    return invoke([&] { return decoder ? decoder->impl.finish() : invalid("missing decoder"); });
}
uint32_t DEKOPHONY_CALL dekophony_ac4_ajoc_ready(const dekophony_ac4_decoder* decoder) {
    return decoder && decoder->impl.ready();
}
int32_t DEKOPHONY_CALL dekophony_ac4_ajoc_pull(dekophony_ac4_decoder* decoder,
                                               dekophony_object_frame* frame) {
    return invoke([&] {
        if (!decoder || !frame) return invalid("missing decoder or frame");
        *frame = {};
        auto status = decoder->impl.pull(decoder->frame);
        return status.ok() ? decoder->publish(*frame) : status;
    });
}
}  // extern "C"
