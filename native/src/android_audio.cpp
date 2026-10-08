#include "android_audio.h"

#if defined(__ANDROID__)

#include "skotel/native_engine.h"

#include <aaudio/AAudio.h>
#include <android/log.h>

#include <atomic>
#include <memory>

namespace skotel {
namespace {

struct AndroidAudioOutput final {
    NativeEngine* engine = nullptr;
    AAudioStream* stream = nullptr;
    std::atomic<aaudio_result_t> callback_error{AAUDIO_OK};
};

constexpr char kLogTag[] = "SkotelAudio";

void log_stream_diagnostics(
    const char* phase,
    AAudioStream* stream,
    const char* operation,
    aaudio_result_t operation_result,
    aaudio_result_t callback_error) {
    const aaudio_stream_state_t state = AAudioStream_getState(stream);
    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "%s: sampleRate=%d format=%d channels=%d deviceId=%d performanceMode=%d "
        "sharingMode=%d framesPerBurst=%d bufferSize=%d bufferCapacity=%d "
        "xruns=%d state=%d(%s) %s=%d(%s) callbackError=%d(%s)",
        phase,
        AAudioStream_getSampleRate(stream),
        static_cast<int>(AAudioStream_getFormat(stream)),
        AAudioStream_getChannelCount(stream),
        AAudioStream_getDeviceId(stream),
        static_cast<int>(AAudioStream_getPerformanceMode(stream)),
        static_cast<int>(AAudioStream_getSharingMode(stream)),
        AAudioStream_getFramesPerBurst(stream),
        AAudioStream_getBufferSizeInFrames(stream),
        AAudioStream_getBufferCapacityInFrames(stream),
        AAudioStream_getXRunCount(stream),
        static_cast<int>(state),
        AAudio_convertStreamStateToText(state),
        operation,
        static_cast<int>(operation_result),
        AAudio_convertResultToText(operation_result),
        static_cast<int>(callback_error),
        AAudio_convertResultToText(callback_error));
}

aaudio_data_callback_result_t data_callback(
    AAudioStream*,
    void* user_data,
    void* audio_data,
    int32_t num_frames) {
    auto* output = static_cast<AndroidAudioOutput*>(user_data);
    if (output != nullptr && output->engine != nullptr) {
        output->engine->render_audio(static_cast<float*>(audio_data), num_frames);
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void error_callback(AAudioStream*, void* user_data, aaudio_result_t error) {
    auto* output = static_cast<AndroidAudioOutput*>(user_data);
    if (output != nullptr) {
        output->callback_error.store(error, std::memory_order_release);
        if (output->engine != nullptr) {
            output->engine->report_stream_error(static_cast<int>(error));
        }
    }
}

} // namespace

std::string android_audio_status_json(void* output_handle) {
    auto* output = static_cast<AndroidAudioOutput*>(output_handle);
    if (output == nullptr || output->stream == nullptr) {
        return "{}";
    }

    AAudioStream* stream = output->stream;
    const aaudio_stream_state_t state = AAudioStream_getState(stream);
    const aaudio_result_t callback_error = output->callback_error.load(std::memory_order_acquire);
    return "{\"sampleRate\":" + std::to_string(AAudioStream_getSampleRate(stream)) +
           ",\"format\":" + std::to_string(static_cast<int>(AAudioStream_getFormat(stream))) +
           ",\"channels\":" + std::to_string(AAudioStream_getChannelCount(stream)) +
           ",\"deviceId\":" + std::to_string(AAudioStream_getDeviceId(stream)) +
           ",\"performanceMode\":" +
           std::to_string(static_cast<int>(AAudioStream_getPerformanceMode(stream))) +
           ",\"sharingMode\":" + std::to_string(static_cast<int>(AAudioStream_getSharingMode(stream))) +
           ",\"framesPerBurst\":" + std::to_string(AAudioStream_getFramesPerBurst(stream)) +
           ",\"bufferSize\":" + std::to_string(AAudioStream_getBufferSizeInFrames(stream)) +
           ",\"bufferCapacity\":" + std::to_string(AAudioStream_getBufferCapacityInFrames(stream)) +
           ",\"xruns\":" + std::to_string(AAudioStream_getXRunCount(stream)) +
           ",\"state\":" + std::to_string(static_cast<int>(state)) +
           ",\"callbackError\":" + std::to_string(static_cast<int>(callback_error)) + "}";
}

bool start_android_audio(NativeEngine* engine, void*& output_handle, std::string& error) {
    auto output = std::make_unique<AndroidAudioOutput>();
    output->engine = engine;

    AAudioStreamBuilder* builder = nullptr;
    aaudio_result_t result = AAudio_createStreamBuilder(&builder);
    if (result != AAUDIO_OK || builder == nullptr) {
        error = "AAudio builder creation failed: " + std::to_string(static_cast<int>(result));
        return false;
    }

    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setSampleRate(builder, 48000);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setDataCallback(builder, data_callback, output.get());
    AAudioStreamBuilder_setErrorCallback(builder, error_callback, output.get());

    result = AAudioStreamBuilder_openStream(builder, &output->stream);
    AAudioStreamBuilder_delete(builder);
    if (result != AAUDIO_OK || output->stream == nullptr) {
        error = "AAudio stream open failed: " + std::to_string(static_cast<int>(result));
        return false;
    }
    if (AAudioStream_getFormat(output->stream) != AAUDIO_FORMAT_PCM_FLOAT ||
        AAudioStream_getChannelCount(output->stream) != 2 ||
        AAudioStream_getSampleRate(output->stream) != 48000) {
        error = "AAudio returned a non-float stereo 48 kHz stream";
        AAudioStream_close(output->stream);
        return false;
    }

    result = AAudioStream_requestStart(output->stream);
    log_stream_diagnostics(
        "start",
        output->stream,
        "requestStart",
        result,
        output->callback_error.load(std::memory_order_acquire));
    if (result != AAUDIO_OK) {
        error = "AAudio stream start failed: " + std::to_string(static_cast<int>(result));
        AAudioStream_close(output->stream);
        return false;
    }
    output_handle = output.release();
    return true;
}

void stop_android_audio(void*& output_handle) noexcept {
    auto* output = static_cast<AndroidAudioOutput*>(output_handle);
    if (output == nullptr) {
        return;
    }
    if (output->stream != nullptr) {
        const aaudio_result_t stop_result = AAudioStream_requestStop(output->stream);
        log_stream_diagnostics(
            "shutdown",
            output->stream,
            "requestStop",
            stop_result,
            output->callback_error.load(std::memory_order_acquire));
        AAudioStream_close(output->stream);
    }
    delete output;
    output_handle = nullptr;
}

} // namespace skotel

#endif
