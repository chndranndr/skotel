#pragma once

#include "skotel/sample_assets.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace skotel {

class NativeEngine final {
public:
    static std::unique_ptr<NativeEngine> create(
        const std::string& bundle,
        std::unique_ptr<SampleAssetSource> asset_source,
        std::string& error);

    ~NativeEngine();

    NativeEngine(const NativeEngine&) = delete;
    NativeEngine& operator=(const NativeEngine&) = delete;

    std::string update(const std::string& source);
    // Validate a new local immutable sample catalog and adopt it for future
    // Updates. Existing Programs and their sample leases retain their catalog.
    bool install_sample_catalog(
        std::unique_ptr<SampleAssetSource> asset_source,
        std::string& catalog_version,
        std::string& error);
    std::string play();
    // Nonblocking interruption signal used by Android callbacks. It only
    // advances the cancellation epoch; pause() still applies playback state.
    void signal_pause() noexcept;
    void pause();
    std::string status();
#if !defined(__ANDROID__)
    // Host proof instrumentation; intentionally absent from the Android API.
    std::string host_check_snapshot();
#endif

    // Used by the host proof only. Android supplies the same call from AAudio.
    void render_host(std::size_t frames, std::vector<float>& interleaved_output);

    // Called from the Android stream error callback. This records the fault
    // for the worker without touching JS, JNI, or a mutex from that callback.
    void report_stream_error(int error_code) noexcept;

    // The audio callback entry point. It is intentionally tiny and
    // allocation-free.
    void render_audio(float* interleaved_output, int frame_count) noexcept;

private:
    explicit NativeEngine(std::shared_ptr<SampleAssetStore> sample_assets);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace skotel
