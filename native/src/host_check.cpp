#include "skotel/native_engine.h"
#include "audio_renderer.h"
#include "skotel/sample_assets.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstdint>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <limits>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kChannels = 2;

bool has_json_bool(const std::string& json, const char* name, bool expected) {
    const std::string needle = std::string("\"") + name + "\":" + (expected ? "true" : "false");
    return json.find(needle) != std::string::npos;
}

bool json_error_contains(const std::string& json, const std::string& text) {
    const std::size_t error_position = json.find("\"error\":\"");
    return error_position != std::string::npos && json.find(text, error_position) != std::string::npos;
}

bool json_error_empty(const std::string& json) {
    return json.find("\"error\":\"\"") != std::string::npos;
}

std::string json_escape(const std::string& value) {
    std::string escaped;
    escaped.reserve(value.size() + 8);
    for (const char character : value) {
        switch (character) {
        case '\\': escaped += "\\\\"; break;
        case '"': escaped += "\\\""; break;
        case '\n': escaped += "\\n"; break;
        case '\r': escaped += "\\r"; break;
        case '\t': escaped += "\\t"; break;
        default: escaped += character; break;
        }
    }
    return escaped;
}

bool json_string_equals(const std::string& json, const char* name, const std::string& expected) {
    return json.find(std::string("\"") + name + "\":\"" + json_escape(expected) + "\"") != std::string::npos;
}

double json_cycle(const std::string& json) {
    const std::size_t position = json.find("\"cycle\":");
    if (position == std::string::npos) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    char* end = nullptr;
    const char* start = json.c_str() + position + 8;
    const double value = std::strtod(start, &end);
    return end == start ? std::numeric_limits<double>::quiet_NaN() : value;
}

double json_number_field(const std::string& json, const char* name) {
    const std::string needle = std::string("\"") + name + "\":";
    const std::size_t position = json.find(needle);
    if (position == std::string::npos) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    char* end = nullptr;
    const char* start = json.c_str() + position + needle.size();
    const double value = std::strtod(start, &end);
    return end == start ? std::numeric_limits<double>::quiet_NaN() : value;
}

std::uint64_t json_generation(const std::string& json) {
    const std::size_t position = json.find("\"generation\":");
    if (position == std::string::npos) {
        return 0;
    }
    char* end = nullptr;
    const char* start = json.c_str() + position + 13;
    return static_cast<std::uint64_t>(std::strtoull(start, &end, 10));
}

std::uint64_t json_unsigned(const std::string& json, const char* name) {
    const std::string needle = std::string("\"") + name + "\":";
    const std::size_t position = json.find(needle);
    if (position == std::string::npos) {
        return 0;
    }
    char* end = nullptr;
    const char* start = json.c_str() + position + needle.size();
    return static_cast<std::uint64_t>(std::strtoull(start, &end, 10));
}

bool has_finite_nonnegative_update_timing(const std::string& json) {
    for (const char* field : {
             "requestQueuePreflightMs",
             "quickJsRuntimeCreationMs",
             "runtimeBundleLoadMs",
             "codeEvaluationMs",
             "initialQueryMs",
             "conversionAdoptionMs",
             "totalUpdateMs",
         }) {
        const std::string needle = std::string("\"") + field + "\":";
        const std::size_t position = json.find(needle);
        if (position == std::string::npos) {
            return false;
        }
        char* end = nullptr;
        const char* start = json.c_str() + position + needle.size();
        const double value = std::strtod(start, &end);
        if (end == start || !std::isfinite(value) || value < 0.0) {
            return false;
        }
    }
    return true;
}

bool nonzero_finite(const std::vector<float>& samples) {
    bool nonzero = false;
    for (const float sample : samples) {
        if (!std::isfinite(sample)) {
            return false;
        }
        if (std::abs(sample) > 1e-5F) {
            nonzero = true;
        }
    }
    return nonzero;
}

bool nonzero_finite_window(const std::vector<float>& samples, std::size_t begin_frame, std::size_t end_frame) {
    const std::size_t begin = std::min(begin_frame * static_cast<std::size_t>(kChannels), samples.size());
    const std::size_t end = std::min(end_frame * static_cast<std::size_t>(kChannels), samples.size());
    bool nonzero = false;
    for (std::size_t i = begin; i < end; ++i) {
        if (!std::isfinite(samples[i])) {
            return false;
        }
        if (std::abs(samples[i]) > 1e-5F) {
            nonzero = true;
        }
    }
    return nonzero;
}

bool silent_finite_window(const std::vector<float>& samples, std::size_t begin_frame, std::size_t end_frame) {
    if (end_frame < begin_frame || end_frame > samples.size() / kChannels) {
        return false;
    }
    const std::size_t begin = begin_frame * static_cast<std::size_t>(kChannels);
    const std::size_t end = end_frame * static_cast<std::size_t>(kChannels);
    for (std::size_t i = begin; i < end; ++i) {
        if (!std::isfinite(samples[i]) || std::abs(samples[i]) > 1e-7F) {
            return false;
        }
    }
    return true;
}

using GardenReferences = std::array<skotel::PreparedSamplePtr, 3>;

bool load_default_garden_samples(const std::string& asset_root, GardenReferences& samples) {
    skotel::SampleAssetStore store(skotel::make_directory_sample_asset_source(asset_root));
    std::string error;
    if (!store.initialize(error)) {
        return false;
    }
    constexpr const char* kAliases[] = {"bd", "sd", "hh"};
    for (std::size_t index = 0; index < samples.size(); ++index) {
        const auto* const variants = store.resolve_alias(kAliases[index]);
        if (variants == nullptr) {
            return false;
        }
        const auto first_variant = std::find_if(
            variants->begin(), variants->end(),
            [](const skotel::SampleAssetEntry& entry) { return entry.variant == 0; });
        if (first_variant == variants->end()) {
            return false;
        }
        skotel::SamplePrepareResult prepared = store.prepare(*first_variant);
        if (prepared.sample == nullptr) {
            return false;
        }
        samples[index] = prepared.sample;
    }
    return true;
}

float default_sample_attack(std::size_t age_frames) {
    return age_frames < 48U ? static_cast<float>(age_frames) / 48.0F : 1.0F;
}

bool garden_sequence_matches(
    const std::vector<float>& audio,
    const GardenReferences& samples,
    std::size_t onset_spacing_frames,
    float gain) {
    if (audio.size() % kChannels != 0 || onset_spacing_frames == 0 ||
        std::any_of(samples.begin(), samples.end(), [](const auto& sample) { return sample == nullptr; })) {
        return false;
    }
    std::vector<float> expected(audio.size(), 0.0F);
    constexpr std::size_t kEventsPerCycle[] = {0, 1, 2, 1};
    const std::size_t total_frames = audio.size() / kChannels;
    std::size_t onset = 0;
    std::size_t event_index = 0;
    while (onset < total_frames) {
        const skotel::PreparedSample& sample = *samples[kEventsPerCycle[event_index % 4]];
        if (sample.frame_count > std::numeric_limits<std::size_t>::max() / kChannels) {
            return false;
        }
        const std::size_t copy_frames = std::min(
            static_cast<std::size_t>(sample.frame_count), total_frames - onset);
        for (std::size_t frame = 0; frame < copy_frames; ++frame) {
            const std::size_t source = frame * kChannels;
            const std::size_t destination = (onset + frame) * kChannels;
            const float envelope = default_sample_attack(frame);
            expected[destination] += sample.interleaved_pcm[source] * gain * envelope;
            expected[destination + 1] += sample.interleaved_pcm[source + 1] * gain * envelope;
        }
        onset += onset_spacing_frames;
        ++event_index;
    }
    for (std::size_t index = 0; index < audio.size(); ++index) {
        const float wanted = std::clamp(expected[index], -1.0F, 1.0F);
        if (!std::isfinite(audio[index]) || std::abs(audio[index] - wanted) > 1e-4F) {
            return false;
        }
    }
    return true;
}

bool garden_sample_coexists_with_oscillator(
    const std::vector<float>& audio,
    const GardenReferences& samples,
    std::size_t onset_frame) {
    constexpr std::size_t kProbeFrame = 100;
    if (samples[0] == nullptr || samples[0]->frame_count <= kProbeFrame ||
        onset_frame > std::numeric_limits<std::size_t>::max() / kChannels - (kProbeFrame + 1) ||
        audio.size() < (onset_frame + kProbeFrame + 1) * kChannels) {
        return false;
    }
    const double frequency = 440.0 * std::pow(2.0, (48.0 - 69.0) / 12.0);
    const double phase = static_cast<double>(kProbeFrame) * frequency / static_cast<double>(kSampleRate);
    const float oscillator = static_cast<float>(std::sin(phase * 6.283185307179586)) * 0.2F *
                             static_cast<float>(kProbeFrame) / 128.0F;
    const std::size_t sample_offset = (onset_frame + kProbeFrame) * kChannels;
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        const float wanted = std::clamp(
            samples[0]->interleaved_pcm[kProbeFrame * kChannels + channel] *
                    0.8F * default_sample_attack(kProbeFrame) +
                oscillator,
            -1.0F,
            1.0F);
        if (!std::isfinite(audio[sample_offset + channel]) ||
            std::abs(audio[sample_offset + channel] - wanted) > 1e-4F) {
            return false;
        }
    }
    return true;
}

bool garden_sample_matches_window(
    const std::vector<float>& audio,
    const skotel::PreparedSample* sample,
    std::size_t begin_frame,
    std::size_t window_frames,
    float gain,
    float tolerance = 1e-4F,
    std::size_t attack_age_offset = 0U) {
    if (sample == nullptr || audio.size() % kChannels != 0 ||
        sample->frame_count > std::numeric_limits<std::size_t>::max() / kChannels) {
        return false;
    }
    const std::size_t audio_frames = audio.size() / kChannels;
    const std::size_t sample_frames = static_cast<std::size_t>(sample->frame_count);
    if (begin_frame > audio_frames || window_frames > audio_frames - begin_frame ||
        window_frames > sample_frames) {
        return false;
    }
    for (std::size_t frame = 0; frame < window_frames; ++frame) {
        const std::size_t source = frame * kChannels;
        const std::size_t output = (begin_frame + frame) * kChannels;
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const float wanted = std::clamp(
                sample->interleaved_pcm[source + channel] * gain *
                    default_sample_attack(attack_age_offset + frame),
                -1.0F,
                1.0F);
            if (!std::isfinite(audio[output + channel]) ||
                std::abs(audio[output + channel] - wanted) > tolerance) {
                return false;
            }
        }
    }
    return true;
}

bool garden_positive_nudge_matches_window(
    const std::vector<float>& audio,
    const skotel::PreparedSample* sample,
    std::size_t nominal_frame,
    std::size_t actual_start_frame,
    std::size_t window_frames,
    float gain,
    std::size_t release_frames) {
    if (sample == nullptr || audio.size() % kChannels != 0 ||
        actual_start_frame < nominal_frame ||
        actual_start_frame > audio.size() / kChannels ||
        window_frames > audio.size() / kChannels - actual_start_frame ||
        sample->frame_count > std::numeric_limits<std::size_t>::max() / kChannels) {
        return false;
    }
    const std::size_t sample_frames = static_cast<std::size_t>(sample->frame_count);
    const std::size_t nominal_age_at_actual_start = actual_start_frame - nominal_frame;
    for (std::size_t age = 0; age < window_frames; ++age) {
        const std::size_t nominal_age = nominal_age_at_actual_start + age;
        float envelope = 0.0F;
        if (nominal_age < 48U) {
            envelope = static_cast<float>(nominal_age) / 48.0F;
        } else if (nominal_age < 96U) {
            envelope = 1.0F;
        } else if (nominal_age < sample_frames) {
            envelope = 1.0F;
        } else if (nominal_age - sample_frames < release_frames) {
            envelope = 1.0F - static_cast<float>(nominal_age - sample_frames) /
                static_cast<float>(release_frames);
        }
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const float source = age < sample_frames
                ? sample->interleaved_pcm[age * kChannels + channel]
                : 0.0F;
            const float wanted = std::clamp(source * gain * envelope, -1.0F, 1.0F);
            const float actual = audio[(actual_start_frame + age) * kChannels + channel];
            if (!std::isfinite(actual) || std::abs(actual - wanted) > 1e-4F) {
                return false;
            }
        }
    }
    return true;
}

void write_u16(std::ofstream& output, std::uint16_t value) {
    output.put(static_cast<char>(value & 0xffU));
    output.put(static_cast<char>((value >> 8U) & 0xffU));
}

void write_u32(std::ofstream& output, std::uint32_t value) {
    output.put(static_cast<char>(value & 0xffU));
    output.put(static_cast<char>((value >> 8U) & 0xffU));
    output.put(static_cast<char>((value >> 16U) & 0xffU));
    output.put(static_cast<char>((value >> 24U) & 0xffU));
}

bool write_wav(const std::string& path, const std::vector<float>& samples) {
    if (samples.empty() || samples.size() > (std::numeric_limits<std::uint32_t>::max() / 2U)) {
        return false;
    }
    const std::filesystem::path output_path(path);
    const std::filesystem::path parent_path = output_path.parent_path();
    std::error_code directory_error;
    if (!parent_path.empty()) {
        std::filesystem::create_directories(parent_path, directory_error);
        if (directory_error) {
            return false;
        }
    }
    std::ofstream output(output_path, std::ios::binary);
    if (!output) {
        return false;
    }

    const std::uint32_t data_bytes = static_cast<std::uint32_t>(samples.size() * sizeof(std::int16_t));
    const std::uint32_t riff_size = 36U + data_bytes;
    output.write("RIFF", 4);
    write_u32(output, riff_size);
    output.write("WAVE", 4);
    output.write("fmt ", 4);
    write_u32(output, 16);
    write_u16(output, 1);
    write_u16(output, kChannels);
    write_u32(output, kSampleRate);
    write_u32(output, kSampleRate * kChannels * sizeof(std::int16_t));
    write_u16(output, static_cast<std::uint16_t>(kChannels * sizeof(std::int16_t)));
    write_u16(output, 16);
    output.write("data", 4);
    write_u32(output, data_bytes);
    for (const float sample : samples) {
        const float clamped = std::clamp(sample, -1.0F, 1.0F);
        const auto pcm = static_cast<std::int16_t>(std::lrint(clamped * 32767.0F));
        write_u16(output, static_cast<std::uint16_t>(pcm));
    }
    return output.good();
}

std::string read_file(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return {};
    }
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

bool mutate_first_wav_data_byte(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    char header[12]{};
    input.read(header, sizeof(header));
    if (input.gcount() != static_cast<std::streamsize>(sizeof(header)) ||
        std::string(header, 4) != "RIFF" || std::string(header + 8, 4) != "WAVE") {
        return false;
    }
    for (;;) {
        char chunk_header[8]{};
        input.read(chunk_header, sizeof(chunk_header));
        if (input.gcount() != static_cast<std::streamsize>(sizeof(chunk_header))) {
            return false;
        }
        const auto byte = [](char value) { return static_cast<std::uint32_t>(static_cast<unsigned char>(value)); };
        const std::uint32_t chunk_bytes = byte(chunk_header[4]) | (byte(chunk_header[5]) << 8U) |
            (byte(chunk_header[6]) << 16U) | (byte(chunk_header[7]) << 24U);
        const std::streamoff payload_offset = static_cast<std::streamoff>(input.tellg());
        if (payload_offset < 0) {
            return false;
        }
        if (std::string(chunk_header, 4) == "data" && chunk_bytes > 0) {
            char sample_byte = 0;
            input.read(&sample_byte, 1);
            if (!input) {
                return false;
            }
            input.close();
            std::fstream output(path, std::ios::binary | std::ios::in | std::ios::out);
            output.seekp(payload_offset);
            output.put(static_cast<char>(static_cast<unsigned char>(sample_byte) ^ 0x01U));
            return static_cast<bool>(output);
        }
        const std::streamoff skip =
            static_cast<std::streamoff>(chunk_bytes) + static_cast<std::streamoff>(chunk_bytes & 1U);
        input.seekg(skip, std::ios::cur);
        if (!input) {
            return false;
        }
    }
}

class TemporarySampleDirectory final {
public:
    explicit TemporarySampleDirectory(const std::string& label) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                ("skotel-sample-" + label + "-" + std::to_string(stamp));
        std::filesystem::create_directories(path_);
    }

    ~TemporarySampleDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    std::filesystem::path path_;
};

class BlockingSampleAssetSource final : public skotel::SampleAssetSource {
public:
    explicit BlockingSampleAssetSource(const std::string& root)
        : source_(skotel::make_directory_sample_asset_source(root)) {}

    bool read(
        const std::string& logical_path,
        std::size_t maximum_bytes,
        std::vector<std::uint8_t>& bytes,
        std::string& error) const override {
        if (logical_path != "samples/garden/manifest.tsv") {
            std::unique_lock<std::mutex> lock(mutex_);
            if (!blocked_once_) {
                blocked_once_ = true;
                entered_ = true;
                condition_.notify_all();
                condition_.wait(lock, [this] { return released_; });
            }
        }
        return source_->read(logical_path, maximum_bytes, bytes, error);
    }

    bool wait_until_payload_read(std::chrono::milliseconds timeout) const {
        std::unique_lock<std::mutex> lock(mutex_);
        return condition_.wait_for(lock, timeout, [this] { return entered_; });
    }

    bool payload_read_is_blocked() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return entered_ && !released_;
    }

    void release_payload_read() const {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            released_ = true;
        }
        condition_.notify_all();
    }

private:
    std::unique_ptr<skotel::SampleAssetSource> source_;
    mutable std::mutex mutex_;
    mutable std::condition_variable condition_;
    mutable bool blocked_once_ = false;
    mutable bool entered_ = false;
    mutable bool released_ = false;
};

class DelayedSampleAssetSource final : public skotel::SampleAssetSource {
public:
    DelayedSampleAssetSource(const std::string& root, std::chrono::milliseconds delay)
        : source_(skotel::make_directory_sample_asset_source(root)), delay_(delay) {}

    bool read(
        const std::string& logical_path,
        std::size_t maximum_bytes,
        std::vector<std::uint8_t>& bytes,
        std::string& error) const override {
        const bool payload = logical_path != "samples/garden/manifest.tsv";
        if (payload) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                payload_reads_.fetch_add(1, std::memory_order_release);
                payload_read_started_ = true;
                payload_read_started_at_ = std::chrono::steady_clock::now();
            }
            condition_.notify_all();
            std::this_thread::sleep_for(delay_);
        }
        const bool read = source_->read(logical_path, maximum_bytes, bytes, error);
        if (payload) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                payload_read_completed_ = true;
                payload_read_completed_at_ = std::chrono::steady_clock::now();
            }
            condition_.notify_all();
        }
        return read;
    }

    std::uint32_t payload_reads() const noexcept {
        return payload_reads_.load(std::memory_order_acquire);
    }

    bool wait_for_payload_read_started(std::chrono::milliseconds timeout) const {
        std::unique_lock<std::mutex> lock(mutex_);
        return condition_.wait_for(lock, timeout, [this] { return payload_read_started_; });
    }

    bool wait_for_payload_read_completion(std::chrono::milliseconds timeout) const {
        std::unique_lock<std::mutex> lock(mutex_);
        return condition_.wait_for(lock, timeout, [this] { return payload_read_completed_; });
    }

    std::chrono::steady_clock::time_point payload_read_completed_at() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return payload_read_completed_at_;
    }

private:
    std::unique_ptr<skotel::SampleAssetSource> source_;
    const std::chrono::milliseconds delay_;
    mutable std::atomic<std::uint32_t> payload_reads_{0};
    mutable std::mutex mutex_;
    mutable std::condition_variable condition_;
    mutable bool payload_read_started_ = false;
    mutable bool payload_read_completed_ = false;
    mutable std::chrono::steady_clock::time_point payload_read_started_at_{};
    mutable std::chrono::steady_clock::time_point payload_read_completed_at_{};
};

std::unique_ptr<skotel::NativeEngine> create_engine(
    const std::string& bundle,
    const std::string& asset_root,
    std::string& error) {
    return skotel::NativeEngine::create(
        bundle, skotel::make_directory_sample_asset_source(asset_root), error);
}

bool prepare_sample(
    const std::string& asset_root,
    const std::string& alias,
    std::uint32_t variant,
    const std::string& pitch_key,
    skotel::PreparedSamplePtr& sample) {
    skotel::SampleAssetStore store(skotel::make_directory_sample_asset_source(asset_root));
    std::string error;
    if (!store.initialize(error)) {
        return false;
    }
    const auto* const variants = store.resolve_alias(alias);
    if (variants == nullptr) {
        return false;
    }
    const auto selected = std::find_if(
        variants->begin(),
        variants->end(),
        [variant, &pitch_key](const skotel::SampleAssetEntry& entry) {
            return entry.variant == variant && entry.pitch_key == pitch_key;
        });
    if (selected == variants->end()) {
        return false;
    }
    skotel::SamplePrepareResult prepared = store.prepare(*selected);
    sample = std::move(prepared.sample);
    return sample != nullptr;
}

struct SamplePcmControls {
    double event_begin_frame = 0.0;
    double nudge_frames = 0.0;
    double hold_frames = -1.0;
    double attack_frames = 48.0;
    double decay_frames = 48.0;
    double sustain = 1.0;
    double release_frames = 480.0;
    bool loop = false;
    double loop_begin = 0.0;
    double loop_end = 1.0;
};

bool sample_output_matches(
    const std::vector<float>& audio,
    const skotel::PreparedSample& sample,
    double rate,
    bool reverse,
    double begin,
    double end,
    float gain,
    std::size_t source_frame_offset = 0,
    bool require_natural_silence = false,
    const SamplePcmControls& controls = SamplePcmControls{}) {
    if (audio.size() % kChannels != 0 || sample.frame_count == 0 ||
        sample.frame_count > std::numeric_limits<std::size_t>::max() / kChannels ||
        !std::isfinite(rate) || rate < 0.0 || !std::isfinite(begin) || !std::isfinite(end) || end < begin ||
        !std::isfinite(controls.event_begin_frame) || !std::isfinite(controls.nudge_frames) ||
        !std::isfinite(controls.hold_frames) || !std::isfinite(controls.attack_frames) ||
        !std::isfinite(controls.decay_frames) || !std::isfinite(controls.sustain) ||
        !std::isfinite(controls.release_frames) || controls.attack_frames <= 0.0 ||
        controls.decay_frames <= 0.0 || controls.release_frames < 0.0 ||
        (controls.loop && !(controls.loop_begin >= 0.0 && controls.loop_begin < controls.loop_end &&
                            controls.loop_end <= 1.0))) {
        return false;
    }
    const std::size_t sample_frames = static_cast<std::size_t>(sample.frame_count);
    const std::size_t audio_frames = audio.size() / kChannels;
    const double natural_hold_frames = rate == 0.0
        ? 0.0
        : (end - begin) * static_cast<double>(sample.frame_count) / rate;
    const double hold_frames = std::round(
        controls.hold_frames >= 0.0 ? controls.hold_frames : natural_hold_frames);
    if (!std::isfinite(hold_frames) || hold_frames < 0.0 ||
        hold_frames + controls.release_frames + 480.0 >
            static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
        return false;
    }
    if (require_natural_silence) {
        const double silent_from = controls.event_begin_frame + hold_frames + controls.release_frames;
        if (silent_from >= static_cast<double>(audio_frames)) {
            return false;
        }
        for (std::size_t frame = static_cast<std::size_t>(std::max(0.0, std::ceil(silent_from)));
             frame < audio_frames; ++frame) {
            const std::size_t output_offset = frame * kChannels;
            if (audio[output_offset] != 0.0F || audio[output_offset + 1U] != 0.0F) {
                return false;
            }
        }
    }
    const auto envelope_at_hold_age = [&](double age) {
        if (age < controls.attack_frames) {
            return age / controls.attack_frames;
        }
        if (age < controls.attack_frames + controls.decay_frames) {
            return 1.0 + (age - controls.attack_frames) *
                             (controls.sustain - 1.0) / controls.decay_frames;
        }
        return controls.sustain;
    };
    for (std::size_t frame = 0; frame < audio_frames; ++frame) {
        float expected_left = 0.0F;
        float expected_right = 0.0F;
        const double sample_age = static_cast<double>(frame) - controls.event_begin_frame -
                                  controls.nudge_frames + static_cast<double>(source_frame_offset);
        const double envelope_age =
            static_cast<double>(frame) - controls.event_begin_frame + static_cast<double>(source_frame_offset);
        const double source_stop_age =
            hold_frames + controls.release_frames + 480.0 - controls.nudge_frames;
        double envelope = 1.0;
        if (envelope_age >= 0.0) {
            if (envelope_age < hold_frames) {
                envelope = envelope_at_hold_age(envelope_age);
            } else if (envelope_age < hold_frames + controls.release_frames &&
                       controls.release_frames > 0.0) {
                envelope = envelope_at_hold_age(hold_frames) *
                           (1.0 - (envelope_age - hold_frames) / controls.release_frames);
            } else {
                envelope = 0.0;
            }
        }
        if (rate > 0.0 && sample_age >= 0.0 && sample_age < source_stop_age) {
            double offset = begin * static_cast<double>(sample.frame_count) + sample_age * rate;
            if (controls.loop) {
                const double loop_begin = controls.loop_begin * static_cast<double>(sample.frame_count);
                const double loop_end = controls.loop_end * static_cast<double>(sample.frame_count);
                if (offset >= loop_end) {
                    offset = loop_begin + std::fmod(offset - loop_end, loop_end - loop_begin);
                }
            }
            const double position = reverse
                ? static_cast<double>(sample.frame_count - 1U) - offset
                : offset;
            if (std::isfinite(position) && position >= 0.0 &&
                position < static_cast<double>(sample.frame_count)) {
                const std::size_t first = static_cast<std::size_t>(position);
                const std::size_t second = std::min(first + 1U, sample_frames - 1U);
                const float fraction = static_cast<float>(position - static_cast<double>(first));
                const std::size_t first_offset = first * kChannels;
                const std::size_t second_offset = second * kChannels;
                const float sample_gain = gain * static_cast<float>(envelope);
                expected_left =
                    (sample.interleaved_pcm[first_offset] * (1.0F - fraction) +
                     sample.interleaved_pcm[second_offset] * fraction) * sample_gain;
                expected_right =
                    (sample.interleaved_pcm[first_offset + 1U] * (1.0F - fraction) +
                     sample.interleaved_pcm[second_offset + 1U] * fraction) * sample_gain;
            }
        }
        const std::size_t output_offset = frame * kChannels;
        const std::array<float, 2> expected{
            std::clamp(expected_left, -1.0F, 1.0F),
            std::clamp(expected_right, -1.0F, 1.0F),
        };
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const float actual = audio[output_offset + channel];
            if (!std::isfinite(actual) || std::abs(actual - expected[channel]) > 1e-4F) {
                const float raw_expected = channel == 0 ? expected_left : expected_right;
                const double observed_envelope = envelope != 0.0 && raw_expected != 0.0F
                    ? static_cast<double>(actual) * envelope / static_cast<double>(raw_expected)
                    : std::numeric_limits<double>::quiet_NaN();
                std::cerr << "sample PCM mismatch frame=" << frame
                          << " channel=" << channel
                          << " actual=" << actual
                          << " expected=" << expected[channel]
                          << " raw_expected=" << raw_expected
                          << " expected_envelope=" << envelope
                          << " observed_envelope=" << observed_envelope
                          << " sample_age=" << sample_age
                          << " envelope_age=" << envelope_age
                          << " hold_frames=" << hold_frames
                          << " source_stop_age=" << source_stop_age << '\n';
                return false;
            }
        }
    }
    return true;
}

bool render_sample_case(
    const std::string& bundle,
    const std::string& asset_root,
    const std::string& source,
    const skotel::PreparedSamplePtr& expected_sample,
    double playback_rate,
    bool reverse,
    double begin,
    double end,
    float gain,
    std::size_t frames = 8192,
    bool require_natural_silence = false,
    const SamplePcmControls& expected_controls = SamplePcmControls{}) {
    if (expected_sample == nullptr) {
        return false;
    }
    std::string error;
    std::unique_ptr<skotel::NativeEngine> engine = create_engine(bundle, asset_root, error);
    if (engine == nullptr || !has_json_bool(engine->update("setcps(1); " + source), "ok", true) ||
        !engine->play().empty()) {
        return false;
    }
    std::vector<float> audio;
    engine->render_host(frames, audio);
    return audio.size() == frames * kChannels &&
           sample_output_matches(
               audio,
               *expected_sample,
               playback_rate,
               reverse,
               begin,
               end,
               gain,
               0,
               require_natural_silence,
               expected_controls);
}

bool create_pitch_map_fixture(const std::string& packaged_root, const std::filesystem::path& fixture_root) {
    namespace fs = std::filesystem;
    std::error_code filesystem_error;
    fs::create_directories(fixture_root / "samples/garden", filesystem_error);
    if (filesystem_error) {
        return false;
    }
    const auto copy_payload = [&](const char* path) {
        std::error_code copy_error;
        fs::create_directories((fixture_root / "samples/garden" / fs::path(path)).parent_path(), copy_error);
        if (copy_error) {
            return false;
        }
        fs::copy_file(
            fs::path(packaged_root) / "samples/garden" / path,
            fixture_root / "samples/garden" / path,
            fs::copy_options::overwrite_existing,
            copy_error);
        return !copy_error;
    };
    if (!copy_payload("garden_bd/kick01.wav") || !copy_payload("garden_bd/kick02.wav") ||
        !copy_payload("garden_sd/snare01.wav") || !copy_payload("garden_hh/hihat01.wav")) {
        return false;
    }
    const std::string manifest =
        "SKOTEL-SAMPLE-MANIFEST\t2\nsource\tfixture\nversion\tv1\n"
        "entry\tfixture_keys\tkeys\t0\tgarden_bd/kick01.wav\t143672\tE286B785B1CD9745C1880E43E4FA05C797DDE75A900869810A6B1B463E7BD5CA\tC3\n"
        "entry\tfixture_keys\tkeys\t1\tgarden_bd/kick02.wav\t136640\t59C9FDE53142C0D55B96F9BC1167C20C0A3817D03DA94459C1A2D9FC9F683D99\tC3\n"
        "entry\tfixture_keys\tkeys\t0\tgarden_sd/snare01.wav\t188672\tE7461B0E4B6534DDAD1E22CB79D9D04897169E549325CEE672B24CAC67DC3313\tE3\n"
        "entry\tfixture_keys\tkeys\t0\tgarden_hh/hihat01.wav\t190082\t24C5A2F1658ED0DA0F76892941D6C4242374D8872036A79279A8A9E3E18FB7CF\t_ignored\n";
    std::ofstream output(fixture_root / "samples/garden/manifest.tsv", std::ios::binary);
    output.write(manifest.data(), static_cast<std::streamsize>(manifest.size()));
    return output.good();
}

template <typename Check>
void check_t04_sample_playback(
    const std::string& bundle,
    const std::string& asset_root,
    Check check) {
    skotel::PreparedSamplePtr bd0;
    skotel::PreparedSamplePtr bd1;
    skotel::PreparedSamplePtr bd9;
    skotel::PreparedSamplePtr sd0;
    const bool variants_ready =
        prepare_sample(asset_root, "bd", 0, "", bd0) &&
        prepare_sample(asset_root, "bd", 1, "", bd1) &&
        prepare_sample(asset_root, "bd", 9, "", bd9) &&
        prepare_sample(asset_root, "sd", 0, "", sd0);
    check("T04 Garden selection fixtures are available", variants_ready);
    if (variants_ready) {
        const double sample_duration = static_cast<double>(bd0->frame_count) / kSampleRate;
        check("n=0.5 rounds toward positive infinity to variant 1",
              render_sample_case(bundle, asset_root, R"(s("bd").n(0.5))", bd1, 1.0, false, 0.0, 1.0, 0.8F));
        check("colon variant selects the manifest sample index",
              render_sample_case(bundle, asset_root, R"(s("bd:1"))", bd1, 1.0, false, 0.0, 1.0, 0.8F));
        check("negative n wraps after Math.round",
              render_sample_case(bundle, asset_root, R"(s("bd").n(-1.5))", bd9, 1.0, false, 0.0, 1.0, 0.8F));
        check("malformed n falls back to variant 0",
              render_sample_case(bundle, asset_root, R"(s("bd").n("not-a-number"))", bd0, 1.0, false, 0.0, 1.0, 0.8F));
        check("bank prefix resolves the declared upstream sample map",
              render_sample_case(bundle, asset_root, R"(s("bd").bank("garden"))", bd0, 1.0, false, 0.0, 1.0, 0.8F));
        check("signed speed reverses and scales playback rate",
              render_sample_case(bundle, asset_root, R"(s("bd").speed(-2))", bd0, 2.0, true, 0.0, 1.0, 0.8F));
        check("zero speed is silent",
              render_sample_case(bundle, asset_root, R"(s("bd").speed(0))", bd0, 0.0, false, 0.0, 1.0, 0.8F));
        check("normalized regions offset source frames and set natural duration",
              render_sample_case(bundle, asset_root, R"(s("bd").speed(2).begin(0.25).end(0.75))",
                                 bd0, 2.0, false, 0.25, 0.75, 0.8F));
        check("non-default region naturally stops after its Strudel slice duration",
              render_sample_case(bundle, asset_root, R"(s("bd").speed(2).begin(0.25).end(0.5))",
                                 bd0, 2.0, false, 0.25, 0.5, 0.8F, 8192, true));
        check("negative speed uses the reversed-buffer region offset and natural stop",
              render_sample_case(bundle, asset_root, R"(s("bd").speed(-2).begin(0.25).end(0.5))",
                                 bd0, 2.0, true, 0.25, 0.5, 0.8F, 8192, true));
        check("cycle unit combines decoded-duration rate with a non-default region and natural stop",
              render_sample_case(bundle, asset_root, R"(s("bd").unit("c").begin(0.25).end(0.75))",
                                 bd0, sample_duration, false, 0.25, 0.75, 0.8F, 32768, true));
        check("non-cycle unit leaves playback rate unchanged",
              render_sample_case(bundle, asset_root, R"(s("sd").unit("x"))", sd0, 1.0, false, 0.0, 1.0, 0.8F));
        check("cycle unit multiplies playback rate by decoded duration",
              render_sample_case(bundle, asset_root, R"(s("bd").unit("c"))",
                                 bd0, sample_duration, false, 0.0, 1.0, 0.8F));
        check("sample frequency takes priority over an out-of-range note",
              render_sample_case(bundle, asset_root, R"(s("bd").note("C10").freq(440))",
                                 bd0, std::pow(2.0, 33.0 / 12.0), false, 0.0, 1.0, 0.8F));
        check("sample note parsing accepts repeated accidentals beyond oscillator range",
              render_sample_case(bundle, asset_root, R"(s("bd").note("C##10"))",
                                 bd0, std::pow(2.0, 98.0 / 12.0), false, 0.0, 1.0, 0.8F));
        check("sample MIDI note accepts fractional numeric targets",
              render_sample_case(bundle, asset_root, R"(s("bd").note(60.5))",
                                 bd0, std::pow(2.0, 24.5 / 12.0), false, 0.0, 1.0, 0.8F));
        check("regions beyond the source duration are not clamped",
              render_sample_case(bundle, asset_root, R"(s("bd").begin(1.25).end(1.5))",
                                 bd0, 1.0, false, 1.25, 1.5, 0.8F));
    } else {
        for (const char* const name : {
                 "n=0.5 rounds toward positive infinity to variant 1",
                 "colon variant selects the manifest sample index",
                 "negative n wraps after Math.round",
                 "malformed n falls back to variant 0",
                 "bank prefix resolves the declared upstream sample map",
                 "signed speed reverses and scales playback rate",
                 "zero speed is silent",
                 "normalized regions offset source frames and set natural duration",
                 "non-default region naturally stops after its Strudel slice duration",
                 "negative speed uses the reversed-buffer region offset and natural stop",
                 "cycle unit combines decoded-duration rate with a non-default region and natural stop",
                 "non-cycle unit leaves playback rate unchanged",
                 "cycle unit multiplies playback rate by decoded duration",
                 "sample frequency takes priority over an out-of-range note",
                 "sample note parsing accepts repeated accidentals beyond oscillator range",
                 "sample MIDI note accepts fractional numeric targets",
                 "regions beyond the source duration are not clamped"}) {
            check(name, false);
        }
    }

    TemporarySampleDirectory pitch_map_directory("pitch-map");
    const bool fixture_ready = create_pitch_map_fixture(asset_root, pitch_map_directory.path());
    skotel::PreparedSamplePtr c3;
    skotel::PreparedSamplePtr c3_variant1;
    skotel::PreparedSamplePtr e3;
    const bool pitch_samples_ready =
        fixture_ready &&
        prepare_sample(pitch_map_directory.path().string(), "keys", 0, "C3", c3) &&
        prepare_sample(pitch_map_directory.path().string(), "keys", 1, "C3", c3_variant1) &&
        prepare_sample(pitch_map_directory.path().string(), "keys", 0, "E3", e3);
    check("T04 pitch-map fixture prepares note-key variants and ignores underscore keys", pitch_samples_ready);
    if (pitch_samples_ready) {
        check("equidistant pitch-map keys retain first manifest enumeration order",
              render_sample_case(bundle, pitch_map_directory.path().string(),
                                 R"(s("keys").note("D3"))", c3, std::pow(2.0, 2.0 / 12.0),
                                 false, 0.0, 1.0, 0.8F));
        check("pitch-map n selects the chosen key's variants",
              render_sample_case(bundle, pitch_map_directory.path().string(),
                                 R"(s("keys").note("D3").n(1))", c3_variant1,
                                 std::pow(2.0, 2.0 / 12.0), false, 0.0, 1.0, 0.8F));
        check("nearest pitch-map key transposes relative to that key",
              render_sample_case(bundle, pitch_map_directory.path().string(),
                                 R"(s("keys").note("E3"))", e3, 1.0, false, 0.0, 1.0, 0.8F));
    } else {
        check("equidistant pitch-map keys retain first manifest enumeration order", false);
        check("pitch-map n selects the chosen key's variants", false);
        check("nearest pitch-map key transposes relative to that key", false);
    }
}

template <typename Check>
void check_t05_sample_playback(
    const std::string& bundle,
    const std::string& asset_root,
    Check check) {
    skotel::PreparedSamplePtr bd;
    skotel::PreparedSamplePtr sd;
    skotel::PreparedSamplePtr hh;
    const bool samples_ready =
        prepare_sample(asset_root, "bd", 0, "", bd) &&
        prepare_sample(asset_root, "sd", 0, "", sd);
    const bool hh_ready = prepare_sample(asset_root, "hh", 0, "", hh);
    check("T05 Garden PCM fixtures are available", samples_ready);
    if (!samples_ready) {
        for (const char* const name : {
                 "sample loop points wrap playback",
                 "reverse region loops stay inside the selected region",
                 "explicit duration, ADSR overrides, and gain above one match PCM",
                 "velocity scales sample gain",
                 "partial ADSR retains default decay and sustain",
                 "default ADSR release fades to natural silence",
                 "chop slices native playback",
                 "striate slices native playback",
                 "slice slices native playback",
                 "splice emits cycle-rate sample playback",
                 "fit emits cycle-rate sample playback",
                 "loopAt emits cycle-rate sample playback",
                 "loopAtCps emits cycle-rate sample playback",
                 "positive nudge delays source start",
                 "late negative nudge starts from a nonzero region and retains nominal ADSR timing",
                 "cross-window nudge ordering renders the earlier Garden PCM",
                 "sample nudge beyond the 7-second ordering limit is rejected",
                 "zero-gain cut event fades its predecessor without output",
                 "nudge-inverted cut order selects future predecessor over active older voice",
                 "overdue sample is dropped before cut-group mutation",
                 "cross-query nudge-inverted cut keeps the earlier staged predecessor",
                 "query-boundary quantized cut preserves chronological dispatch order",
                 "same-batch quantized cut dispatches by nominal onset",
                 "same cut group fades only its previous sample voice",
                 "same-onset cut ordering fades both predecessors",
                 "128 active voices retire oldest and continue",
                 "retirement-tail overflow replaces the oldest tail and continues",
                 "dense voice turnover continues without overflow"}) {
            check(name, false);
        }
        return;
    }

    const double sample_duration = static_cast<double>(bd->frame_count) / kSampleRate;
    SamplePcmControls loop_controls;
    loop_controls.hold_frames = 24000.0;
    loop_controls.release_frames = 480.0;
    loop_controls.loop = true;
    loop_controls.loop_begin = 0.25;
    loop_controls.loop_end = 0.75;
    check("sample loop points wrap playback",
          render_sample_case(
              bundle,
              asset_root,
              R"(s("bd").speed(3).loop(1).loopb(0.25).loope(0.75).dur(0.5).rel(0.01))",
              bd,
              3.0,
              false,
              0.0,
              1.0,
              0.8F,
              25000,
              false,
              loop_controls));

    SamplePcmControls reverse_region_loop_controls;
    reverse_region_loop_controls.hold_frames = 24000.0;
    reverse_region_loop_controls.release_frames = 480.0;
    reverse_region_loop_controls.loop = true;
    reverse_region_loop_controls.loop_begin = 0.3;
    reverse_region_loop_controls.loop_end = 0.7;
    check("reverse region loops stay inside the selected region",
          render_sample_case(
              bundle,
              asset_root,
              R"(s("bd").speed(-1).begin(0.25).end(0.75).loop(1).loopBegin(0.3).loopEnd(0.7).duration(0.5).release(0.01))",
              bd,
              1.0,
              true,
              0.25,
              0.75,
              0.8F,
              25000,
              false,
              reverse_region_loop_controls));

    SamplePcmControls envelope_controls;
    envelope_controls.hold_frames = 4800.0;
    envelope_controls.attack_frames = 960.0;
    envelope_controls.decay_frames = 1440.0;
    envelope_controls.sustain = 0.4;
    envelope_controls.release_frames = 2400.0;
    check("explicit duration, ADSR overrides, and gain above one match PCM",
          render_sample_case(
              bundle,
              asset_root,
              R"(s("bd").duration(0.1).attack(0.02).decay(0.03).sustain(0.4).release(0.05).gain(1.25))",
              bd,
              1.0,
              false,
              0.0,
              1.0,
              1.25F,
              9000,
              false,
              envelope_controls));

    check("velocity scales sample gain",
          render_sample_case(
              bundle, asset_root, R"(s("bd").velocity(0.5))", bd, 1.0, false, 0.0, 1.0, 0.4F));

    SamplePcmControls partial_adsr_controls;
    partial_adsr_controls.hold_frames = static_cast<double>(bd->frame_count);
    partial_adsr_controls.attack_frames = 960.0;
    partial_adsr_controls.decay_frames = 48.0;
    partial_adsr_controls.sustain = 1.0;
    check("partial ADSR retains default decay and sustain",
          render_sample_case(
              bundle,
              asset_root,
              R"(s("bd").attack(0.02))",
              bd,
              1.0,
              false,
              0.0,
              1.0,
              0.8F,
              8192,
              false,
              partial_adsr_controls));
    const std::size_t default_adsr_hold_frames = static_cast<std::size_t>(kSampleRate / 5);
    const std::size_t default_adsr_release_frames = static_cast<std::size_t>(kSampleRate / 100);
    SamplePcmControls default_adsr_controls;
    default_adsr_controls.hold_frames = static_cast<double>(default_adsr_hold_frames);
    default_adsr_controls.release_frames = static_cast<double>(default_adsr_release_frames);
    check("default ADSR release fades to natural silence",
          render_sample_case(
              bundle,
              asset_root,
              R"(s("bd").duration(0.2).clip(1))",
              bd,
              1.0,
              false,
              0.0,
              1.0,
              0.8F,
              default_adsr_hold_frames + 2U * default_adsr_release_frames,
              true,
              default_adsr_controls));


    SamplePcmControls clip_controls;
    clip_controls.hold_frames = 12000.0;
    clip_controls.release_frames = 2400.0;
    check("clip duration and release tail match PCM",
          render_sample_case(
              bundle,
              asset_root,
              R"(s("bd").clip(0.25).release(0.05))",
              bd,
              1.0,
              false,
              0.0,
              1.0,
              0.8F,
              15000,
              false,
              clip_controls));

    check("chop slices native playback",
          render_sample_case(
              bundle, asset_root, R"(s("bd").chop(2))", bd, 1.0, false, 0.0, 0.5, 0.8F));
    check("striate slices native playback",
          render_sample_case(
              bundle, asset_root, R"(s("bd").striate(2))", bd, 1.0, false, 0.0, 0.5, 0.8F));
    check("slice slices native playback",
          render_sample_case(
              bundle, asset_root, R"(s("bd").slice(2, "0 1"))", bd, 1.0, false, 0.0, 0.5, 0.8F));
    check("splice emits cycle-rate sample playback",
          render_sample_case(
              bundle, asset_root, R"(s("bd").splice(2, "0 1"))", bd, sample_duration, false, 0.0, 0.5, 0.8F));
    check("loopAt emits cycle-rate sample playback",
          render_sample_case(
              bundle, asset_root, R"(s("bd").loopAt(2))", bd, sample_duration * 0.5, false, 0.0, 1.0, 0.8F));
    check("fit emits cycle-rate sample playback",
          render_sample_case(
              bundle, asset_root, R"(s("bd").fit())", bd, sample_duration, false, 0.0, 1.0, 0.8F));
    check("loopAtCps emits cycle-rate sample playback",
          render_sample_case(
              bundle,
              asset_root,
              R"(s("bd").loopAtCps(2, 1))",
              bd,
              sample_duration * 0.5,
              false,
              0.0,
              1.0,
              0.8F));

    SamplePcmControls positive_nudge;
    positive_nudge.event_begin_frame = 0.0;
    positive_nudge.nudge_frames = 480.0;
    positive_nudge.hold_frames = 9600.0;
    positive_nudge.release_frames = 480.0;
    check("positive nudge delays source start",
          render_sample_case(
              bundle,
              asset_root,
              R"(s("bd").duration(0.2).release(0.01).nudge(0.01))",
              bd,
              1.0,
              false,
              0.0,
              1.0,
              0.8F,
              12000,
              false,
              positive_nudge));

    SamplePcmControls negative_nudge;
    negative_nudge.event_begin_frame = 24000.0;
    negative_nudge.nudge_frames = -480.0;
    negative_nudge.hold_frames = 9600.0;
    negative_nudge.release_frames = 480.0;
    check("negative nudge starts before the ADSR clock",
          render_sample_case(
              bundle,
              asset_root,
              R"(s("~ bd").duration(0.2).release(0.01).nudge(-0.01))",
              bd,
              1.0,
              false,
              0.0,
              1.0,
              0.8F,
              30000,
              false,
              negative_nudge));
    skotel::AudioState late_nudge_state;
    constexpr std::int64_t kLateNudgeCallbackFrame = kSampleRate * 3;
    constexpr std::int64_t kLateNudgeNominalFrame = kSampleRate * 4;
    constexpr std::int64_t kLateNudgeHoldFrames = kSampleRate;
    constexpr double kLateNudgePlaybackRate = 0.09;
    constexpr std::int64_t kLateNudgeAttackFrames = kSampleRate / 20;
    constexpr std::int64_t kLateNudgeDecayFrames = kSampleRate / 10;
    constexpr double kLateNudgeSustain = 0.4;
    constexpr double kLateNudgeRegionBegin = 0.1;
    constexpr double kLateNudgeRegionEnd = 0.9;
    const double late_nudge_offset =
        kLateNudgeRegionBegin * static_cast<double>(bd->frame_count);
    const std::int64_t late_nudge_region_frames = static_cast<std::int64_t>(std::llround(
        (static_cast<long double>(kLateNudgeRegionEnd) -
         static_cast<long double>(kLateNudgeRegionBegin)) *
        static_cast<long double>(bd->frame_count)));
    const double late_nudge_region_end_frame =
        late_nudge_offset + static_cast<double>(late_nudge_region_frames);
    const std::int64_t late_nudge_output_duration_frames = static_cast<std::int64_t>(
        std::llround(static_cast<long double>(late_nudge_region_frames) /
                     static_cast<long double>(kLateNudgePlaybackRate)));
    const std::int64_t late_nudge_release_frames = kSampleRate * 2;
    const std::int64_t late_nudge_adsr_stop =
        kLateNudgeNominalFrame + kLateNudgeHoldFrames + late_nudge_release_frames + 480;
    late_nudge_state.generation.store(1, std::memory_order_release);
    late_nudge_state.playing.store(true, std::memory_order_release);
    late_nudge_state.rendered_frames.store(kLateNudgeCallbackFrame, std::memory_order_release);
    auto late_nudge_events_storage =
        std::make_unique<skotel::SpscEventQueue<skotel::ScheduledEvent,
                                                skotel::kEventQueueCapacity>>();
    auto& late_nudge_events = *late_nudge_events_storage;
    auto late_nudge_renderer_storage =
        std::make_unique<skotel::AudioRenderer>(late_nudge_state, late_nudge_events);
    auto& late_nudge_renderer = *late_nudge_renderer_storage;
    skotel::ScheduledEvent late_nudge_event;
    late_nudge_event.generation = 1;
    late_nudge_event.begin_frame = kLateNudgeNominalFrame;
    late_nudge_event.publication_frame = 0;
    late_nudge_event.sample_start_frame = 0;
    late_nudge_event.end_frame =
        late_nudge_event.sample_start_frame + late_nudge_output_duration_frames;
    late_nudge_event.gain = 0.8F;
    late_nudge_event.sample = bd.get();
    late_nudge_event.sample_offset_frames = late_nudge_offset;
    late_nudge_event.sample_begin = kLateNudgeRegionBegin;
    late_nudge_event.sample_end = kLateNudgeRegionEnd;
    late_nudge_event.playback_rate = kLateNudgePlaybackRate;
    late_nudge_event.sample_speed = kLateNudgePlaybackRate;
    late_nudge_event.sample_hold_end_frame = kLateNudgeNominalFrame + kLateNudgeHoldFrames;
    late_nudge_event.sample_stop_frame = late_nudge_adsr_stop;
    late_nudge_event.sample_attack_frames = static_cast<double>(kLateNudgeAttackFrames);
    late_nudge_event.sample_decay_frames = static_cast<double>(kLateNudgeDecayFrames);
    late_nudge_event.sample_sustain = kLateNudgeSustain;
    late_nudge_event.sample_release_frames = static_cast<double>(late_nudge_release_frames);
    const bool late_nudge_queued = late_nudge_events.push(late_nudge_event);
    const std::size_t late_nudge_stop_index =
        static_cast<std::size_t>(late_nudge_adsr_stop - kLateNudgeCallbackFrame);
    const std::size_t late_nudge_render_frames = late_nudge_stop_index + 2U;
    std::vector<float> late_nudge_audio(late_nudge_render_frames * kChannels, 0.0F);
    late_nudge_renderer.render(
        late_nudge_audio.data(), static_cast<int>(late_nudge_render_frames));
    const std::size_t late_nudge_nominal_index =
        static_cast<std::size_t>(kLateNudgeNominalFrame - kLateNudgeCallbackFrame);
    const std::size_t late_nudge_hold_end_index =
        late_nudge_nominal_index + static_cast<std::size_t>(kLateNudgeHoldFrames);
    const std::size_t late_nudge_release_mid_index =
        late_nudge_hold_end_index + static_cast<std::size_t>(late_nudge_release_frames / 2);
    const std::size_t late_nudge_release_end_index =
        late_nudge_hold_end_index + static_cast<std::size_t>(late_nudge_release_frames);
    const auto late_nudge_envelope = [&](std::size_t frame) {
        const std::int64_t age =
            kLateNudgeCallbackFrame + static_cast<std::int64_t>(frame) - kLateNudgeNominalFrame;
        if (age < 0) {
            return 1.0;
        }
        if (age < kLateNudgeAttackFrames) {
            return static_cast<double>(age) / static_cast<double>(kLateNudgeAttackFrames);
        }
        if (age < kLateNudgeAttackFrames + kLateNudgeDecayFrames) {
            return 1.0 + static_cast<double>(age - kLateNudgeAttackFrames) *
                             (kLateNudgeSustain - 1.0) /
                             static_cast<double>(kLateNudgeDecayFrames);
        }
        if (age < kLateNudgeHoldFrames) {
            return kLateNudgeSustain;
        }
        const std::int64_t release_age = age - kLateNudgeHoldFrames;
        return release_age < late_nudge_release_frames
            ? kLateNudgeSustain *
                  (1.0 - static_cast<double>(release_age) /
                             static_cast<double>(late_nudge_release_frames))
            : 0.0;
    };
    const auto late_nudge_pcm = [&](std::size_t frame, std::size_t channel) {
        const double position =
            late_nudge_offset + static_cast<double>(frame) * kLateNudgePlaybackRate;
        const std::size_t source_first = static_cast<std::size_t>(position);
        const std::size_t source_second =
            std::min(source_first + 1U, static_cast<std::size_t>(bd->frame_count) - 1U);
        const float fraction = static_cast<float>(position - static_cast<double>(source_first));
        const std::size_t first_offset = source_first * kChannels + channel;
        const std::size_t second_offset = source_second * kChannels + channel;
        return (bd->interleaved_pcm[first_offset] * (1.0F - fraction) +
                bd->interleaved_pcm[second_offset] * fraction) *
               0.8F * static_cast<float>(late_nudge_envelope(frame));
    };
    bool late_nudge_matches =
        late_nudge_queued && late_nudge_audio.size() == late_nudge_render_frames * kChannels;
    for (const std::size_t frame : std::array<std::size_t, 9>{
             0U,
             late_nudge_nominal_index,
             late_nudge_nominal_index + static_cast<std::size_t>(kLateNudgeAttackFrames / 2),
             late_nudge_nominal_index + static_cast<std::size_t>(kLateNudgeAttackFrames),
             late_nudge_nominal_index + static_cast<std::size_t>(
                 kLateNudgeAttackFrames + kLateNudgeDecayFrames / 2),
             late_nudge_hold_end_index,
             late_nudge_release_mid_index,
             late_nudge_release_end_index,
             late_nudge_stop_index - 1U}) {
        if (late_nudge_matches) {
            const double source_position =
                late_nudge_offset + static_cast<double>(frame) * kLateNudgePlaybackRate;
            if (frame >= late_nudge_render_frames || !std::isfinite(source_position) ||
                source_position < 0.0 ||
                source_position + 1.0 > late_nudge_region_end_frame ||
                source_position + 1.0 >= static_cast<double>(bd->frame_count)) {
                std::cerr << "late nudge source position out of region: frame=" << frame
                          << " source_position=" << source_position
                          << " region_end=" << late_nudge_region_end_frame << '\n';
                late_nudge_matches = false;
                continue;
            }
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float wanted = late_nudge_pcm(frame, channel);
                const float actual = late_nudge_audio[frame * kChannels + channel];
                if (!std::isfinite(actual) || std::abs(actual - wanted) > 1e-4F) {
                    std::cerr << "late nudge PCM mismatch frame=" << frame
                              << " channel=" << channel
                              << " actual=" << actual << " expected=" << wanted
                              << " source_position=" << source_position
                              << " envelope=" << late_nudge_envelope(frame) << '\n';
                    late_nudge_matches = false;
                    break;
                }
            }
        }
    }
    for (std::size_t frame = late_nudge_stop_index;
         frame <= late_nudge_stop_index + 1U && late_nudge_matches;
         ++frame) {
        if (frame >= late_nudge_render_frames) {
            late_nudge_matches = false;
            break;
        }
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            late_nudge_matches = late_nudge_matches &&
                late_nudge_audio[frame * kChannels + channel] == 0.0F;
        }
    }
    check("late negative nudge starts from a nonzero region and retains nominal ADSR timing",
          late_nudge_matches);
    skotel::AudioState overdue_state;
    overdue_state.playing.store(true, std::memory_order_release);
    overdue_state.rendered_frames.store(100, std::memory_order_release);
    auto overdue_events_storage =
        std::make_unique<skotel::SpscEventQueue<skotel::ScheduledEvent,
                                                skotel::kEventQueueCapacity>>();
    auto& overdue_events = *overdue_events_storage;
    auto overdue_renderer_storage =
        std::make_unique<skotel::AudioRenderer>(overdue_state, overdue_events);
    auto& overdue_renderer = *overdue_renderer_storage;
    skotel::ScheduledEvent overdue_predecessor;
    overdue_predecessor.generation = 1;
    overdue_predecessor.begin_frame = 0;
    overdue_predecessor.publication_frame = 0;
    overdue_predecessor.end_frame = 10000;
    overdue_predecessor.gain = 0.25F;
    overdue_predecessor.sample = bd.get();
    overdue_predecessor.sample_offset_frames = 4096.0;
    overdue_predecessor.sample_start_frame = 100;
    overdue_predecessor.sample_hold_end_frame = 10000;
    overdue_predecessor.sample_stop_frame = 10000;
    overdue_predecessor.sample_cut_group = 7.0;
    overdue_predecessor.sample_has_cut = true;
    skotel::ScheduledEvent overdue_event;
    overdue_event.generation = 1;
    overdue_event.begin_frame = 50;
    overdue_event.publication_frame = 1001;
    overdue_event.end_frame = 10000;
    overdue_event.gain = 0.8F;
    overdue_event.sample = sd.get();
    overdue_event.sample_offset_frames = 4096.0;
    overdue_event.sample_start_frame = 1000;
    overdue_event.sample_hold_end_frame = 10000;
    overdue_event.sample_stop_frame = 10000;
    overdue_event.sample_cut_group = 7.0;
    overdue_event.sample_has_cut = true;
    const bool overdue_events_queued =
        overdue_events.push(overdue_predecessor) && overdue_events.push(overdue_event);
    constexpr std::size_t kOverdueRenderStartFrame = 100;
    constexpr std::size_t kOverdueEventStartFrame = 1000;
    constexpr std::size_t kOverdueProbeBegin =
        kOverdueEventStartFrame - kOverdueRenderStartFrame;
    constexpr std::size_t kOverdueProbeFrames = 481;
    std::vector<float> overdue_audio(
        (kOverdueProbeBegin + kOverdueProbeFrames) * kChannels, 0.0F);
    overdue_renderer.render(
        overdue_audio.data(), static_cast<int>(kOverdueProbeBegin + kOverdueProbeFrames));
    bool overdue_matches = overdue_events_queued;
    for (const std::size_t age : {0U, 48U, 240U, 479U, 480U}) {
        if (overdue_matches) {
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const std::size_t source =
                    (4096U + kOverdueProbeBegin + age) * kChannels + channel;
                const std::size_t output = (kOverdueProbeBegin + age) * kChannels + channel;
                const float wanted = 0.25F * bd->interleaved_pcm[source];
                const float actual = overdue_audio[output];
                overdue_matches = overdue_matches &&
                    std::isfinite(actual) && std::abs(actual - wanted) <= 1e-4F;
            }
        }
    }
    check("overdue sample is dropped before cut-group mutation", overdue_matches);


    std::string nudge_order_create_error;
    std::unique_ptr<skotel::NativeEngine> nudge_order_engine =
        create_engine(bundle, asset_root, nudge_order_create_error);
    const std::string nudge_order_source =
        R"(setcps(1); stack(s("bd").slow(5).nudge(2), s("~ sd").slow(5).nudge(-1)))";
    const std::string nudge_order_update = nudge_order_engine == nullptr
        ? std::string{}
        : nudge_order_engine->update(nudge_order_source);
    const bool nudge_order_started = nudge_order_engine != nullptr &&
        has_json_bool(nudge_order_update, "ok", true) && nudge_order_engine->play().empty();
    constexpr std::size_t kNudgeOrderEarlierStartFrame = static_cast<std::size_t>(kSampleRate * 3 / 2);
    constexpr std::size_t kNudgeOrderProbeFrames = 512;
    std::vector<float> nudge_order_audio;
    if (nudge_order_started) {
        nudge_order_engine->render_host(
            kNudgeOrderEarlierStartFrame + kNudgeOrderProbeFrames, nudge_order_audio);
    }
    SamplePcmControls nudge_order_controls;
    nudge_order_controls.event_begin_frame = static_cast<double>(kSampleRate) * 2.5;
    nudge_order_controls.nudge_frames = -static_cast<double>(kSampleRate);
    check("cross-window nudge ordering renders the earlier Garden PCM",
          nudge_order_started && sample_output_matches(
              nudge_order_audio, *sd, 1.0, false, 0.0, 1.0, 0.8F, 0, false, nudge_order_controls) &&
              nonzero_finite_window(
                  nudge_order_audio, kNudgeOrderEarlierStartFrame,
                  kNudgeOrderEarlierStartFrame + kNudgeOrderProbeFrames));
    std::string cross_query_cut_create_error;
    std::unique_ptr<skotel::NativeEngine> cross_query_cut_engine =
        create_engine(bundle, asset_root, cross_query_cut_create_error);
    const std::string cross_query_cut_update = cross_query_cut_engine == nullptr
        ? std::string{}
        : cross_query_cut_engine->update(
              R"(setcps(1); stack(s("~ bd").slow(3).loop(1).duration(4).release(0.01).nudge(0.7).cut(7).gain(0.8), s("~ sd").slow(4.2).loop(1).duration(4).release(0.01).nudge(-0.005).cut(7).gain(0.8)))");
    const bool cross_query_cut_started = cross_query_cut_engine != nullptr &&
        has_json_bool(cross_query_cut_update, "ok", true) &&
        cross_query_cut_engine->play().empty();
    constexpr std::size_t kCrossQueryCutEarlierStartFrame = kSampleRate * 22 / 10;
    constexpr std::size_t kCrossQueryCutLaterStartFrame =
        kSampleRate * 21 / 10 - kSampleRate / 200;
    constexpr std::size_t kCrossQueryCutProbeEndFrame =
        kCrossQueryCutEarlierStartFrame + 49U;
    std::vector<float> cross_query_cut_audio;
    if (cross_query_cut_started) {
        cross_query_cut_engine->render_host(kCrossQueryCutProbeEndFrame + 1U, cross_query_cut_audio);
    }
    bool cross_query_cut_matches =
        cross_query_cut_started &&
        cross_query_cut_audio.size() == (kCrossQueryCutProbeEndFrame + 1U) * kChannels;
    for (const std::size_t frame : {
             kCrossQueryCutLaterStartFrame,
             kCrossQueryCutLaterStartFrame + 48U,
             kCrossQueryCutLaterStartFrame + 480U,
             kCrossQueryCutEarlierStartFrame,
             kCrossQueryCutEarlierStartFrame + 48U}) {
        if (cross_query_cut_matches) {
            const std::size_t sample_age = frame - kCrossQueryCutLaterStartFrame;
            const std::size_t nominal_begin = kSampleRate * 21U / 10U;
            const float envelope = frame < nominal_begin
                ? 1.0F
                : default_sample_attack(frame - nominal_begin);
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float wanted = std::clamp(
                    0.8F * sd->interleaved_pcm[sample_age * kChannels + channel] * envelope,
                    -1.0F,
                    1.0F);
                const float actual = cross_query_cut_audio[frame * kChannels + channel];
                cross_query_cut_matches = cross_query_cut_matches &&
                    std::isfinite(actual) && std::abs(actual - wanted) <= 1e-4F;
            }
        }
    }
    check("cross-query nudge-inverted cut keeps the earlier staged predecessor",
          cross_query_cut_matches);
    std::string query_boundary_cut_create_error;
    std::unique_ptr<skotel::NativeEngine> query_boundary_cut_engine =
        create_engine(bundle, asset_root, query_boundary_cut_create_error);
    const std::string query_boundary_cut_update = query_boundary_cut_engine == nullptr
        ? std::string{}
        : query_boundary_cut_engine->update(
              R"(setcps(1); stack(s("hh").slow(5).gain(0).cut(10), s("~ bd").slow(3.99999).duration(4).release(0.01).cut(9).gain(0.8), s("~ sd").slow(4.00001).duration(4).release(0.01).cut(9).gain(0.8)))");
    const bool query_boundary_cut_started = hh_ready && query_boundary_cut_engine != nullptr &&
        has_json_bool(query_boundary_cut_update, "ok", true) &&
        query_boundary_cut_engine->play().empty();
    constexpr std::size_t kQueryBoundaryCutFrame = kSampleRate * 2U;
    constexpr std::size_t kQueryBoundaryCutProbeEndFrame =
        kQueryBoundaryCutFrame + 480U;
    std::vector<float> query_boundary_cut_audio;
    if (query_boundary_cut_started) {
        query_boundary_cut_engine->render_host(kQueryBoundaryCutProbeEndFrame + 1U,
                                               query_boundary_cut_audio);
    }
    bool query_boundary_cut_matches =
        query_boundary_cut_started &&
        query_boundary_cut_audio.size() == (kQueryBoundaryCutProbeEndFrame + 1U) * kChannels;
    for (const std::size_t frame : {
             kQueryBoundaryCutFrame + 48U,
             kQueryBoundaryCutFrame + 100U,
             kQueryBoundaryCutFrame + 479U,
             kQueryBoundaryCutFrame + 480U}) {
        if (query_boundary_cut_matches) {
            const std::size_t age = frame - kQueryBoundaryCutFrame;
            const float predecessor_fade = age >= 480U
                ? 0.0F
                : static_cast<float>(480U - age) / 480.0F;
            const std::size_t bd_frame = age % static_cast<std::size_t>(bd->frame_count);
            const std::size_t sd_frame = age % static_cast<std::size_t>(sd->frame_count);
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float bd_sample =
                    bd->interleaved_pcm[bd_frame * kChannels + channel] *
                    default_sample_attack(age);
                const float sd_sample =
                    sd->interleaved_pcm[sd_frame * kChannels + channel] *
                    default_sample_attack(age);
                const float wanted = std::clamp(
                    0.8F * (bd_sample * predecessor_fade + sd_sample), -1.0F, 1.0F);
                const float actual = query_boundary_cut_audio[frame * kChannels + channel];
                query_boundary_cut_matches = query_boundary_cut_matches &&
                    std::isfinite(actual) && std::abs(actual - wanted) <= 1e-4F;
            }
        }
    }
    check("query-boundary quantized cut preserves chronological dispatch order",
          query_boundary_cut_matches);
    std::string rounded_onset_cut_create_error;
    std::unique_ptr<skotel::NativeEngine> rounded_onset_cut_engine =
        create_engine(bundle, asset_root, rounded_onset_cut_create_error);
    const std::string rounded_onset_cut_update = rounded_onset_cut_engine == nullptr
        ? std::string{}
        : rounded_onset_cut_engine->update(
              R"(setcps(1); stack(s("bd").late(0.000001).cut(11), s("sd").cut(11)))");
    const bool rounded_onset_cut_started = rounded_onset_cut_engine != nullptr &&
        has_json_bool(rounded_onset_cut_update, "ok", true) &&
        rounded_onset_cut_engine->play().empty();
    constexpr std::size_t kRoundedOnsetCutProbeFrames = 512U;
    std::vector<float> rounded_onset_cut_audio;
    if (rounded_onset_cut_started) {
        rounded_onset_cut_engine->render_host(
            kRoundedOnsetCutProbeFrames, rounded_onset_cut_audio);
    }
    // At 1 cycle/s, the first branch is 0.048 frames later but remains in the
    // same rounded native frame; stack query order is later branch before earlier.
    bool rounded_onset_cut_matches = rounded_onset_cut_started &&
        rounded_onset_cut_audio.size() == kRoundedOnsetCutProbeFrames * kChannels;
    for (std::size_t frame = 0;
         frame < kRoundedOnsetCutProbeFrames && rounded_onset_cut_matches;
         ++frame) {
        const float attack = default_sample_attack(frame);
        const float predecessor_fade = frame >= 480U
            ? 0.0F
            : static_cast<float>(480U - frame) / 480.0F;
        const std::size_t bd_frame = frame % static_cast<std::size_t>(bd->frame_count);
        const std::size_t sd_frame = frame % static_cast<std::size_t>(sd->frame_count);
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const float bd_sample =
                bd->interleaved_pcm[bd_frame * kChannels + channel] * attack;
            const float sd_sample =
                sd->interleaved_pcm[sd_frame * kChannels + channel] * attack * predecessor_fade;
            const float wanted = std::clamp(0.8F * (bd_sample + sd_sample), -1.0F, 1.0F);
            const float actual = rounded_onset_cut_audio[frame * kChannels + channel];
            rounded_onset_cut_matches = std::isfinite(actual) &&
                std::abs(actual - wanted) <= 1e-4F;
            if (!rounded_onset_cut_matches) {
                std::cerr << "same-batch quantized cut PCM mismatch frame=" << frame
                          << " channel=" << channel << " actual=" << actual
                          << " expected=" << wanted << '\n';
                break;
            }
        }
    }
    check("same-batch quantized cut dispatches by nominal onset",
          rounded_onset_cut_matches);

    std::string nudge_limit_create_error;
    std::unique_ptr<skotel::NativeEngine> nudge_limit_engine =
        create_engine(bundle, asset_root, nudge_limit_create_error);
    const std::string nudge_limit_update = nudge_limit_engine == nullptr
        ? std::string{}
        : nudge_limit_engine->update(
              R"(setcps(1); stack(s("bd").nudge(7), s("sd").nudge(-7)))");
    const std::string rejected_nudge_update = nudge_limit_engine == nullptr
        ? std::string{}
        : nudge_limit_engine->update(R"(s("bd").nudge(7.01))");
    check("sample nudge beyond the 7-second ordering limit is rejected",
          nudge_limit_engine != nullptr &&
              has_json_bool(nudge_limit_update, "ok", true) &&
              has_json_bool(rejected_nudge_update, "ok", false) &&
              json_error_contains(rejected_nudge_update, "7-second ordering limit"));


    std::string cut_source =
        R"(setcps(1); stack(s("bd ~ bd ~").cut(1).loop(1).clip(4), s("sd ~ ~ ~").cut(2).loop(1).clip(4)))";
    std::string cut_create_error;
    std::unique_ptr<skotel::NativeEngine> cut_engine =
        create_engine(bundle, asset_root, cut_create_error);
    const std::string cut_update = cut_engine == nullptr ? std::string{} : cut_engine->update(cut_source);
    const bool cut_started = cut_engine != nullptr &&
        has_json_bool(cut_update, "ok", true) && cut_engine->play().empty();
    std::vector<float> cut_audio;
    if (cut_started) {
        cut_engine->render_host(24500U, cut_audio);
    }
    const auto sample_at = [](const skotel::PreparedSample& sample, std::size_t age, std::size_t channel) {
        const std::size_t frame = age % static_cast<std::size_t>(sample.frame_count);
        return sample.interleaved_pcm[frame * kChannels + channel] *
               default_sample_attack(age);
    };
    std::string zero_gain_cut_create_error;
    std::unique_ptr<skotel::NativeEngine> zero_gain_cut_engine =
        create_engine(bundle, asset_root, zero_gain_cut_create_error);
    const std::string zero_gain_cut_update = zero_gain_cut_engine == nullptr
        ? std::string{}
        : zero_gain_cut_engine->update(
              R"(setcps(1); stack(s("bd").cut(4).loop(1).clip(4).gain(0.1), s("sd").cut(4).gain(0)))");
    const bool zero_gain_cut_started = zero_gain_cut_engine != nullptr &&
        has_json_bool(zero_gain_cut_update, "ok", true) && zero_gain_cut_engine->play().empty();
    std::vector<float> zero_gain_cut_audio;
    if (zero_gain_cut_started) {
        zero_gain_cut_engine->render_host(481U, zero_gain_cut_audio);
    }
    bool zero_gain_cut_matches =
        zero_gain_cut_started && zero_gain_cut_audio.size() == 481U * kChannels;
    for (const std::size_t frame : {48U, 100U, 479U, 480U}) {
        if (zero_gain_cut_matches) {
            const float fade = frame >= 480U ? 0.0F : static_cast<float>(480U - frame) / 480.0F;
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float wanted = 0.1F * sample_at(*bd, frame, channel) * fade;
                const float actual = zero_gain_cut_audio[frame * kChannels + channel];
                const bool matches =
                    std::isfinite(actual) && std::abs(actual - wanted) <= 1e-4F;
                if (!matches) {
                    std::cerr << "zero-gain cut PCM mismatch frame=" << frame
                              << " channel=" << channel << " actual=" << actual
                              << " expected=" << wanted << '\n';
                    zero_gain_cut_matches = false;
                    break;
                }
                zero_gain_cut_matches = zero_gain_cut_matches && matches;
            }
        }
    }
    check("zero-gain cut event fades its predecessor without output", zero_gain_cut_matches);

    std::string inverted_cut_create_error;
    std::unique_ptr<skotel::NativeEngine> inverted_cut_engine =
        create_engine(bundle, asset_root, inverted_cut_create_error);
    const std::string inverted_cut_update = inverted_cut_engine == nullptr
        ? std::string{}
        : inverted_cut_engine->update(
              R"(setcps(10); stack(s("bd").duration(4).cut(5), s("~ sd").duration(4).nudge(0.05).cut(5), s("~ hh").slow(2).duration(4).nudge(-0.05).cut(5)))");
    const bool inverted_cut_started = hh_ready && inverted_cut_engine != nullptr &&
        has_json_bool(inverted_cut_update, "ok", true) && inverted_cut_engine->play().empty();
    constexpr std::size_t kInvertedCutCStartFrame = kSampleRate * 50 / 1000;
    constexpr std::size_t kInvertedCutBStartFrame = kSampleRate * 100 / 1000;
    constexpr std::size_t kInvertedCutBFadeEndFrame = kInvertedCutCStartFrame + 480U;
    constexpr std::size_t kInvertedCutAFadeEndFrame = kInvertedCutBStartFrame + 480U;
    constexpr std::size_t kInvertedCutProbeEndFrame = kInvertedCutAFadeEndFrame;
    std::vector<float> inverted_cut_audio;
    if (inverted_cut_started) {
        inverted_cut_engine->render_host(kInvertedCutProbeEndFrame + 1U, inverted_cut_audio);
    }
    bool inverted_cut_matches =
        inverted_cut_started &&
        inverted_cut_audio.size() == (kInvertedCutProbeEndFrame + 1U) * kChannels;
    for (const std::size_t frame : {
             kInvertedCutCStartFrame, kInvertedCutBStartFrame,
             kInvertedCutBStartFrame + 48U, kInvertedCutAFadeEndFrame}) {
        if (inverted_cut_matches) {
            const float bd_cut = frame < kInvertedCutBStartFrame
                ? 1.0F
                : (frame >= kInvertedCutAFadeEndFrame
                       ? 0.0F
                       : static_cast<float>(kInvertedCutAFadeEndFrame - frame) / 480.0F);
            // The positive-nudge sd starts with bd1 and is audible through its 10 ms cut ramp.
            const float sd_cut = frame < kInvertedCutBStartFrame
                ? 0.0F
                : (frame >= kInvertedCutBStartFrame + 480U
                       ? 0.0F
                       : static_cast<float>(
                             kInvertedCutBStartFrame + 480U - frame) / 480.0F);
            const std::size_t bd_age = frame;
            const std::size_t sd_age = frame < kInvertedCutBStartFrame
                ? 0U
                : frame - kInvertedCutBStartFrame;
            const std::size_t hh_age = frame - kInvertedCutCStartFrame;
            const std::size_t hh_nominal_begin = kSampleRate / 10U;
            const float hh_envelope = frame < hh_nominal_begin
                ? 1.0F
                : default_sample_attack(frame - hh_nominal_begin);
            const std::size_t sd_nominal_begin = kSampleRate / 20U;
            const float sd_envelope = frame < kInvertedCutBStartFrame
                ? 0.0F
                : default_sample_attack(frame - sd_nominal_begin);
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float bd_sample =
                    bd->interleaved_pcm[(bd_age % static_cast<std::size_t>(bd->frame_count)) *
                                        kChannels + channel];
                const float sd_sample =
                    sd->interleaved_pcm[(sd_age % static_cast<std::size_t>(sd->frame_count)) *
                                        kChannels + channel] *
                    sd_envelope * sd_cut;
                const float hh_sample =
                    hh->interleaved_pcm[(hh_age % static_cast<std::size_t>(hh->frame_count)) *
                                        kChannels + channel];
                const float wanted =
                    std::clamp(0.8F * (bd_sample * bd_cut + sd_sample +
                                       hh_sample * hh_envelope), -1.0F, 1.0F);
                const float actual = inverted_cut_audio[frame * kChannels + channel];
                const bool matches =
                    std::isfinite(actual) && std::abs(actual - wanted) <= 1e-4F;
                if (!matches) {
                    std::cerr << "nudge-inverted cut PCM mismatch frame=" << frame
                              << " channel=" << channel << " actual=" << actual
                              << " expected=" << wanted << '\n';
                    inverted_cut_matches = false;
                    break;
                }
                inverted_cut_matches = inverted_cut_matches && matches;
            }
        }
    }
    check("nudge-inverted cut follows Strudel trigger order",
          inverted_cut_matches);

    bool cut_audio_matches = cut_started && cut_audio.size() == 24500U * kChannels;
    for (const std::size_t frame : {24000U, 24100U, 24479U, 24480U}) {
        if (cut_audio_matches) {
            const float old_cut = frame < 24000U
                ? 1.0F
                : (frame >= 24480U ? 0.0F : static_cast<float>(24480U - frame) / 480.0F);
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float wanted = std::clamp(
                    0.8F * (sample_at(*bd, frame, channel) * old_cut +
                            sample_at(*bd, frame - 24000U, channel) +
                            sample_at(*sd, frame, channel)),
                    -1.0F,
                    1.0F);
                const float actual = cut_audio[frame * kChannels + channel];
                const bool matches =
                    std::isfinite(actual) && std::abs(actual - wanted) <= 1e-4F;
                if (!matches) {
                    std::cerr << "same-group cut PCM mismatch frame=" << frame
                              << " channel=" << channel << " actual=" << actual
                              << " expected=" << wanted << '\n';
                    cut_audio_matches = false;
                    break;
                }
                cut_audio_matches = cut_audio_matches && matches;
            }
        }
    }
    check("same cut group fades only its previous sample voice", cut_audio_matches);

    std::string same_onset_cut_create_error;
    std::unique_ptr<skotel::NativeEngine> same_onset_cut_engine =
        create_engine(bundle, asset_root, same_onset_cut_create_error);
    const std::string same_onset_cut_source =
        R"(setcps(1); stack(s("bd").cut(3).loop(1).clip(4).gain(0.1), s("sd").cut(3).loop(1).clip(4).gain(0.1), s("hh").cut(3).loop(1).clip(4).gain(0.1)))";
    const std::string same_onset_cut_update = same_onset_cut_engine == nullptr
        ? std::string{}
        : same_onset_cut_engine->update(same_onset_cut_source);
    const bool same_onset_cut_started = hh_ready && same_onset_cut_engine != nullptr &&
        has_json_bool(same_onset_cut_update, "ok", true) && same_onset_cut_engine->play().empty();
    std::vector<float> same_onset_cut_audio;
    if (same_onset_cut_started) {
        same_onset_cut_engine->render_host(512U, same_onset_cut_audio);
    }
    bool same_onset_cut_matches =
        same_onset_cut_started && same_onset_cut_audio.size() == 512U * kChannels;
    for (const std::size_t frame : {48U, 100U, 479U, 480U}) {
        if (same_onset_cut_matches) {
            const float earlier_cut = frame >= 480U ? 0.0F : static_cast<float>(480U - frame) / 480.0F;
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float wanted = std::clamp(
                    0.1F * (sample_at(*bd, frame, channel) * earlier_cut +
                            sample_at(*sd, frame, channel) * earlier_cut +
                            sample_at(*hh, frame, channel)),
                    -1.0F,
                    1.0F);
                const float actual = same_onset_cut_audio[frame * kChannels + channel];
                const bool matches =
                    std::isfinite(actual) && std::abs(actual - wanted) <= 1e-4F;
                if (!matches) {
                    std::cerr << "same-onset cut PCM mismatch frame=" << frame
                              << " channel=" << channel << " actual=" << actual
                              << " expected=" << wanted << '\n';
                    same_onset_cut_matches = false;
                    break;
                }
                same_onset_cut_matches = same_onset_cut_matches && matches;
            }
        }
    }
    check("same-onset cut ordering fades both predecessors", same_onset_cut_matches);

    const std::string polyphony_source =
        R"(setcps(1); const bd = s("bd").slow(3).loop(1).clip(4).gain(0.001); )"
        R"(const sd = s("sd").slow(3).loop(1).clip(4).gain(0.001); )"
        R"(stack(...Array(128).fill(bd), sd))";
    std::string polyphony_create_error;
    std::unique_ptr<skotel::NativeEngine> polyphony_engine =
        create_engine(bundle, asset_root, polyphony_create_error);
    const std::string polyphony_update =
        polyphony_engine == nullptr ? std::string{} : polyphony_engine->update(polyphony_source);
    const bool polyphony_updated = polyphony_engine != nullptr &&
        has_json_bool(polyphony_update, "ok", true);
    const std::string polyphony_play =
        polyphony_updated ? polyphony_engine->play() : std::string{};
    const bool polyphony_started = polyphony_updated && polyphony_play.empty();
    std::vector<float> polyphony_audio;
    if (polyphony_started) {
        polyphony_engine->render_host(12001U, polyphony_audio);
    }
    bool polyphony_matches = polyphony_started && polyphony_audio.size() == 12001U * kChannels;
    for (const std::size_t frame : {1000U, 11999U, 12000U}) {
        if (polyphony_matches) {
            const float retiring_gain =
                frame >= 12000U ? 0.0F : static_cast<float>(12000U - frame) / 12000.0F;
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float wanted = 0.001F *
                    ((127.0F + retiring_gain) * sample_at(*bd, frame, channel) +
                     sample_at(*sd, frame, channel));
                const float actual = polyphony_audio[frame * kChannels + channel];
                polyphony_matches = polyphony_matches &&
                    std::isfinite(actual) && std::abs(actual - wanted) <= 1e-4F;
            }
        }
    }
    const std::string polyphony_status =
        polyphony_started ? polyphony_engine->status() : std::string{};
    if (!polyphony_matches || !has_json_bool(polyphony_status, "playing", true) ||
        !json_error_empty(polyphony_status) || json_unsigned(polyphony_status, "voiceOverflows") != 0) {
        std::cerr << "128-voice turnover diagnostics: update=" << polyphony_update
                  << "; play=" << polyphony_play
                  << "; pcm_matches=" << polyphony_matches << "; status=" << polyphony_status << '\n';
    }
    check("128 active voices retire oldest and continue",
          polyphony_matches && has_json_bool(polyphony_status, "playing", true) &&
              json_error_empty(polyphony_status) &&
              json_unsigned(polyphony_status, "voiceOverflows") == 0);

    constexpr std::size_t kTailStressEvents = skotel::kMaxVoices * 2 + 1;
    skotel::AudioState tail_state;
    tail_state.playing.store(true, std::memory_order_release);
    auto tail_events_storage =
        std::make_unique<skotel::SpscEventQueue<skotel::ScheduledEvent,
                                                skotel::kEventQueueCapacity>>();
    auto& tail_events = *tail_events_storage;
    auto tail_renderer_storage =
        std::make_unique<skotel::AudioRenderer>(tail_state, tail_events);
    auto& tail_renderer = *tail_renderer_storage;
    bool tail_events_queued = hh_ready;
    for (std::size_t index = 0; index < kTailStressEvents; ++index) {
        skotel::ScheduledEvent event;
        event.generation = 1;
        event.begin_frame = 0;
        event.end_frame = kSampleRate;
        event.gain = index == 0 ? 0.25F : (index + 1 == kTailStressEvents ? 0.5F : 0.001F);
        event.sample = index == 0 ? sd.get() : (index + 1 == kTailStressEvents ? hh.get() : bd.get());
        event.sample_start_frame = 0;
        event.sample_hold_end_frame = kSampleRate;
        event.sample_loop = true;
        event.sample_loop_begin = 0.0;
        event.sample_loop_end = 1.0;
        event.sample_has_cut = index >= kTailStressEvents - 2;
        event.sample_cut_group = 1.0;
        tail_events_queued = tail_events_queued && tail_events.push(event);
    }
    constexpr std::size_t kTailProbeBegin = 512;
    constexpr std::size_t kTailProbeEnd = 1024;
    std::array<float, kTailProbeEnd * kChannels> tail_audio{};
    tail_renderer.render(tail_audio.data(), static_cast<int>(kTailProbeEnd));
    bool tail_audio_matches = tail_events_queued;
    bool oldest_marker_distinct = false;
    for (std::size_t frame = kTailProbeBegin; frame < kTailProbeEnd; ++frame) {
        const float retirement_gain = static_cast<float>(12000U - frame) / 12000.0F;
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const float bd_gain = 0.001F * (128.0F * retirement_gain + 126.0F);
            const float wanted =
                bd_gain * sample_at(*bd, frame, channel) + 0.5F * sample_at(*hh, frame, channel);
            const float with_oldest_marker =
                wanted + 0.25F * retirement_gain * sample_at(*sd, frame, channel);
            const float actual = tail_audio[frame * kChannels + channel];
            oldest_marker_distinct = oldest_marker_distinct ||
                std::abs(with_oldest_marker - wanted) > 1e-4F;
            tail_audio_matches = tail_audio_matches &&
                std::isfinite(actual) && std::abs(actual - wanted) <= 1e-4F;
        }
    }
    check("retirement-tail overflow replaces the oldest tail and continues",
          tail_audio_matches && oldest_marker_distinct &&
              tail_state.voice_overflows.load(std::memory_order_acquire) == 0 &&
              tail_state.playing.load(std::memory_order_acquire));

    const std::string overflow_source =
        R"(setcps(32); const bd = s("bd").slow(3).loop(1).duration(10).gain(0.001); )"
        R"(const sd = s("sd").slow(3).loop(1).duration(10).gain(0.001); )"
        R"(stack(...Array(128).fill(bd), sd))";
    std::string overflow_create_error;
    std::unique_ptr<skotel::NativeEngine> overflow_engine =
        create_engine(bundle, asset_root, overflow_create_error);
    const std::string overflow_update = overflow_engine == nullptr
        ? std::string{}
        : overflow_engine->update(overflow_source);
    const bool overflow_updated = overflow_engine != nullptr &&
        has_json_bool(overflow_update, "ok", true);
    const std::string overflow_play =
        overflow_updated ? overflow_engine->play() : std::string{};
    const bool overflow_started = overflow_updated && overflow_play.empty();
    std::vector<float> overflow_audio;
    if (overflow_started) {
        overflow_engine->render_host(9500U, overflow_audio);
    }
    const std::string overflow_status = overflow_started ? overflow_engine->status() : std::string{};
    const bool overflow_check =
        overflow_started && json_unsigned(overflow_status, "voiceOverflows") == 0 &&
        has_json_bool(overflow_status, "playing", true) && json_error_empty(overflow_status);
    if (!overflow_check) {
        std::cerr << "Dense voice turnover diagnostics: create=" << overflow_create_error
                  << "; update=" << overflow_update
                  << "; play=" << overflow_play
                  << "; status=" << overflow_status << '\n';
    }
    check("dense voice turnover continues without overflow", overflow_check);
}

template <typename Check>
void check_sample_asset_loader(const std::string& bundle, const std::string& asset_root, Check check) {
    namespace fs = std::filesystem;
    const fs::path packaged_root(asset_root);
    skotel::SampleAssetStore store(skotel::make_directory_sample_asset_source(asset_root));
    std::string error;
    const bool initialized = store.initialize(error);
    check("Garden sample manifest initializes", initialized);
    check("logical asset paths allow embedded dot pairs but reject traversal",
          skotel::is_safe_sample_asset_path("samples/garden/kit..a.wav") &&
              !skotel::is_safe_sample_asset_path("samples/garden/../escape.wav"));

    const char* const aliases[] = {"bd", "sd", "hh"};
    const std::size_t expected_variants[] = {10, 4, 4};
    const char* const upstream_maps[] = {"garden_bd", "garden_sd", "garden_hh"};
    std::size_t variant_count = 0;
    std::uint64_t compressed_bytes = 0;
    std::size_t measured_first_pcm_bytes = 0;
    std::size_t measured_last_pcm_bytes = 0;
    bool all_decoded = initialized;
    bool conversion_metadata_valid = initialized;
    bool pcm_valid = initialized;
    skotel::SamplePrepareResult first_lease;
    for (std::size_t alias_index = 0; alias_index < 3; ++alias_index) {
        const auto* const variants = store.resolve_alias(aliases[alias_index]);
        if (variants == nullptr || variants->size() != expected_variants[alias_index]) {
            all_decoded = false;
            conversion_metadata_valid = false;
            pcm_valid = false;
            continue;
        }
        for (const skotel::SampleAssetEntry& entry : *variants) {
            ++variant_count;
            compressed_bytes += entry.compressed_bytes;
            skotel::SamplePrepareResult prepared = store.prepare(entry);
            if (prepared.sample == nullptr) {
                all_decoded = false;
                conversion_metadata_valid = false;
                pcm_valid = false;
                continue;
            }
            const skotel::PreparedSample& sample = *prepared.sample;
            conversion_metadata_valid = conversion_metadata_valid &&
                entry.upstream_map == upstream_maps[alias_index] &&
                sample.conversion.source_channels > 0 && sample.conversion.source_sample_rate > 0 &&
                sample.conversion.output_channels == 2 && sample.conversion.output_sample_rate == 48000;
            pcm_valid = pcm_valid && sample.frame_count > 0 &&
                sample.frame_count <= std::numeric_limits<std::size_t>::max() / 2U &&
                sample.interleaved_pcm.size() == static_cast<std::size_t>(sample.frame_count) * 2U &&
                std::all_of(sample.interleaved_pcm.begin(), sample.interleaved_pcm.end(),
                    [](float value) { return std::isfinite(value); });
            if (alias_index == 0 && entry.variant == 0) {
                measured_first_pcm_bytes = sample.interleaved_pcm.size() * sizeof(float);
                first_lease = std::move(prepared);
            }
            if (alias_index == 0 && entry.variant == 9) {
                measured_last_pcm_bytes = sample.interleaved_pcm.size() * sizeof(float);
            }
        }
    }
    check("all 18 Garden variants decode from packaged files", all_decoded && variant_count == 18);
    check("Garden manifest retains the pinned compressed payload total",
          compressed_bytes == 2413896U);
    check("decoder retains source and F32 stereo 48 kHz conversion metadata",
          conversion_metadata_valid);
    check("decoded PCM is nonempty, interleaved stereo, and finite", pcm_valid);
    check("decoded Garden PCM stays within the bounded cache",
          store.cached_asset_count() == 18 && store.cached_pcm_bytes() <= 32U * 1024U * 1024U);
    std::cout << "Garden sample bytes: compressed=" << compressed_bytes
              << " decoded_pcm=" << store.cached_pcm_bytes() << '\n';

    const auto* const bd = store.resolve_alias("bd");
    skotel::SamplePrepareResult duplicate;
    if (bd != nullptr && !bd->empty()) {
        duplicate = store.prepare(bd->front());
    }
    check("source/version/path identity reuses immutable cached PCM",
          first_lease.sample != nullptr && duplicate.sample == first_lease.sample &&
              first_lease.sample->identity ==
                  store.catalog_version() + ":samples/garden/garden_bd/kick01.wav" &&
              store.cached_asset_count() == 18);

    skotel::SamplePrepareTicket async_ticket;
    skotel::SamplePrepareCompletion async_completion;
    skotel::SamplePrepareScope async_scope{41, 9, store.catalog_version(), 3};
    std::string async_error;
    const bool async_submitted = bd != nullptr && !bd->empty() &&
        store.submit_prepare(bd->front(), async_scope, async_ticket, async_error);
    const bool async_finished = async_submitted &&
        store.wait_prepare(async_ticket, std::chrono::seconds(5));
    const bool async_taken = async_finished && store.take_prepare(async_ticket, async_completion);
    check("sample worker returns a scoped prepared completion",
          async_taken && async_completion.job_id == async_ticket.job_id &&
              async_completion.scope.request_id == async_scope.request_id &&
              async_completion.scope.generation == async_scope.generation &&
              async_completion.scope.catalog_version == async_scope.catalog_version &&
              async_completion.scope.pause_epoch == async_scope.pause_epoch &&
              async_completion.result.sample != nullptr);

    skotel::SamplePrepareTicket cancelled_ticket;
    skotel::SamplePrepareCompletion cancelled_completion;
    const bool cancel_submitted = async_submitted &&
        store.submit_prepare(bd->front(), skotel::SamplePrepareScope{42, 10, store.catalog_version(), 4},
                             cancelled_ticket, async_error);
    if (cancel_submitted) {
        store.cancel_prepare(cancelled_ticket);
    }
    const bool cancel_finished = cancel_submitted &&
        store.wait_prepare(cancelled_ticket, std::chrono::seconds(5));
    const bool cancel_taken = cancel_finished && store.take_prepare(cancelled_ticket, cancelled_completion);
    check("cancelled sample job cannot publish a completion",
          cancel_submitted && cancel_finished && !cancel_taken);

    const std::size_t lru_cache_limit = std::max(measured_first_pcm_bytes, measured_last_pcm_bytes);
    skotel::SampleAssetLimits lru_limits;
    lru_limits.max_sample_pcm_bytes = lru_cache_limit;
    lru_limits.max_cached_pcm_bytes = lru_cache_limit;
    skotel::SampleAssetStore lru_store(
        skotel::make_directory_sample_asset_source(asset_root), lru_limits);
    error.clear();
    const bool lru_initialized = lru_cache_limit > 0 && lru_store.initialize(error);
    const auto* const lru_bd = lru_store.resolve_alias("bd");
    skotel::SamplePrepareResult lru_first = lru_initialized && lru_bd != nullptr
        ? lru_store.prepare(lru_bd->front())
        : skotel::SamplePrepareResult{};
    const bool lru_first_ready = lru_first.sample != nullptr &&
        lru_first.sample->interleaved_pcm.size() * sizeof(float) <= lru_cache_limit;
    const std::shared_ptr<skotel::SampleSlot> lru_first_slot = lru_first.slot;
    lru_first.sample.reset();
    skotel::SamplePrepareResult lru_last = lru_initialized && lru_bd != nullptr && lru_bd->size() > 9
        ? lru_store.prepare(lru_bd->at(9))
        : skotel::SamplePrepareResult{};
    const bool lru_evicted_first = lru_last.sample != nullptr && lru_first_slot != nullptr &&
        lru_first_slot->prepared() == nullptr && lru_store.cached_asset_count() == 1 &&
        lru_store.cached_pcm_bytes() <= lru_cache_limit;
    check("bounded PCM cache evicts idle least-recently-used sample under measured cap",
          lru_initialized && lru_first_ready && lru_evicted_first);
    lru_last.sample.reset();
    skotel::SamplePrepareResult lru_recovered = lru_initialized && lru_bd != nullptr
        ? lru_store.prepare(lru_bd->front())
        : skotel::SamplePrepareResult{};
    check("bounded PCM cache re-admits an evicted sample after lease release",
          lru_recovered.sample != nullptr && lru_store.cached_asset_count() == 1 &&
              lru_store.cached_pcm_bytes() <= lru_cache_limit);

    skotel::SampleAssetLimits single_job_limit;
    single_job_limit.max_pending_prepare_jobs = 1;
    auto blocking_source = std::make_unique<BlockingSampleAssetSource>(asset_root);
    BlockingSampleAssetSource* const blocking_source_view = blocking_source.get();
    skotel::SampleAssetStore single_job_store(std::move(blocking_source), single_job_limit);
    error.clear();
    const bool single_job_initialized = single_job_store.initialize(error);
    const auto* const single_job_bd = single_job_store.resolve_alias("bd");
    const auto* const single_job_sd = single_job_store.resolve_alias("sd");
    skotel::SamplePrepareTicket first_blocked_ticket;
    skotel::SamplePrepareTicket rejected_ticket;
    std::string capacity_error;
    const bool blocked_job_submitted = single_job_initialized && single_job_bd != nullptr &&
        single_job_store.submit_prepare(
            single_job_bd->front(),
            skotel::SamplePrepareScope{71, 1, single_job_store.catalog_version(), 0},
            first_blocked_ticket,
            capacity_error);
    const bool payload_blocked = blocked_job_submitted &&
        blocking_source_view->wait_until_payload_read(std::chrono::seconds(5));
    const bool second_job_rejected = payload_blocked && single_job_sd != nullptr &&
        !single_job_store.submit_prepare(
            single_job_sd->front(),
            skotel::SamplePrepareScope{72, 1, single_job_store.catalog_version(), 0},
            rejected_ticket,
            capacity_error);
    if (rejected_ticket.job_id != 0) {
        single_job_store.cancel_prepare(rejected_ticket);
    }
    single_job_store.cancel_prepare(first_blocked_ticket);
    blocking_source_view->release_payload_read();
    skotel::SamplePrepareCompletion cancelled_blocked_completion;
    const bool blocked_job_settled = blocked_job_submitted &&
        single_job_store.wait_prepare(first_blocked_ticket, std::chrono::seconds(5));
    const bool cancelled_blocked_job_discarded = blocked_job_settled &&
        !single_job_store.take_prepare(first_blocked_ticket, cancelled_blocked_completion);
    skotel::SamplePrepareTicket recovered_job_ticket;
    skotel::SamplePrepareCompletion recovered_job_completion;
    std::string recovery_error;
    const bool recovery_job_submitted = blocked_job_settled && single_job_bd != nullptr &&
        single_job_store.submit_prepare(
            single_job_bd->front(),
            skotel::SamplePrepareScope{73, 2, single_job_store.catalog_version(), 0},
            recovered_job_ticket,
            recovery_error);
    const bool recovery_job_ready = recovery_job_submitted &&
        single_job_store.wait_prepare(recovered_job_ticket, std::chrono::seconds(5)) &&
        single_job_store.take_prepare(recovered_job_ticket, recovered_job_completion);
    check("bounded async preparation rejects excess work and recovers after cancellation",
          single_job_initialized && second_job_rejected &&
              capacity_error.find("capacity is full (1 jobs)") != std::string::npos &&
              cancelled_blocked_job_discarded && recovery_job_ready &&
              recovered_job_completion.result.sample != nullptr);

    std::weak_ptr<const skotel::PreparedSample> retired = first_lease.sample;
    const std::shared_ptr<skotel::SampleSlot> pinned_slot = first_lease.slot;
    const bool pin_acquired = first_lease.sample != nullptr && pinned_slot != nullptr &&
        store.pin(pinned_slot.get(), first_lease.sample.get());
    skotel::AudioState lease_audio_state;
    lease_audio_state.generation.store(1, std::memory_order_release);
    lease_audio_state.playing.store(true, std::memory_order_release);
    auto lease_events = std::make_unique<skotel::SpscEventQueue<
        skotel::ScheduledEvent, skotel::kEventQueueCapacity>>();
    skotel::AudioRenderer lease_renderer(lease_audio_state, *lease_events);
    skotel::ScheduledEvent lease_event;
    const std::size_t lease_frames = first_lease.sample == nullptr
        ? 0U
        : static_cast<std::size_t>(first_lease.sample->frame_count);
    lease_event.generation = 1;
    lease_event.begin_frame = 0;
    lease_event.publication_frame = 0;
    lease_event.end_frame = static_cast<std::int64_t>(lease_frames);
    lease_event.dispatch_order = 0;
    lease_event.gain = 0.5F;
    lease_event.sample_slot = pinned_slot.get();
    lease_event.sample_pinned = pin_acquired;
    lease_event.sample = first_lease.sample.get();
    lease_event.sample_start_frame = 0;
    lease_event.sample_hold_end_frame = static_cast<std::int64_t>(lease_frames);
    lease_event.sample_stop_frame = static_cast<std::int64_t>(lease_frames);
    lease_event.sample_attack_frames = 1.0;
    lease_event.sample_decay_frames = 1.0;
    lease_event.sample_sustain = 1.0;
    lease_event.playback_rate = 1.0;
    lease_event.sample_begin = 0.0;
    lease_event.sample_end = 1.0;
    lease_event.sample_speed = 1.0;
    const bool lease_queued = pin_acquired && lease_events->push(lease_event);
    store.clear();
    check("pinned sample event survives cache retirement",
          lease_queued && !retired.expired() && store.cached_asset_count() == 0 &&
              pinned_slot->live_uses() == 1);
    first_lease.sample.reset();
    duplicate.sample.reset();
    async_completion.result.sample.reset();
    std::vector<float> lease_audio((lease_frames + 1U) * kChannels);
    if (lease_queued && lease_frames < static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        lease_renderer.render(lease_audio.data(), static_cast<int>(lease_frames + 1U));
    }
    const bool callback_released_pin_without_owner_destruction =
        lease_queued && pinned_slot->live_uses() == 0 && !retired.expired();
    check("audio callback releases only the atomic sample pin",
          callback_released_pin_without_owner_destruction);
    store.reclaim_idle();
    check("final PCM owner retires on the non-callback worker", retired.expired());

    const auto prepare_fixture = [&packaged_root](const fs::path& root, const fs::path& payload) {
        fs::create_directories(root / "samples/garden");
        fs::copy_file(
            packaged_root / "samples/garden/manifest.tsv",
            root / "samples/garden/manifest.tsv",
            fs::copy_options::overwrite_existing);
        if (!payload.empty()) {
            fs::create_directories((root / payload).parent_path());
        }
    };

    TemporarySampleDirectory missing_directory("missing");
    TemporarySampleDirectory shared_path_directory("shared-path");
    prepare_fixture(shared_path_directory.path(), "samples/garden/garden_bd/kick01.wav");
    const std::string shared_path_manifest =
        "SKOTEL-SAMPLE-MANIFEST\t1\nsource\tfixture\nversion\tv1\n"
        "entry\tgarden_bd\tbd\t0\tgarden_bd/kick01.wav\t143672\tE286B785B1CD9745C1880E43E4FA05C797DDE75A900869810A6B1B463E7BD5CA\n"
        "entry\tgarden_alt\talt\t0\tgarden_bd/kick01.wav\t143672\tE286B785B1CD9745C1880E43E4FA05C797DDE75A900869810A6B1B463E7BD5CA\n";
    {
        std::ofstream output(
            shared_path_directory.path() / "samples/garden/manifest.tsv", std::ios::binary);
        output.write(shared_path_manifest.data(), static_cast<std::streamsize>(shared_path_manifest.size()));
    }
    fs::copy_file(
        packaged_root / "samples/garden/garden_bd/kick01.wav",
        shared_path_directory.path() / "samples/garden/garden_bd/kick01.wav",
        fs::copy_options::overwrite_existing);
    skotel::SampleAssetStore shared_path_store(
        skotel::make_directory_sample_asset_source(shared_path_directory.path().string()));
    error.clear();
    const bool shared_path_initialized = shared_path_store.initialize(error);
    const auto* const shared_bd = shared_path_store.resolve_alias("bd");
    const auto* const shared_alt = shared_path_store.resolve_alias("alt");
    const skotel::SamplePrepareResult shared_first = shared_path_initialized && shared_bd != nullptr
        ? shared_path_store.prepare(shared_bd->front())
        : skotel::SamplePrepareResult{};
    const skotel::SamplePrepareResult shared_second = shared_path_initialized && shared_alt != nullptr
        ? shared_path_store.prepare(shared_alt->front())
        : skotel::SamplePrepareResult{};
    check("aliases sharing one file decode once by asset/version/path",
          shared_first.sample != nullptr && shared_first.sample == shared_second.sample &&
              shared_path_store.cached_asset_count() == 1);

    prepare_fixture(missing_directory.path(), {});
    skotel::SampleAssetStore missing_store(
        skotel::make_directory_sample_asset_source(missing_directory.path().string()));
    error.clear();
    const bool missing_initialized = missing_store.initialize(error);
    const auto* const missing_variants = missing_store.resolve_alias("bd");
    const skotel::SamplePrepareResult missing = missing_initialized && missing_variants != nullptr
        ? missing_store.prepare(missing_variants->front())
        : skotel::SamplePrepareResult{};
    check("actual missing Garden payload is rejected without publication",
          missing_initialized && missing.sample == nullptr && missing_store.cached_asset_count() == 0);

    TemporarySampleDirectory symlink_directory("symlink");
    TemporarySampleDirectory symlink_target_directory("symlink-target");
    const fs::path symlink_payload = symlink_directory.path() /
        "samples/garden/garden_bd/kick01.wav";
    prepare_fixture(symlink_directory.path(), "samples/garden/garden_bd/kick01.wav");
    const fs::path external_payload = symlink_target_directory.path() / "external-kick01.wav";
    fs::copy_file(
        packaged_root / "samples/garden/garden_bd/kick01.wav",
        external_payload,
        fs::copy_options::overwrite_existing);
    std::error_code symlink_error;
    fs::create_symlink(external_payload, symlink_payload, symlink_error);
    if (!symlink_error) {
        skotel::SampleAssetStore symlink_store(
            skotel::make_directory_sample_asset_source(symlink_directory.path().string()));
        error.clear();
        const bool symlink_initialized = symlink_store.initialize(error);
        const auto* const symlink_variants = symlink_store.resolve_alias("bd");
        const skotel::SamplePrepareResult symlink_result =
            symlink_initialized && symlink_variants != nullptr
                ? symlink_store.prepare(symlink_variants->front())
                : skotel::SamplePrepareResult{};
        check("host resolver rejects symlinks escaping the asset root",
              symlink_initialized && symlink_result.sample == nullptr &&
                  symlink_result.error.find("outside its configured root") != std::string::npos &&
                  symlink_store.cached_asset_count() == 0);
    } else {
        std::cout << "SKIP host symlink escape regression: " << symlink_error.message() << '\n';
    }

    TemporarySampleDirectory corrupt_directory("corrupt");
    const fs::path corrupt_path = corrupt_directory.path() / "samples/garden/garden_sd/snare01.wav";
    prepare_fixture(corrupt_directory.path(), "samples/garden/garden_sd/snare01.wav");
    fs::copy_file(
        packaged_root / "samples/garden/garden_sd/snare01.wav",
        corrupt_path,
        fs::copy_options::overwrite_existing);
    fs::create_directories(corrupt_directory.path() / "samples/garden/garden_bd");
    fs::copy_file(
        packaged_root / "samples/garden/garden_bd/kick01.wav",
        corrupt_directory.path() / "samples/garden/garden_bd/kick01.wav",
        fs::copy_options::overwrite_existing);
    bool corrupted = false;
    {
        std::fstream file(corrupt_path, std::ios::binary | std::ios::in | std::ios::out);
        file.write("FAIL", 4);
        corrupted = static_cast<bool>(file);
    }
    skotel::SampleAssetStore corrupt_store(
        skotel::make_directory_sample_asset_source(corrupt_directory.path().string()));
    error.clear();
    const bool corrupt_initialized = corrupt_store.initialize(error);
    const auto* const corrupt_variants = corrupt_store.resolve_alias("sd");
    const skotel::SamplePrepareResult corrupt = corrupt_initialized && corrupt_variants != nullptr
        ? corrupt_store.prepare(corrupt_variants->front())
        : skotel::SamplePrepareResult{};
    check("actual same-size corrupt Garden WAV is rejected without publication",
          corrupted && corrupt_initialized && corrupt.sample == nullptr &&
              corrupt_store.cached_asset_count() == 0);

    const std::string healthy_source = R"(setcps(1); s("bd"))";
    std::string corrupt_engine_error;
    std::unique_ptr<skotel::NativeEngine> corrupt_engine = skotel::NativeEngine::create(
        bundle,
        skotel::make_directory_sample_asset_source(corrupt_directory.path().string()),
        corrupt_engine_error);
    check("unused corrupt Garden payload does not prevent a healthy sample program",
          corrupt_engine != nullptr &&
              has_json_bool(corrupt_engine->update(healthy_source), "ok", true) &&
              corrupt_engine->play().empty());
    if (corrupt_engine != nullptr) {
        const std::string healthy_status = corrupt_engine->status();
        const std::uint64_t healthy_generation = json_generation(healthy_status);
        const std::string failed_sample = corrupt_engine->update(R"(setcps(1); s("sd"))");
        const std::string failed_status = corrupt_engine->status();
        check("corrupt candidate Garden payload rejects Update",
              has_json_bool(failed_sample, "ok", false) && json_error_contains(failed_sample, "SHA-256"));
        check("corrupt sample candidate preserves the healthy active program",
              has_json_bool(failed_status, "playing", true) &&
                  json_generation(failed_status) == healthy_generation &&
                  json_string_equals(failed_status, "activeSource", healthy_source));
        std::vector<float> healthy_audio;
        corrupt_engine->render_host(static_cast<std::size_t>(kSampleRate / 2), healthy_audio);
        check("healthy sample remains audible after corrupt sample rejection",
              nonzero_finite(healthy_audio));
    } else {
        check("corrupt candidate Garden payload rejects Update", false);
        check("corrupt sample candidate preserves the healthy active program", false);
        check("healthy sample remains audible after corrupt sample rejection", false);
    }

    TemporarySampleDirectory mutation_directory("same-size-mutation");
    const fs::path mutation_path =
        mutation_directory.path() / "samples/garden/garden_bd/kick01.wav";
    prepare_fixture(mutation_directory.path(), "samples/garden/garden_bd/kick01.wav");
    fs::copy_file(
        packaged_root / "samples/garden/garden_bd/kick01.wav",
        mutation_path,
        fs::copy_options::overwrite_existing);
    const std::uintmax_t mutation_size_before = fs::file_size(mutation_path);
    const bool valid_payload_mutated = mutate_first_wav_data_byte(mutation_path);
    const bool mutation_kept_size = fs::file_size(mutation_path) == mutation_size_before;
    skotel::SampleAssetStore mutation_store(
        skotel::make_directory_sample_asset_source(mutation_directory.path().string()));
    error.clear();
    const bool mutation_initialized = mutation_store.initialize(error);
    const auto* const mutation_variants = mutation_store.resolve_alias("bd");
    const skotel::SamplePrepareResult mutation_result =
        mutation_initialized && mutation_variants != nullptr
            ? mutation_store.prepare(mutation_variants->front())
            : skotel::SamplePrepareResult{};
    check("same-size valid WAV mutation fails manifest SHA-256 before publication",
          valid_payload_mutated && mutation_kept_size && mutation_initialized &&
              mutation_result.sample == nullptr &&
              mutation_result.error.find("SHA-256") != std::string::npos &&
              mutation_store.cached_asset_count() == 0);

    TemporarySampleDirectory empty_directory("empty");
    prepare_fixture(empty_directory.path(), "samples/garden/garden_bd/empty.wav");
    const std::string empty_manifest =
        "SKOTEL-SAMPLE-MANIFEST\t1\nsource\tfixture\nversion\tv1\n"
        "entry\tgarden_bd\tbd\t0\tgarden_bd/empty.wav\t44\t4872B61C768DFF943F9E021453D816F06E35ADC8EDD88EF183301F03E31B94A5\n";
    {
        std::ofstream output(empty_directory.path() / "samples/garden/manifest.tsv", std::ios::binary);
        output.write(empty_manifest.data(), static_cast<std::streamsize>(empty_manifest.size()));
    }
    const fs::path empty_wav = empty_directory.path() / "samples/garden/garden_bd/empty.wav";
    {
        std::ofstream output(empty_wav, std::ios::binary);
        output.write("RIFF", 4);
        write_u32(output, 36);
        output.write("WAVEfmt ", 8);
        write_u32(output, 16);
        write_u16(output, 1);
        write_u16(output, 2);
        write_u32(output, 48000);
        write_u32(output, 192000);
        write_u16(output, 4);
        write_u16(output, 16);
        output.write("data", 4);
        write_u32(output, 0);
    }
    skotel::SampleAssetStore empty_store(
        skotel::make_directory_sample_asset_source(empty_directory.path().string()));
    error.clear();
    const bool empty_initialized = empty_store.initialize(error);
    const auto* const empty_variants = empty_store.resolve_alias("bd");
    const skotel::SamplePrepareResult empty_pcm = empty_initialized && empty_variants != nullptr
        ? empty_store.prepare(empty_variants->front())
        : skotel::SamplePrepareResult{};
    check("zero-frame WAV is rejected without publication",
          empty_initialized && empty_pcm.sample == nullptr &&
              empty_pcm.error.find("no decodable PCM frames") != std::string::npos &&
              empty_store.cached_asset_count() == 0);

    TemporarySampleDirectory malformed_directory("overflow");
    fs::create_directories(malformed_directory.path() / "samples/garden");
    const std::string overflow_manifest =
        "SKOTEL-SAMPLE-MANIFEST\t1\nsource\tfixture\nversion\tv1\n"
        "entry\tgarden_bd\tbd\t0\tgarden_bd/kick01.wav\t18446744073709551616\tE286B785B1CD9745C1880E43E4FA05C797DDE75A900869810A6B1B463E7BD5CA\n";
    {
        std::ofstream output(malformed_directory.path() / "samples/garden/manifest.tsv", std::ios::binary);
        output.write(overflow_manifest.data(), static_cast<std::streamsize>(overflow_manifest.size()));
    }
    skotel::SampleAssetStore overflow_store(
        skotel::make_directory_sample_asset_source(malformed_directory.path().string()));
    error.clear();
    check("overflowing manifest size is rejected before publication",
          !overflow_store.initialize(error) && overflow_store.cached_asset_count() == 0);

    TemporarySampleDirectory generic_catalog_directory("generic-catalog");
    const std::string generic_map_url = "https://cdn.example.invalid/kit/strudel.json";
    const std::string generic_map_github =
        "github:sample-owner/kit/0123456789abcdef/strudel.json";
    const std::string generic_map_github_raw =
        "https://raw.githubusercontent.com/sample-owner/kit/0123456789abcdef/strudel.json";
    const std::string shorthand_map_original = "github:tidalcycles/dirt-samples";
    const std::string shorthand_map_lookup =
        "github:tidalcycles/dirt-samples/0123456789abcdef/strudel.json";
    const std::string generic_original_base =
        "github:sample-owner/kit/0123456789abcdef/audio/";
    const std::string generic_effective_base =
        "https://raw.githubusercontent.com/sample-owner/kit/0123456789abcdef/audio/";
    const std::string generic_alias_url = "https://cdn.example.invalid/kit/aliases.json";
    const std::string generic_alias_github =
        "github:sample-owner/kit/0123456789abcdef/aliases.json";
    const std::string generic_manifest =
        "SKOTEL-SAMPLE-MANIFEST\t3\n"
        "source\tfixture-kit\n"
        "version\t0123456789abcdef\n"
        "entry\tkit_bd\tfixture_kick\tbd\t0\tkick.wav\tsamples/imported/kit/kick.wav\t143672\t"
        "E286B785B1CD9745C1880E43E4FA05C797DDE75A900869810A6B1B463E7BD5CA\t-\t" +
        generic_map_url + "\t" + generic_map_github + "\t" + generic_original_base + "\t" +
        generic_effective_base + "\n" +
        "entry\tkit_bd\tfixture_kick\tbd\t1\tkick02.wav\tsamples/imported/kit/kick02.wav\t136640\t"
        "59C9FDE53142C0D55B96F9BC1167C20C0A3817D03DA94459C1A2D9FC9F683D99\t-\t" +
        generic_map_url + "\t" + generic_map_github + "\t" + generic_original_base + "\t" +
        generic_effective_base + "\n" +
        "entry\tkit_alt\tfixture_alt\talt\t0\tkick.wav\tsamples/imported/kit/kick.wav\t143672\t"
        "E286B785B1CD9745C1880E43E4FA05C797DDE75A900869810A6B1B463E7BD5CA\t-\t" +
        generic_map_url + "\t" + generic_map_github + "\t" + generic_original_base + "\t" +
        generic_effective_base + "\n" +
        "entry\tkit_short\tfixture_short\tshort\t0\tkick.wav\tsamples/imported/kit/kick.wav\t143672\t"
        "E286B785B1CD9745C1880E43E4FA05C797DDE75A900869810A6B1B463E7BD5CA\t-\t" +
        shorthand_map_original + "\t" + shorthand_map_lookup + "\t" + generic_original_base + "\t" +
        generic_effective_base + "\n" +
        "entry\tkit_pitch\tfixture_pitch\tpitch\t0\tpitched-c3.wav\tsamples/imported/kit/pitched-c3.wav\t143672\t"
        "E286B785B1CD9745C1880E43E4FA05C797DDE75A900869810A6B1B463E7BD5CA\tC3\t" +
        generic_map_url + "\t" + generic_map_github + "\t" + generic_original_base + "\t" +
        generic_effective_base + "\n" +
        "entry\tkit_pitch\tfixture_pitch\tpitch\t0\tpitched-e3.wav\tsamples/imported/kit/pitched-e3.wav\t136640\t"
        "59C9FDE53142C0D55B96F9BC1167C20C0A3817D03DA94459C1A2D9FC9F683D99\tE3\t" +
        generic_map_url + "\t" + generic_map_github + "\t" + generic_original_base + "\t" +
        generic_effective_base + "\n" +
        "alias\t" + generic_alias_url + "\t" + generic_alias_github + "\tkit\tarray\tlofi\tretro\n" +
        "notice\tfixture-rights\tRights notice for the local sample fixture.\n";
    const std::string generic_manifest_path = "samples/imported/kit/manifest.tsv";
    fs::create_directories(generic_catalog_directory.path() / "samples/imported/kit");
    fs::copy_file(
        packaged_root / "samples/garden/garden_bd/kick01.wav",
        generic_catalog_directory.path() / "samples/imported/kit/kick.wav",
        fs::copy_options::overwrite_existing);
    fs::copy_file(
        packaged_root / "samples/garden/garden_bd/kick02.wav",
        generic_catalog_directory.path() / "samples/imported/kit/kick02.wav",
        fs::copy_options::overwrite_existing);
    fs::copy_file(
        packaged_root / "samples/garden/garden_bd/kick01.wav",
        generic_catalog_directory.path() / "samples/imported/kit/pitched-c3.wav",
        fs::copy_options::overwrite_existing);
    fs::copy_file(
        packaged_root / "samples/garden/garden_bd/kick02.wav",
        generic_catalog_directory.path() / "samples/imported/kit/pitched-e3.wav",
        fs::copy_options::overwrite_existing);
    {
        std::ofstream output(
            generic_catalog_directory.path() / "samples/imported/kit/manifest.tsv", std::ios::binary);
        output.write(generic_manifest.data(), static_cast<std::streamsize>(generic_manifest.size()));
    }
    skotel::SampleAssetStore generic_catalog_store(
        skotel::make_directory_sample_asset_source(
            generic_catalog_directory.path().string(), generic_manifest_path));
    error.clear();
    const bool generic_catalog_initialized = generic_catalog_store.initialize(error);
    const std::string generic_catalog_json = generic_catalog_store.catalog_json();
    const std::size_t generic_bd_first_path = generic_catalog_json.find("kick.wav");
    const std::size_t generic_bd_second_path = generic_catalog_json.find("kick02.wav");
    check("non-Garden logical asset path and source metadata initialize from the local catalog",
          generic_catalog_initialized &&
              generic_catalog_store.resolve_variant("bd", 0, "") != nullptr &&
              generic_catalog_store.resolve_variant("bd", 1, "") != nullptr &&
              generic_catalog_store.resolve_variant("pitch", 0, "C3") != nullptr &&
              generic_catalog_store.resolve_variant("pitch", 0, "E3") != nullptr &&
              generic_catalog_json.find(generic_map_url) != std::string::npos &&
              generic_catalog_json.find(generic_map_github) != std::string::npos &&
              generic_catalog_json.find(generic_alias_url) != std::string::npos &&
              generic_catalog_json.find(generic_alias_github) != std::string::npos &&
              generic_catalog_json.find(generic_original_base) != std::string::npos &&
              generic_catalog_json.find(generic_effective_base) != std::string::npos &&
              generic_catalog_json.find("samples/imported/kit/kick.wav") != std::string::npos &&
              generic_catalog_json.find("samples/imported/kit/kick02.wav") != std::string::npos &&
              generic_catalog_json.find("samples/imported/kit/pitched-c3.wav") != std::string::npos &&
              generic_catalog_json.find("samples/imported/kit/pitched-e3.wav") != std::string::npos &&
              generic_catalog_json.find("\"C3\":[\"pitched-c3.wav\"]") != std::string::npos &&
              generic_catalog_json.find("\"E3\":[\"pitched-e3.wav\"]") != std::string::npos &&
              generic_bd_first_path < generic_bd_second_path &&
              generic_catalog_json.find("\"sourceId\":\"fixture-kit\"") != std::string::npos &&
              generic_catalog_json.find("\"version\":\"0123456789abcdef\"") != std::string::npos &&
              generic_catalog_json.find("fixture-rights") != std::string::npos &&
              generic_catalog_json.find("Rights notice for the local sample fixture.") != std::string::npos);

    const auto reject_conflicting_catalog_identity = [&check](
        const char* name, const std::string& manifest) {
        TemporarySampleDirectory conflict_directory("conflicting-catalog-identity");
        fs::create_directories(conflict_directory.path() / "samples/garden");
        {
            std::ofstream output(
                conflict_directory.path() / "samples/garden/manifest.tsv", std::ios::binary);
            output.write(manifest.data(), static_cast<std::streamsize>(manifest.size()));
        }
        skotel::SampleAssetStore conflict_store(
            skotel::make_directory_sample_asset_source(conflict_directory.path().string()));
        std::string conflict_error;
        const bool initialized = conflict_store.initialize(conflict_error);
        check(name, !initialized && conflict_store.catalog_version().empty() &&
            conflict_error.find("identity") != std::string::npos);
    };
    const std::string map_entry_prefix =
        "entry\tkit_other\tfixture_other\tother\t0\tkick.wav\tsamples/imported/kit/kick.wav\t143672\t"
        "E286B785B1CD9745C1880E43E4FA05C797DDE75A900869810A6B1B463E7BD5CA\t-\t";
    reject_conflicting_catalog_identity(
        "sample-map original identity cannot resolve to conflicting lookup identities",
        generic_manifest + map_entry_prefix + generic_map_url +
            "\thttps://lookup-one.example.invalid/strudel.json\t" + generic_original_base +
            "\t" + generic_effective_base + "\n");
    reject_conflicting_catalog_identity(
        "sample-map lookup identity cannot be claimed by conflicting originals",
        generic_manifest + map_entry_prefix + "https://other.example.invalid/strudel.json\t" +
            generic_map_github + "\t" + generic_original_base + "\t" + generic_effective_base + "\n");
    reject_conflicting_catalog_identity(
        "sample-map github URL alias cannot collide with another original identity",
        generic_manifest + map_entry_prefix +
            "https://raw.githubusercontent.com/sample-owner/kit/0123456789abcdef/strudel.json\t"
            "github:other-owner/kit/0123456789abcdef/strudel.json\t" + generic_original_base +
            "\t" + generic_effective_base + "\n");
    reject_conflicting_catalog_identity(
        "alias-map original identity cannot resolve to conflicting lookup identities",
        generic_manifest + "alias\t" + generic_alias_url +
            "\thttps://lookup-one.example.invalid/aliases.json\tother\tstring\tlofi\n");
    reject_conflicting_catalog_identity(
        "alias-map lookup identity cannot be claimed by conflicting originals",
        generic_manifest + "alias\thttps://other.example.invalid/aliases.json\t" +
            generic_alias_github + "\tother\tstring\tlofi\n");
    reject_conflicting_catalog_identity(
        "alias-map github URL alias cannot collide with another original identity",
        generic_manifest +
            "alias\thttps://raw.githubusercontent.com/sample-owner/kit/0123456789abcdef/aliases.json\t"
            "github:other-owner/kit/0123456789abcdef/aliases.json\tother\tstring\tlofi\n");

    TemporarySampleDirectory changed_version_directory("catalog-same-version-changed-manifest");
    fs::create_directories(changed_version_directory.path() / "samples/imported/kit");
    for (const char* payload_name : {"kick.wav", "kick02.wav", "pitched-c3.wav", "pitched-e3.wav"}) {
        fs::copy_file(
            generic_catalog_directory.path() / "samples/imported/kit" / payload_name,
            changed_version_directory.path() / "samples/imported/kit" / payload_name,
            fs::copy_options::overwrite_existing);
    }
    std::string changed_same_version_manifest = generic_manifest;
    std::size_t alias_name_position = 0;
    while ((alias_name_position = changed_same_version_manifest.find("fixture_kick", alias_name_position)) !=
           std::string::npos) {
        changed_same_version_manifest.replace(alias_name_position, std::string("fixture_kick").size(), "fixture_changed");
        alias_name_position += std::string("fixture_changed").size();
    }
    {
        std::ofstream output(
            changed_version_directory.path() / "samples/imported/kit/manifest.tsv", std::ios::binary);
        output.write(
            changed_same_version_manifest.data(),
            static_cast<std::streamsize>(changed_same_version_manifest.size()));
    }
    skotel::SampleAssetStore changed_same_version_store(
        skotel::make_directory_sample_asset_source(
            changed_version_directory.path().string(), generic_manifest_path));
    error.clear();
    const bool changed_same_version_initialized = changed_same_version_store.initialize(error);
    const std::string declared_catalog_identity = "fixture-kit@0123456789abcdef#";
    const std::string original_content_identity = generic_catalog_store.catalog_version();
    const std::string changed_content_identity = changed_same_version_store.catalog_version();
    check("catalog scope identity changes when manifest content changes under the same source version",
          changed_same_version_initialized &&
              original_content_identity != changed_content_identity &&
              original_content_identity.find(declared_catalog_identity) == 0U &&
              changed_content_identity.find(declared_catalog_identity) == 0U &&
              original_content_identity.size() == declared_catalog_identity.size() + 64U &&
              changed_content_identity.size() == declared_catalog_identity.size() + 64U);

    std::string generic_engine_error;
    std::unique_ptr<skotel::NativeEngine> generic_catalog_engine = skotel::NativeEngine::create(
        bundle,
        skotel::make_directory_sample_asset_source(
            generic_catalog_directory.path().string(), generic_manifest_path),
        generic_engine_error);
    const std::string generic_url_update = generic_catalog_engine != nullptr
        ? generic_catalog_engine->update(
              "await samples('" + generic_map_url + "'); "
              "await aliasBank('" + generic_alias_url + "'); "
              "soundAlias('lofi_bd', 'local_kick'); s('local_kick')")
        : std::string{};
    const bool generic_url_update_ok = generic_catalog_engine != nullptr &&
        has_json_bool(generic_url_update, "ok", true);
    const std::string generic_url_play = generic_url_update_ok
        ? generic_catalog_engine->play()
        : std::string("Update was rejected");
    std::vector<float> generic_url_audio;
    if (generic_url_update_ok && generic_url_play.empty()) {
        generic_catalog_engine->render_host(512U, generic_url_audio);
    }
    const std::string generic_github_update = generic_catalog_engine != nullptr
        ? generic_catalog_engine->update(
              "await samples('" + generic_map_github + "'); "
              "await aliasBank('" + generic_alias_github + "'); "
              "soundAlias('retro_bd', 'github_kick'); s('github_kick')")
        : std::string{};
    std::string generic_raw_github_engine_error;
    std::unique_ptr<skotel::NativeEngine> generic_raw_github_engine = skotel::NativeEngine::create(
        bundle,
        skotel::make_directory_sample_asset_source(
            generic_catalog_directory.path().string(), generic_manifest_path),
        generic_raw_github_engine_error);
    const std::string generic_raw_github_update = generic_raw_github_engine != nullptr
        ? generic_raw_github_engine->update(
              "await samples('" + generic_map_github_raw + "'); "
              "await aliasBank('" + generic_alias_github + "'); "
              "soundAlias('retro_bd', 'github_kick'); s('github_kick')")
        : std::string{};
    const bool generic_raw_github_update_ok = generic_raw_github_engine != nullptr &&
        has_json_bool(generic_raw_github_update, "ok", true);
    const std::string generic_raw_github_play = generic_raw_github_update_ok
        ? generic_raw_github_engine->play()
        : std::string("raw GitHub map Update was rejected");
    std::vector<float> generic_raw_github_audio;
    if (generic_raw_github_update_ok && generic_raw_github_play.empty()) {
        generic_raw_github_engine->render_host(512U, generic_raw_github_audio);
    }
    if (!generic_raw_github_update_ok || !generic_raw_github_play.empty()) {
        std::cerr << "Raw GitHub map diagnostics: create=" << generic_raw_github_engine_error
                  << "; update=" << generic_raw_github_update
                  << "; play=" << generic_raw_github_play << '\n';
    }
    const std::string generic_unknown_update = generic_catalog_engine != nullptr
        ? generic_catalog_engine->update(
              "samples('https://unknown.example.invalid/missing.json'); s('bd')")
        : std::string{};
    check("original URL and pinned github identities resolve maps and aliasBank locally without network fallback",
          generic_catalog_initialized && generic_url_update_ok && generic_url_play.empty() &&
              nonzero_finite(generic_url_audio) &&
              has_json_bool(generic_github_update, "ok", true) &&
              generic_raw_github_update_ok && generic_raw_github_play.empty() &&
              nonzero_finite(generic_raw_github_audio) &&
              has_json_bool(generic_unknown_update, "ok", false) &&
              json_error_contains(generic_unknown_update, "local catalog"));

    std::string shared_url_engine_error;
    std::unique_ptr<skotel::NativeEngine> shared_url_engine = skotel::NativeEngine::create(
        bundle,
        skotel::make_directory_sample_asset_source(
            generic_catalog_directory.path().string(), generic_manifest_path),
        shared_url_engine_error);
    const std::string shared_url_update = shared_url_engine != nullptr
        ? shared_url_engine->update("await samples('" + generic_map_url + "'); s('kit_alt')")
        : std::string{};
    const bool shared_url_update_ok = shared_url_engine != nullptr &&
        has_json_bool(shared_url_update, "ok", true);
    const std::string shared_url_play = shared_url_update_ok
        ? shared_url_engine->play()
        : std::string("shared URL Update was rejected");
    std::vector<float> shared_url_audio;
    if (shared_url_update_ok && shared_url_play.empty()) {
        shared_url_engine->render_host(512U, shared_url_audio);
    }
    if (!shared_url_update_ok || !shared_url_play.empty()) {
        std::cerr << "Shared URL metadata diagnostics: create=" << shared_url_engine_error
                  << "; update=" << shared_url_update << "; play=" << shared_url_play << '\n';
    }
    check("same payload URL keeps entry-specific map and native alias metadata through QuickJS playback",
          generic_catalog_initialized && shared_url_update_ok && shared_url_play.empty() &&
              nonzero_finite(shared_url_audio));

    std::string shorthand_engine_error;
    std::unique_ptr<skotel::NativeEngine> shorthand_engine = skotel::NativeEngine::create(
        bundle,
        skotel::make_directory_sample_asset_source(
            generic_catalog_directory.path().string(), generic_manifest_path),
        shorthand_engine_error);
    const std::string shorthand_update = shorthand_engine != nullptr
        ? shorthand_engine->update("await samples('" + shorthand_map_original + "'); s('kit_short')")
        : std::string{};
    const bool shorthand_update_ok = shorthand_engine != nullptr &&
        has_json_bool(shorthand_update, "ok", true);
    const std::string shorthand_play = shorthand_update_ok
        ? shorthand_engine->play()
        : std::string("shorthand Update was rejected");
    std::vector<float> shorthand_audio;
    if (shorthand_update_ok && shorthand_play.empty()) {
        shorthand_engine->render_host(512U, shorthand_audio);
    }
    if (!shorthand_update_ok || !shorthand_play.empty()) {
        std::cerr << "Shorthand source diagnostics: create=" << shorthand_engine_error
                  << "; update=" << shorthand_update << "; play=" << shorthand_play << '\n';
    }
    check("exact shorthand GitHub catalog identity selects metadata for its shared payload URL",
          generic_catalog_initialized && shorthand_update_ok && shorthand_play.empty() &&
              nonzero_finite(shorthand_audio));

    std::string catalog_reload_error;
    std::unique_ptr<skotel::NativeEngine> catalog_reload_engine = skotel::NativeEngine::create(
        bundle,
        skotel::make_directory_sample_asset_source(asset_root),
        catalog_reload_error);
    const std::string catalog_reload_old_update = catalog_reload_engine != nullptr
        ? catalog_reload_engine->update("setcps(4); s('bd')")
        : std::string{};
    const bool catalog_reload_old_update_ok =
        catalog_reload_engine != nullptr && has_json_bool(catalog_reload_old_update, "ok", true);
    const std::string catalog_reload_play = catalog_reload_old_update_ok
        ? catalog_reload_engine->play()
        : std::string("old catalog Update was rejected");
    std::string installed_catalog_version;
    const bool catalog_reload_installed = catalog_reload_engine != nullptr &&
        catalog_reload_engine->install_sample_catalog(
            skotel::make_directory_sample_asset_source(
                generic_catalog_directory.path().string(), generic_manifest_path),
            installed_catalog_version,
            catalog_reload_error);
    const std::string catalog_installed_snapshot = catalog_reload_installed
        ? catalog_reload_engine->host_check_snapshot()
        : std::string{};
    std::vector<float> old_catalog_audio;
    if (catalog_reload_installed) {
        catalog_reload_engine->render_host(390000U, old_catalog_audio);
    }
    const std::string catalog_reload_new_update = catalog_reload_installed
        ? catalog_reload_engine->update(
              "await samples('" + generic_map_url + "'); s('bd').gain(.25)")
        : std::string{};
    const bool catalog_reload_new_update_ok =
        catalog_reload_installed && has_json_bool(catalog_reload_new_update, "ok", true);
    std::vector<float> new_catalog_audio;
    if (catalog_reload_new_update_ok) {
        catalog_reload_engine->render_host(48000U, new_catalog_audio);
    }
    const std::string catalog_replaced_update = catalog_reload_new_update_ok
        ? catalog_reload_engine->update(
              "await samples('" + generic_map_url + "'); s('bd').gain(.25)")
        : std::string{};
    const bool catalog_replaced_update_ok =
        catalog_reload_new_update_ok && has_json_bool(catalog_replaced_update, "ok", true);
    std::string catalog_retirement_snapshot;
    for (std::size_t attempt = 0; catalog_replaced_update_ok && attempt < 12U; ++attempt) {
        catalog_reload_engine->render_host(48000U, new_catalog_audio);
        catalog_retirement_snapshot = catalog_reload_engine->host_check_snapshot();
        if (json_unsigned(catalog_retirement_snapshot, "retiredCatalogCount") == 0U) {
            break;
        }
    }
    check("catalog install adopts a new immutable snapshot while old playback and leases remain valid",
          catalog_reload_old_update_ok && catalog_reload_play.empty() && catalog_reload_installed &&
              installed_catalog_version.find(declared_catalog_identity) == 0U &&
              installed_catalog_version.size() == declared_catalog_identity.size() + 64U &&
              json_unsigned(catalog_installed_snapshot, "retiredCatalogCount") == 1U &&
              json_unsigned(catalog_installed_snapshot, "retiredCatalogLivePins") > 0U &&
              json_string_equals(catalog_installed_snapshot, "catalogVersion", installed_catalog_version) &&
              nonzero_finite_window(old_catalog_audio, 350000U, 389000U) &&
              catalog_reload_new_update_ok && nonzero_finite(new_catalog_audio) &&
              catalog_replaced_update_ok &&
              json_unsigned(catalog_retirement_snapshot, "retiredCatalogCount") == 0U &&
              json_unsigned(catalog_retirement_snapshot, "retiredCatalogLivePins") == 0U);

    skotel::SampleAssetLimits small_sample_limit;
    small_sample_limit.max_sample_pcm_bytes = 1;
    skotel::SampleAssetStore bounded_sample_store(
        skotel::make_directory_sample_asset_source(asset_root), small_sample_limit);
    error.clear();
    const bool bounded_sample_initialized = bounded_sample_store.initialize(error);
    const auto* const bounded_variants = bounded_sample_store.resolve_alias("bd");
    const skotel::SamplePrepareResult oversized_sample =
        bounded_sample_initialized && bounded_variants != nullptr
            ? bounded_sample_store.prepare(bounded_variants->front())
            : skotel::SamplePrepareResult{};
    check("per-sample PCM resource limit rejects before cache publication",
          bounded_sample_initialized && oversized_sample.sample == nullptr &&
              bounded_sample_store.cached_asset_count() == 0);

    skotel::SampleAssetLimits small_cache_limit;
    small_cache_limit.max_cached_pcm_bytes = 1;
    skotel::SampleAssetStore bounded_cache_store(
        skotel::make_directory_sample_asset_source(asset_root), small_cache_limit);
    error.clear();
    const bool bounded_cache_initialized = bounded_cache_store.initialize(error);
    const auto* const bounded_cache_variants = bounded_cache_store.resolve_alias("bd");
    const skotel::SamplePrepareResult cache_overflow =
        bounded_cache_initialized && bounded_cache_variants != nullptr
            ? bounded_cache_store.prepare(bounded_cache_variants->front())
            : skotel::SamplePrepareResult{};
    check("aggregate PCM cache limit rejects without evicting or publishing",
          bounded_cache_initialized && cache_overflow.sample == nullptr &&
              bounded_cache_store.cached_asset_count() == 0 &&
              bounded_cache_store.cached_pcm_bytes() == 0);
}
} // namespace

int main(int argc, char** argv) {
    const bool sample_loader_only = argc == 5 && std::string(argv[4]) == "--sample-loader-only";
    const bool duration_only = argc == 5 && std::string(argv[4]) == "--duration-only";
    if (argc != 4 && !sample_loader_only && !duration_only) {
        std::cerr << "usage: skotel_check <runtime.js> <output.wav> <sample-assets-root> [--sample-loader-only|--duration-only]\n";
        return 2;
    }

    const std::string bundle = read_file(argv[1]);
    if (bundle.empty()) {
        std::cerr << "failed to read runtime bundle: " << argv[1] << '\n';
        return 2;
    }
    const std::string asset_root = argv[3];

    std::string create_error;
    std::unique_ptr<skotel::NativeEngine> engine = create_engine(bundle, asset_root, create_error);
    if (engine == nullptr) {
        std::cerr << "create failed: " << create_error << '\n';
        return 1;
    }
    int passed = 0;
    int failed = 0;
    const auto check = [&passed, &failed](const char* name, bool condition) {
        if (condition) {
            ++passed;
            std::cout << "PASS " << name << '\n';
        } else {
            ++failed;
            std::cout << "FAIL " << name << '\n';
        }
    };
    if (duration_only) {
        GardenReferences duration_samples;
        const bool duration_samples_ready = load_default_garden_samples(asset_root, duration_samples);
        constexpr double expected_duration = 0.4980416666666667;
        std::string duration_engine_error;
        std::unique_ptr<skotel::NativeEngine> duration_engine =
            create_engine(bundle, asset_root, duration_engine_error);
        const std::string update = duration_engine != nullptr
            ? duration_engine->update(
                  "setcps(1); await samples('github:mot4i/garden/"
                  "e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13/strudel.json'); "
                  "globalThis.durationProbe = await getDuration('garden_bd', 0); "
                  "s('garden_bd').gain(durationProbe)")
            : std::string{};
        const bool update_ok = duration_engine != nullptr && has_json_bool(update, "ok", true);
        const std::string play = update_ok ? duration_engine->play() : std::string("Update was rejected");
        std::string ready_status;
        if (update_ok && play.empty()) {
            for (int attempt = 0; attempt < 200; ++attempt) {
                ready_status = duration_engine->host_check_snapshot();
                if (json_number_field(ready_status, "queuedEvents") > 0.0) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        const bool event_queued = json_number_field(ready_status, "queuedEvents") > 0.0;
        std::vector<float> audio;
        if (update_ok && play.empty() && event_queued) duration_engine->render_host(512U, audio);
        const bool literal_matches = duration_samples_ready &&
            garden_sample_matches_window(
                audio,
                duration_samples[0].get(),
                0,
                512U,
                static_cast<float>(expected_duration),
                1e-6F);
        std::cout << "native getDuration isolated expected=" << expected_duration
                  << " update=" << update_ok << " update_response=" << update
                  << " play=" << play.empty() << " queued_before_render=" << event_queued
                  << " queued_status=" << ready_status
                  << " rendered_frames=" << (audio.size() / kChannels)
                  << " literal_gain_match=" << literal_matches << '\n';
        check("native QuickJS awaits Garden getDuration and renders its literal duration", 
              update_ok && play.empty() && event_queued && literal_matches);
        std::cout << "checks: " << passed << " passed, " << failed << " failed\n";
        return failed == 0 ? 0 : 1;
    }
    if (sample_loader_only) {
        check_sample_asset_loader(bundle, asset_root, check);
        std::cout << "checks: " << passed << " passed, " << failed << " failed\n";
        return failed == 0 ? 0 : 1;
    }
    check_sample_asset_loader(bundle, asset_root, check);

    GardenReferences garden_samples;
    const bool garden_samples_ready = load_default_garden_samples(asset_root, garden_samples);
    check("default Garden sample variants are available", garden_samples_ready);
    constexpr double kGardenKickDurationSeconds = 0.4980416666666667;
    std::string duration_engine_error;
    std::unique_ptr<skotel::NativeEngine> duration_engine =
        create_engine(bundle, asset_root, duration_engine_error);
    const std::string duration_update = duration_engine != nullptr
        ? duration_engine->update(
              "setcps(1); await samples('github:mot4i/garden/"
              "e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13/strudel.json'); "
              "globalThis.durationProbe = await getDuration('garden_bd', 0); "
              "s('garden_bd').gain(durationProbe)")
        : std::string{};
    const bool duration_update_settled = duration_engine != nullptr &&
        has_json_bool(duration_update, "ok", true);
    const std::string duration_play = duration_update_settled
        ? duration_engine->play()
        : std::string("Update was rejected");
    std::string duration_ready_status;
    if (duration_update_settled && duration_play.empty()) {
        for (int attempt = 0; attempt < 200; ++attempt) {
            duration_ready_status = duration_engine->host_check_snapshot();
            if (json_number_field(duration_ready_status, "queuedEvents") > 0.0) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    std::vector<float> duration_audio;
    const bool duration_event_queued = json_number_field(duration_ready_status, "queuedEvents") > 0.0;
    if (duration_update_settled && duration_play.empty() && duration_event_queued) {
        duration_engine->render_host(512U, duration_audio);
    }
    const bool duration_literal_matches = garden_samples_ready &&
        garden_sample_matches_window(
            duration_audio,
            garden_samples[0].get(),
            0,
            512U,
            static_cast<float>(kGardenKickDurationSeconds),
            1e-6F);
    std::cout << "native getDuration Garden kick expected=" << kGardenKickDurationSeconds
              << " update=" << duration_update_settled
              << " update_response=" << duration_update
              << " play=" << duration_play.empty()
              << " queued_before_render=" << duration_event_queued
              << " queued_status=" << duration_ready_status
              << " rendered_frames=" << (duration_audio.size() / kChannels)
              << " literal_gain_match=" << duration_literal_matches << '\n';
    check("native QuickJS awaits Garden getDuration and renders its literal 0.4980416666666667-second result",
          duration_update_settled && duration_play.empty() && duration_event_queued &&
              duration_literal_matches);
    const std::string sample_source = R"(setcps(1); s("bd sd hh sd"))";
    const std::string sample_update = engine->update(sample_source);
    check("sample-only source is accepted without note or frequency",
          has_json_bool(sample_update, "ok", true));
    check("sample-only playback starts", engine->play().empty());
    std::vector<float> garden_audio;
    engine->render_host(static_cast<std::size_t>(kSampleRate) * 7U, garden_audio);
    check("Garden output matches variant 0, onset frames, gain, and natural tails",
          garden_samples_ready && nonzero_finite(garden_audio) &&
              garden_sequence_matches(garden_audio, garden_samples,
                                      static_cast<std::size_t>(kSampleRate / 4), 0.8F));
    check_t04_sample_playback(bundle, asset_root, check);
    check_t05_sample_playback(bundle, asset_root, check);

    auto blocked_scheduler_source = std::make_unique<BlockingSampleAssetSource>(asset_root);
    BlockingSampleAssetSource* const blocked_scheduler_source_view = blocked_scheduler_source.get();
    std::string blocked_scheduler_create_error;
    std::unique_ptr<skotel::NativeEngine> blocked_scheduler_engine = skotel::NativeEngine::create(
        bundle, std::move(blocked_scheduler_source), blocked_scheduler_create_error);
    const std::string blocked_scheduler_update = blocked_scheduler_engine != nullptr
        ? blocked_scheduler_engine->update(
              R"(setcps(4); s("~ bd").slow(6).gain(.8))")
        : std::string{};
    const bool blocked_scheduler_accepted = blocked_scheduler_engine != nullptr &&
        has_json_bool(blocked_scheduler_update, "ok", true);
    const auto blocked_scheduler_play_begin = std::chrono::steady_clock::now();
    const bool blocked_scheduler_started = blocked_scheduler_accepted &&
        blocked_scheduler_engine->play().empty();
    const bool first_later_read_blocked = blocked_scheduler_started &&
        blocked_scheduler_source_view->wait_until_payload_read(std::chrono::seconds(10));
    // At 4 CPS, the seven-second active horizon spans 28 cycles. The pinned
    // s("~ bd").slow(6) events begin at cycles 3 and 9, outside the initial
    // validation query [0, 2) and in active queries [2, 4) and [8, 10).
    // The extra seven-second ordering span reaches about cycle 56, while the
    // rendered audio clock remains at frame 0 / cycle 0.
    std::future<std::string> blocked_scheduler_status;
    if (first_later_read_blocked) {
        blocked_scheduler_status = std::async(std::launch::async, [&] {
            return blocked_scheduler_engine->host_check_snapshot();
        });
    }
    const bool scheduler_status_ready_while_blocked = first_later_read_blocked &&
        blocked_scheduler_status.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    std::string blocked_scheduler_status_value;
    if (scheduler_status_ready_while_blocked) {
        blocked_scheduler_status_value = blocked_scheduler_status.get();
    }
    const bool first_read_still_blocked_at_scheduler_response = first_later_read_blocked &&
        blocked_scheduler_source_view->payload_read_is_blocked();
    const double blocked_query_until_cycle =
        json_number_field(blocked_scheduler_status_value, "queryUntilCycle");
    const std::int64_t blocked_query_until_frame = std::isfinite(blocked_query_until_cycle)
        ? static_cast<std::int64_t>(std::llround(blocked_query_until_cycle * kSampleRate / 4.0))
        : -1;
    const std::int64_t blocked_safe_publication_cutoff_frame = blocked_query_until_frame >= 0
        ? std::min<std::int64_t>(
              static_cast<std::int64_t>(7 * kSampleRate) + 1,
              blocked_query_until_frame - static_cast<std::int64_t>(7 * kSampleRate) - 1)
        : -1;
    const bool following_window_queried_while_reading = scheduler_status_ready_while_blocked &&
        first_read_still_blocked_at_scheduler_response &&
        std::abs(json_cycle(blocked_scheduler_status_value)) < 1e-9 &&
        json_number_field(blocked_scheduler_status_value, "renderedFrames") == 0.0 &&
        json_number_field(blocked_scheduler_status_value, "queryUntilCycle") >= 56.0 &&
        json_number_field(blocked_scheduler_status_value, "pendingSampleEvents") == 9.0;
    if (blocked_scheduler_engine != nullptr) {
        blocked_scheduler_source_view->release_payload_read();
    }
    if (blocked_scheduler_status.valid()) {
        blocked_scheduler_status.wait();
        blocked_scheduler_status_value = blocked_scheduler_status.get();
    }
    std::string blocked_scheduler_promoted_status;
    const auto blocked_scheduler_promotion_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (blocked_scheduler_engine != nullptr &&
           std::chrono::steady_clock::now() < blocked_scheduler_promotion_deadline) {
        blocked_scheduler_promoted_status = blocked_scheduler_engine->host_check_snapshot();
        if (json_number_field(blocked_scheduler_promoted_status, "pendingSampleEvents") == 0.0 &&
            json_number_field(blocked_scheduler_promoted_status, "queuedEvents") == 5.0 &&
            json_number_field(blocked_scheduler_promoted_status, "stagedEvents") == 4.0) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const bool following_window_promoted_without_clock_advance =
        !blocked_scheduler_promoted_status.empty() &&
        std::abs(json_cycle(blocked_scheduler_promoted_status)) < 1e-9 &&
        json_number_field(blocked_scheduler_promoted_status, "renderedFrames") == 0.0 &&
        json_number_field(blocked_scheduler_promoted_status, "pendingSampleEvents") == 0.0 &&
        json_number_field(blocked_scheduler_promoted_status, "queuedEvents") == 5.0 &&
        json_number_field(blocked_scheduler_promoted_status, "stagedEvents") == 4.0 &&
        json_number_field(blocked_scheduler_promoted_status, "queryUntilCycle") >= 56.0 &&
        blocked_query_until_frame == 672002 &&
        blocked_safe_publication_cutoff_frame == 336001 &&
        has_json_bool(blocked_scheduler_promoted_status, "playing", true) &&
        json_error_empty(blocked_scheduler_promoted_status);
    std::cout << "blocked scheduler timeline update_ok=" << blocked_scheduler_accepted
              << " play_ok=" << blocked_scheduler_started
              << " first_read_blocked=" << first_later_read_blocked
              << " status_ready_while_blocked=" << scheduler_status_ready_while_blocked
              << " read_still_blocked=" << first_read_still_blocked_at_scheduler_response
              << " cps=4 rendered_frame=0 rendered_cycle=0 active_horizon_cycles=28"
              << " query_windows=[0,2),[2,4),[8,10)"
              << " query_until_cycle=" << blocked_query_until_cycle
              << " query_until_frame=" << blocked_query_until_frame
              << " safe_publication_cutoff_frame=" << blocked_safe_publication_cutoff_frame
              << " held_status=" << blocked_scheduler_status_value
              << " promoted_status=" << blocked_scheduler_promoted_status << '\n';
    check("scheduler queries the cycle-9 sample window while cycle-3 payload read is held",
          following_window_queried_while_reading &&
              has_json_bool(blocked_scheduler_status_value, "playing", true));
    check("cycle-3 and cycle-9 sample events promote without advancing the audio clock",
          following_window_promoted_without_clock_advance);

    auto delayed_sample_source = std::make_unique<DelayedSampleAssetSource>(
        asset_root, std::chrono::milliseconds(250));
    DelayedSampleAssetSource* const delayed_sample_source_view = delayed_sample_source.get();
    std::string later_window_create_error;
    std::unique_ptr<skotel::NativeEngine> later_window_engine = skotel::NativeEngine::create(
        bundle, std::move(delayed_sample_source), later_window_create_error);
    const bool later_window_created = later_window_engine != nullptr;
    const std::string later_window_source = R"(setcps(4); s("~ bd").slow(6).gain(.8))";
    const std::string later_window_update = later_window_created
        ? later_window_engine->update(later_window_source)
        : std::string{};
    const bool later_window_updated = later_window_created &&
        has_json_bool(later_window_update, "ok", true);
    check("later-window sample scenario creates and accepts the cycle-3/cycle-9 pattern",
          later_window_created && later_window_updated);
    check("candidate prefill leaves sample in later active scheduling window",
          later_window_updated && delayed_sample_source_view->payload_reads() == 0);
    const auto later_window_play_begin = std::chrono::steady_clock::now();
    const std::string later_window_play = later_window_updated
        ? later_window_engine->play()
        : std::string("Update was rejected");
    const bool later_window_started = later_window_updated && later_window_play.empty();
    const bool later_payload_read_started = later_window_started &&
        delayed_sample_source_view->wait_for_payload_read_started(std::chrono::seconds(5));
    const std::string later_read_started_status = later_payload_read_started
        ? later_window_engine->host_check_snapshot()
        : std::string{};
    const bool later_query_advanced_while_reading = later_payload_read_started &&
        json_number_field(later_read_started_status, "queryUntilCycle") >= 10.0 &&
        json_number_field(later_read_started_status, "pendingSampleEvents") >= 1.0 &&
        json_number_field(later_read_started_status, "renderedFrames") == 0.0;
    const bool later_payload_read_completed = later_payload_read_started &&
        delayed_sample_source_view->wait_for_payload_read_completion(std::chrono::seconds(5));
    const auto later_payload_read_completed_at = later_payload_read_completed
        ? delayed_sample_source_view->payload_read_completed_at()
        : std::chrono::steady_clock::time_point{};
    const double later_payload_ready_after_play_ms = later_payload_read_completed
        ? std::chrono::duration<double, std::milli>(
              later_payload_read_completed_at - later_window_play_begin).count()
        : std::numeric_limits<double>::infinity();
    const std::int64_t later_first_onset_frame = static_cast<std::int64_t>(kSampleRate) * 3 / 4;
    const std::int64_t later_second_onset_frame = static_cast<std::int64_t>(kSampleRate) * 9 / 4;
    const double later_ready_deadline_ms =
        static_cast<double>(later_first_onset_frame) * 1000.0 / kSampleRate;
    const bool later_payload_before_safe_onset = later_payload_read_completed &&
        later_payload_ready_after_play_ms >= 0.0 &&
        later_payload_ready_after_play_ms < later_ready_deadline_ms;
    const auto later_promotion_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::string later_ready_status;
    auto later_promotion_observed_at = std::chrono::steady_clock::time_point{};
    while (later_payload_read_completed &&
           std::chrono::steady_clock::now() < later_promotion_deadline) {
        later_ready_status = later_window_engine->host_check_snapshot();
        if (json_number_field(later_ready_status, "pendingSampleEvents") == 0.0 &&
            json_number_field(later_ready_status, "queuedEvents") == 5.0 &&
            json_number_field(later_ready_status, "stagedEvents") == 4.0) {
            later_promotion_observed_at = std::chrono::steady_clock::now();
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const double later_promotion_after_play_ms =
        later_promotion_observed_at == std::chrono::steady_clock::time_point{}
            ? std::numeric_limits<double>::infinity()
            : std::chrono::duration<double, std::milli>(
                  later_promotion_observed_at - later_window_play_begin).count();
    const std::int64_t later_pcm_ready_frame =
        static_cast<std::int64_t>(json_number_field(later_ready_status, "renderedFrames"));
    const double later_query_until_cycle = json_number_field(later_ready_status, "queryUntilCycle");
    const long double later_query_until_frame_exact =
        static_cast<long double>(later_query_until_cycle) * kSampleRate / 4.0L;
    const std::int64_t later_query_until_frame = std::isfinite(later_query_until_cycle)
        ? static_cast<std::int64_t>(std::llround(later_query_until_frame_exact))
        : -1;
    const std::int64_t later_safe_publication_cutoff_frame = later_query_until_frame >= 0
        ? std::min<std::int64_t>(
              static_cast<std::int64_t>(7 * kSampleRate) + 1,
              later_query_until_frame - static_cast<std::int64_t>(7 * kSampleRate) - 1)
        : -1;
    const bool later_publication_frontier_matches = later_query_until_frame == 672002 &&
        later_safe_publication_cutoff_frame == 336001 &&
        json_number_field(later_ready_status, "pendingSampleEvents") == 0.0 &&
        json_number_field(later_ready_status, "queuedEvents") == 5.0 &&
        json_number_field(later_ready_status, "stagedEvents") == 4.0 &&
        later_first_onset_frame < later_safe_publication_cutoff_frame &&
        later_second_onset_frame < later_safe_publication_cutoff_frame &&
        static_cast<std::int64_t>(kSampleRate) * 33 / 4 >= later_safe_publication_cutoff_frame;
    std::vector<float> later_window_audio;
    if (later_payload_read_completed &&
        json_number_field(later_ready_status, "pendingSampleEvents") == 0.0 &&
        json_number_field(later_ready_status, "queuedEvents") == 5.0 &&
        json_number_field(later_ready_status, "stagedEvents") == 4.0) {
        later_window_engine->render_host(static_cast<std::size_t>(kSampleRate) * 3U, later_window_audio);
    }
    const bool exact_later_sample = later_window_started && garden_samples[0] != nullptr &&
        garden_sample_matches_window(
            later_window_audio,
            garden_samples[0].get(),
            static_cast<std::size_t>(later_first_onset_frame),
            512U,
            0.8F);
    const bool exact_cycle_nine_sample = later_window_started && garden_samples[0] != nullptr &&
        garden_sample_matches_window(
            later_window_audio,
            garden_samples[0].get(),
            static_cast<std::size_t>(later_second_onset_frame),
            512U,
            0.8F);
    const bool no_later_pcm_before_onset = later_window_started &&
        silent_finite_window(
            later_window_audio,
            0,
            static_cast<std::size_t>(later_first_onset_frame));
    const std::string later_window_status = later_window_started
        ? later_window_engine->host_check_snapshot()
        : std::string{};
    const std::int64_t later_final_rendered_frame =
        static_cast<std::int64_t>(json_number_field(later_window_status, "renderedFrames"));
    const bool later_pcm_ready_before_cutoff = later_payload_read_completed &&
        later_pcm_ready_frame >= 0 && later_pcm_ready_frame < later_first_onset_frame &&
        later_payload_before_safe_onset && later_safe_publication_cutoff_frame >= later_first_onset_frame;
    std::cout << "later sample timing cps=4 initial_query=[0,2) cycle3_query=[2,4) cycle9_query=[8,10)"
              << " active_horizon_cycles=28 query_until_cycle=" << later_query_until_cycle
              << " query_until_frame=" << later_query_until_frame
              << " safe_publication_cutoff_frame=" << later_safe_publication_cutoff_frame
              << " onset_cycle=3 onset_frame=" << later_first_onset_frame
              << " safe_onset_cutoff_frame=" << later_first_onset_frame
              << " read_started=" << later_payload_read_started
              << " read_completed=" << later_payload_read_completed
              << " read_completion_after_play_ms=" << later_payload_ready_after_play_ms
              << " ready_promotion_after_play_ms=" << later_promotion_after_play_ms
              << " safe_onset_wall_deadline_ms=" << later_ready_deadline_ms
              << " pcm_ready_frame=" << later_pcm_ready_frame
              << " ready_before_cutoff=" << later_pcm_ready_before_cutoff
              << " rendered_end_frame=" << later_final_rendered_frame
              << " no_pcm_before_onset=" << no_later_pcm_before_onset
              << " cycle3_pcm=" << exact_later_sample
              << " cycle9_pcm=" << exact_cycle_nine_sample
              << " queried_while_reading=" << later_query_advanced_while_reading
              << " safe_frontier_exact=" << later_publication_frontier_matches
              << " queued_events=" << json_number_field(later_ready_status, "queuedEvents")
              << " staged_events=" << json_number_field(later_ready_status, "stagedEvents")
              << " payload_reads=" << delayed_sample_source_view->payload_reads()
              << " status=" << later_window_status << '\n';
    check("future sample PCM is ready before its safe onset cutoff",
          later_pcm_ready_before_cutoff);
    check("ready events publish only through the exact safe nudge-ordering cutoff",
          later_publication_frontier_matches);
    check("future sample emits no PCM before its requested onset",
          no_later_pcm_before_onset);
    check("sample requested in a later scheduler window is decoded and audible before onset",
          later_window_started && later_payload_read_completed &&
                delayed_sample_source_view->payload_reads() == 1 &&
                later_query_advanced_while_reading && exact_later_sample && exact_cycle_nine_sample &&
                has_json_bool(later_window_status, "playing", true) &&
                json_error_empty(later_window_status));

    auto nudged_sample_source = std::make_unique<BlockingSampleAssetSource>(asset_root);
    BlockingSampleAssetSource* const nudged_sample_source_view = nudged_sample_source.get();
    std::string nudged_sample_create_error;
    std::unique_ptr<skotel::NativeEngine> nudged_sample_engine = skotel::NativeEngine::create(
        bundle, std::move(nudged_sample_source), nudged_sample_create_error);
    const std::string nudged_sample_update = nudged_sample_engine != nullptr
        ? nudged_sample_engine->update(R"(setcps(4); s("~ bd").slow(6).nudge(0.5).gain(.8))")
        : std::string{};
    const bool nudged_sample_updated = nudged_sample_engine != nullptr &&
        has_json_bool(nudged_sample_update, "ok", true);
    const bool nudged_sample_started = nudged_sample_updated && nudged_sample_engine->play().empty();
    const bool nudged_payload_held = nudged_sample_started &&
        nudged_sample_source_view->wait_until_payload_read(std::chrono::seconds(10));
    constexpr std::int64_t kNudgedNominalFrame = 3 * kSampleRate / 4;
    constexpr std::int64_t kNudgedOnsetFrame = kNudgedNominalFrame + kSampleRate / 2;
    constexpr std::int64_t kNudgedReadyFrame = kNudgedNominalFrame + kSampleRate / 4;
    std::vector<float> nudged_prefix_audio;
    if (nudged_payload_held) {
        nudged_sample_engine->render_host(
            static_cast<std::size_t>(kNudgedReadyFrame), nudged_prefix_audio);
    }
    const std::string nudged_held_status = nudged_payload_held
        ? nudged_sample_engine->host_check_snapshot()
        : std::string{};
    const bool held_read_spans_nominal_onset = nudged_payload_held &&
        static_cast<std::int64_t>(json_number_field(nudged_held_status, "renderedFrames")) ==
            kNudgedReadyFrame &&
        kNudgedReadyFrame > kNudgedNominalFrame &&
        json_number_field(nudged_held_status, "pendingSampleEvents") >= 1.0 &&
        json_number_field(nudged_held_status, "queryUntilCycle") >= 4.0 &&
        nudged_sample_source_view->payload_read_is_blocked();
    if (nudged_sample_engine != nullptr) {
        nudged_sample_source_view->release_payload_read();
    }
    std::string nudged_ready_status;
    const auto nudged_ready_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (nudged_sample_engine != nullptr &&
           std::chrono::steady_clock::now() < nudged_ready_deadline) {
        nudged_ready_status = nudged_sample_engine->host_check_snapshot();
        if (json_number_field(nudged_ready_status, "pendingSampleEvents") == 0.0 &&
            static_cast<std::int64_t>(json_number_field(nudged_ready_status, "renderedFrames")) ==
                kNudgedReadyFrame) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const double nudged_query_until_cycle = json_number_field(nudged_ready_status, "queryUntilCycle");
    const std::int64_t nudged_query_until_frame = std::isfinite(nudged_query_until_cycle)
        ? static_cast<std::int64_t>(std::llround(nudged_query_until_cycle * kSampleRate / 4.0))
        : -1;
    const std::int64_t nudged_safe_publication_cutoff = nudged_query_until_frame >= 0
        ? nudged_query_until_frame - static_cast<std::int64_t>(7 * kSampleRate) - 1
        : -1;
    const bool nudged_ready_after_nominal_before_onset = held_read_spans_nominal_onset &&
        json_number_field(nudged_ready_status, "pendingSampleEvents") == 0.0 &&
        static_cast<std::int64_t>(json_number_field(nudged_ready_status, "renderedFrames")) ==
            kNudgedReadyFrame &&
        kNudgedNominalFrame < kNudgedReadyFrame && kNudgedReadyFrame < kNudgedOnsetFrame &&
        nudged_safe_publication_cutoff >= kNudgedOnsetFrame;
    std::vector<float> nudged_tail_audio;
    if (nudged_ready_after_nominal_before_onset) {
        nudged_sample_engine->render_host(
            static_cast<std::size_t>(kSampleRate / 2), nudged_tail_audio);
    }
    std::vector<float> nudged_full_audio;
    nudged_full_audio.reserve(nudged_prefix_audio.size() + nudged_tail_audio.size());
    nudged_full_audio.insert(
        nudged_full_audio.end(), nudged_prefix_audio.begin(), nudged_prefix_audio.end());
    nudged_full_audio.insert(nudged_full_audio.end(), nudged_tail_audio.begin(), nudged_tail_audio.end());
    const bool nudged_silence_before_actual_onset = nudged_full_audio.size() >=
            static_cast<std::size_t>(kNudgedOnsetFrame) * kChannels &&
        silent_finite_window(nudged_full_audio, 0, static_cast<std::size_t>(kNudgedOnsetFrame));
    const bool nudged_pcm_at_actual_onset = garden_samples_ready && garden_samples[0] != nullptr &&
        // Pinned sampler.mjs starts at t+nudge but schedules ADSR from t, so the
        // expected envelope age at sample onset includes this positive nudge.
        garden_positive_nudge_matches_window(
            nudged_full_audio,
            garden_samples[0].get(),
            static_cast<std::size_t>(kNudgedNominalFrame),
            static_cast<std::size_t>(kNudgedOnsetFrame),
            512U,
            0.8F,
            480U);
    const std::string nudged_final_status = nudged_sample_engine != nullptr
        ? nudged_sample_engine->host_check_snapshot()
        : std::string{};
    std::cout << "positive-nudge delayed read cps=4 query_windows=[0,2),[2,4)"
              << " nominal_frame=" << kNudgedNominalFrame
              << " read_held_frame=" << json_number_field(nudged_held_status, "renderedFrames")
              << " publication_window=(" << kNudgedNominalFrame << ',' << kNudgedOnsetFrame << ')'
              << " actual_onset_frame=" << kNudgedOnsetFrame
              << " safe_publication_cutoff_frame=" << nudged_safe_publication_cutoff
              << " held_across_nominal=" << held_read_spans_nominal_onset
              << " ready_before_onset=" << nudged_ready_after_nominal_before_onset
              << " silent_before_onset=" << nudged_silence_before_actual_onset
              << " pcm_at_onset=" << nudged_pcm_at_actual_onset
              << " status=" << nudged_final_status << '\n';
    check("positive-nudged sample becomes ready after nominal onset but before safe actual onset",
          nudged_ready_after_nominal_before_onset &&
              has_json_bool(nudged_final_status, "playing", true) && json_error_empty(nudged_final_status));
    check("positive-nudged delayed sample stays silent before and renders at its exact actual onset",
          nudged_silence_before_actual_onset && nudged_pcm_at_actual_onset);

    const std::filesystem::path garden_native_path("build/m2/t03/garden-native.wav");
    std::error_code garden_output_error;
    std::filesystem::create_directories(garden_native_path.parent_path(), garden_output_error);
    check("T03 Garden native WAV written",
          !garden_output_error && write_wav(garden_native_path.string(), garden_audio));
    const std::string t04_reference_source = R"($: s("bd sd hh sd").bank("garden")
$: sound("bd:1:0.25 sd:-1:0.3 hh:2:0.35 bd:0.5:0.4").bank("garden")
$: s("bd sd").bank("garden").n("0.5 -1.5").gain(0.2)
$: s("bd sd hh sd").speed("2 -1 0 0.5").gain(0.15)
$: s("bd sd hh sd").note("C4 D3 60 C##").freq("440 220 880 660").speed("1 1 -1 0.5").unit("x c x x").begin("0 0.25 0.5 0.125").end("1 0.75 1 0.625").gain(0.15)
$: s("bd sd").note("C##-2 G8").gain(0.1))";
    std::string t04_create_error;
    std::unique_ptr<skotel::NativeEngine> t04_engine =
        create_engine(bundle, asset_root, t04_create_error);
    std::vector<float> t04_audio;
    bool t04_audio_ready = t04_engine != nullptr;
    if (t04_audio_ready) {
        const std::string t04_update = t04_engine->update("setcps(1); " + t04_reference_source);
        t04_audio_ready = has_json_bool(t04_update, "ok", true) && t04_engine->play().empty();
    }
    if (t04_audio_ready) {
        t04_engine->render_host(static_cast<std::size_t>(kSampleRate) * 2U, t04_audio);
    }
    const std::filesystem::path t04_native_path("build/m2/t04/garden-native.wav");
    std::error_code t04_output_error;
    std::filesystem::create_directories(t04_native_path.parent_path(), t04_output_error);
    check("T04 Garden native reference WAV written",
          t04_audio_ready && nonzero_finite(t04_audio) && !t04_output_error &&
              write_wav(t04_native_path.string(), t04_audio));

    constexpr std::array<const char*, 4> t05_reference_chains{
        R"($: s("bd ~ bd ~").bank("garden").loop(1).clip(4).cut(1))",
        R"($: s("sd ~ ~ ~").bank("garden").loop(1).loopBegin(0.25).loopEnd(0.75).duration(1).attack(0.01).decay(0.05).sustain(0.6).release(0.08).cut(2).nudge(0.005))",
        R"($: s("hh").bank("garden").splice(4, "0 1 2 3").gain(0.1))",
        R"($: s("bd").bank("garden").loopAt(2).gain(0.08))",
    };
    bool t05_individual_updates_ok = true;
    for (const char* chain : t05_reference_chains) {
        std::string isolation_create_error;
        std::unique_ptr<skotel::NativeEngine> isolated_engine =
            create_engine(bundle, asset_root, isolation_create_error);
        if (isolated_engine == nullptr) {
            std::cerr << "T05 isolated chain engine creation failed: source=" << chain
                      << " error=" << isolation_create_error << '\n';
            t05_individual_updates_ok = false;
            continue;
        }
        const std::string isolated_update = isolated_engine->update("setcps(1); " + std::string(chain));
        if (!has_json_bool(isolated_update, "ok", true)) {
            std::cerr << "T05 isolated chain Update failed: source=" << chain
                      << " response=" << isolated_update << '\n';
            t05_individual_updates_ok = false;
        }
    }
    check("T05 reference chains update independently", t05_individual_updates_ok);

    constexpr std::array<const char*, 9> t05_loop_chain_prefixes{
        R"($: s("sd ~ ~ ~"))",
        R"($: s("sd ~ ~ ~").bank("garden"))",
        R"($: s("sd ~ ~ ~").bank("garden").loop(1))",
        R"($: s("sd ~ ~ ~").bank("garden").loop(1).loopBegin(0.25))",
        R"($: s("sd ~ ~ ~").bank("garden").loop(1).loopBegin(0.25).loopEnd(0.75))",
        R"($: s("sd ~ ~ ~").bank("garden").loop(1).loopBegin(0.25).loopEnd(0.75).duration(1))",
        R"($: s("sd ~ ~ ~").bank("garden").loop(1).loopBegin(0.25).loopEnd(0.75).duration(1).attack(0.01).decay(0.05).sustain(0.6).release(0.08))",
        R"($: s("sd ~ ~ ~").bank("garden").loop(1).loopBegin(0.25).loopEnd(0.75).duration(1).attack(0.01).decay(0.05).sustain(0.6).release(0.08).cut(2))",
        R"($: s("sd ~ ~ ~").bank("garden").loop(1).loopBegin(0.25).loopEnd(0.75).duration(1).attack(0.01).decay(0.05).sustain(0.6).release(0.08).cut(2).nudge(0.005))",
    };
    std::string t05_prefix_create_error;
    std::unique_ptr<skotel::NativeEngine> t05_prefix_engine =
        create_engine(bundle, asset_root, t05_prefix_create_error);
    bool t05_prefix_updates_ok = t05_prefix_engine != nullptr;
    if (t05_prefix_updates_ok) {
        for (std::size_t index = 0; index < t05_loop_chain_prefixes.size(); ++index) {
            const char* const prefix = t05_loop_chain_prefixes[index];
            const std::string prefix_update =
                t05_prefix_engine->update("setcps(1); " + std::string(prefix));
            if (!has_json_bool(prefix_update, "ok", true)) {
                std::cerr << "T05 loop-chain prefix Update failed: step=" << index
                          << " source=" << prefix
                          << " response=" << prefix_update << '\n';
                t05_prefix_updates_ok = false;
            }
        }
    } else {
        std::cerr << "T05 loop-chain prefix engine creation failed: "
                  << t05_prefix_create_error << '\n';
    }
    check("T05 second reference chain control prefixes update independently",
          t05_prefix_updates_ok);

    const std::string t05_reference_source = R"($: s("bd ~ bd ~").bank("garden").loop(1).clip(4).cut(1)
$: s("sd ~ ~ ~").bank("garden").loop(1).loopBegin(0.25).loopEnd(0.75).duration(1).attack(0.01).decay(0.05).sustain(0.6).release(0.08).cut(2).nudge(0.005)
$: s("hh").bank("garden").splice(4, "0 1 2 3").gain(0.1)
$: s("bd").bank("garden").loopAt(2).gain(0.08))";
    std::string t05_create_error;
    std::unique_ptr<skotel::NativeEngine> t05_engine =
        create_engine(bundle, asset_root, t05_create_error);
    std::vector<float> t05_audio;
    std::string t05_update;
    std::string t05_play;
    bool t05_audio_ready = t05_engine != nullptr;
    if (t05_audio_ready) {
        t05_update = t05_engine->update("setcps(1); " + t05_reference_source);
        t05_audio_ready = has_json_bool(t05_update, "ok", true);
        if (t05_audio_ready) {
            t05_play = t05_engine->play();
            t05_audio_ready = t05_play.empty();
        }
    }
    if (t05_audio_ready) {
        t05_engine->render_host(static_cast<std::size_t>(kSampleRate) * 2U, t05_audio);
    }
    const std::filesystem::path t05_native_path("build/m2/t05/garden-native.wav");
    const bool t05_has_audio = nonzero_finite(t05_audio);
    const bool t05_wav_written =
        t05_audio_ready && t05_has_audio && write_wav(t05_native_path.string(), t05_audio);
    if (!t05_wav_written) {
        std::cerr << "T05 WAV stages: create_error=" << t05_create_error
                  << " update=" << t05_update
                  << " play=" << t05_play
                  << " audio_ready=" << t05_audio_ready
                  << " samples=" << t05_audio.size()
                  << " nonzero_finite=" << t05_has_audio << '\n';
    }
    check("T05 Garden native reference WAV written", t05_wav_written);

    const std::string coexisting_source =
        R"(setcps(1); stack(s("bd sd hh sd"), note("c3").s("sine").gain(.2)))";
    const double cycle_before_coexist = json_cycle(engine->status());
    const std::string coexist_update = engine->update(coexisting_source);
    check("sample and oscillator patterns are accepted together",
          has_json_bool(coexist_update, "ok", true));
    check("sample/oscillator Update preserves the cycle",
          std::abs(json_cycle(coexist_update) - cycle_before_coexist) < 0.05);
    const double coexist_cycle = json_cycle(coexist_update);
    const std::size_t coexist_onset_frame =
        std::isfinite(coexist_cycle)
            ? static_cast<std::size_t>(std::llround(
                  (std::ceil(coexist_cycle) - coexist_cycle) * static_cast<double>(kSampleRate)))
            : 0;
    const std::size_t coexist_probe_end = coexist_onset_frame + 101U;
    std::vector<float> coexist_audio;
    engine->render_host(coexist_probe_end, coexist_audio);
    check("Garden sample and oscillator both contribute to stereo output",
          garden_samples_ready &&
              garden_sample_coexists_with_oscillator(coexist_audio, garden_samples, coexist_onset_frame));
    std::string live_sample_error;
    std::unique_ptr<skotel::NativeEngine> live_sample_engine =
        create_engine(bundle, asset_root, live_sample_error);
    const std::string live_sample_start =
        R"(setcps(1); s("bd").bank("garden").gain(0.8))";
    const bool live_sample_started = live_sample_engine != nullptr &&
        has_json_bool(live_sample_engine->update(live_sample_start), "ok", true) &&
        live_sample_engine->play().empty();
    check("live Garden sample Update starts", live_sample_started);
    const std::string live_variant_source =
        R"(setcps(1); s("~ bd:1").bank("garden").speed(-1).begin(0.25).end(0.75).gain(0.2))";
    std::string live_variant_update;
    double live_cycle_before_update = 0.0;
    std::vector<float> live_sample_prefix;
    std::vector<float> live_sample_continuation;
    bool live_variant_ready = live_sample_started;
    if (live_variant_ready) {
        live_sample_engine->render_host(static_cast<std::size_t>(kSampleRate / 10), live_sample_prefix);
        live_cycle_before_update = json_cycle(live_sample_engine->status());
        live_variant_update = live_sample_engine->update(live_variant_source);
        live_variant_ready = has_json_bool(live_variant_update, "ok", true);
    }
    check("live variant and playback-control Update preserves phase",
          live_variant_ready && has_json_bool(live_variant_update, "playing", true) &&
              std::abs(json_cycle(live_variant_update) - live_cycle_before_update) < 0.05);
    if (live_variant_ready) {
        live_sample_engine->render_host(static_cast<std::size_t>(kSampleRate * 3 / 10),
                                        live_sample_continuation);
    }
    check("active Garden PCM remains valid through variant Update",
          live_variant_ready && garden_samples_ready && !garden_samples.empty() &&
              sample_output_matches(live_sample_prefix, *garden_samples[0], 1.0, false,
                                    0.0, 1.0, 0.8F) &&
              sample_output_matches(live_sample_continuation, *garden_samples[0], 1.0, false,
                                    0.0, 1.0, 0.8F,
                                    static_cast<std::size_t>(kSampleRate / 10)));


    constexpr std::size_t kBoundaryPolyphony = 32;
    const std::size_t bd_frame_count = garden_samples_ready
        ? static_cast<std::size_t>(garden_samples[0]->frame_count)
        : 0;
    if (garden_samples_ready && bd_frame_count > 0) {
        std::string boundary_source =
            "setcps(24000 / " + std::to_string(bd_frame_count) + "); stack(";
        for (std::size_t voice = 0; voice < kBoundaryPolyphony; ++voice) {
            if (voice != 0) {
                boundary_source += ',';
            }
            boundary_source += R"(s("bd").slow(2))";
        }
        boundary_source += R"(, s("~ sd")))";

        std::string boundary_create_error;
        std::unique_ptr<skotel::NativeEngine> boundary_engine =
            create_engine(bundle, asset_root, boundary_create_error);
        const std::string boundary_update = boundary_engine == nullptr
            ? std::string{}
            : boundary_engine->update(boundary_source);
        check("32 same-onset Garden voices and a boundary event are accepted",
              has_json_bool(boundary_update, "ok", true));
        const std::string boundary_play = boundary_engine == nullptr
            ? "boundary engine was not created"
            : boundary_engine->play();
        if (!boundary_play.empty()) {
            std::cout << "Boundary playback error: " << boundary_play << '\n';
        }
        check("boundary voice scenario starts", boundary_engine != nullptr && boundary_play.empty());
        if (boundary_engine != nullptr) {
            std::vector<float> boundary_audio;
            boundary_engine->render_host(bd_frame_count + 1024U, boundary_audio);
            const std::size_t boundary_frame = bd_frame_count;
            check("sd is audible exactly when the bd tails end",
                  garden_sample_matches_window(
                      boundary_audio, garden_samples[1].get(), boundary_frame, 512, 0.8F) &&
                      nonzero_finite_window(boundary_audio, boundary_frame, boundary_frame + 512));
            const std::string boundary_status = boundary_engine->status();
            check("boundary voice reclamation keeps playback active without overflow",
                  has_json_bool(boundary_status, "playing", true) && json_error_empty(boundary_status));
        } else {
            check("sd is audible exactly when the bd tails end", false);
            check("boundary voice reclamation keeps playback active without overflow", false);
        }
    } else {
        check("32 same-onset Garden voices and a boundary event are accepted", false);
        check("boundary voice scenario starts", false);
        check("sd is audible exactly when the bd tails end", false);
        check("boundary voice reclamation keeps playback active without overflow", false);
    }

    const std::string valid_source = R"(setcps(1); note("c3 [e3 g3] c4").s("sine").gain(.2))";
    const std::string valid_update = engine->update(valid_source);
    check("valid update accepted", has_json_bool(valid_update, "ok", true));
    check("successful responses use an empty error string", json_error_empty(valid_update));
    check("update response includes cycle", std::isfinite(json_cycle(valid_update)));
    check("successful Update reports finite nonnegative timing", has_finite_nonnegative_update_timing(valid_update));
    check("play starts without fallback", engine->play().empty());
    std::this_thread::sleep_for(std::chrono::seconds(4));
    const std::string idle_status = engine->status();
    check("idle worker keeps playback active", has_json_bool(idle_status, "playing", true));
    check("idle worker reports no error", json_error_empty(idle_status));

    std::vector<float> initial_audio;
    engine->render_host(static_cast<std::size_t>(kSampleRate * 3), initial_audio);
    check("rendered PCM is finite and nonzero", nonzero_finite(initial_audio));
    check("query retained beyond first cycle", json_cycle(engine->status()) > 2.0);

    const double before_pause = json_cycle(engine->status());
    engine->pause();
    const double paused_at = json_cycle(engine->status());
    std::vector<float> paused_audio;
    engine->render_host(static_cast<std::size_t>(kSampleRate / 10), paused_audio);
    const double after_paused_render = json_cycle(engine->status());
    check("pause freezes cycle", std::abs(after_paused_render - paused_at) < 1e-9 && paused_at >= before_pause);
    check("pause emits silence", !nonzero_finite(paused_audio));
    check("resume continues from pause", engine->play().empty());
    engine->render_host(static_cast<std::size_t>(kSampleRate / 5), paused_audio);
    check("resume advances cycle", json_cycle(engine->status()) > paused_at);

    const double before_update = json_cycle(engine->status());
    const std::string swap_result = engine->update(R"(setcps(2); note("c4").s("sqr").gain(.15))");
    const double after_update = json_cycle(swap_result);
    check("supported generation swap accepted", has_json_bool(swap_result, "ok", true));
    check("update preserves audio clock", std::abs(after_update - before_update) < 0.05);
    const double tempo_start = json_cycle(engine->status());
    engine->render_host(static_cast<std::size_t>(kSampleRate / 4), paused_audio);
    const double tempo_end = json_cycle(engine->status());
    check("tempo change uses new cps", tempo_end - tempo_start > 0.4 && tempo_end - tempo_start < 0.6);

    const std::string long_note_result = engine->update(
        R"(setcps(1); note("c4").s("sine").slow(4).gain(.2))");
    check("long whole event accepted", has_json_bool(long_note_result, "ok", true));
    std::vector<float> long_note_audio;
    engine->render_host(static_cast<std::size_t>(kSampleRate * 2.75), long_note_audio);
    check("long note remains audible after two-cycle window", nonzero_finite_window(
        long_note_audio,
        static_cast<std::size_t>(kSampleRate * 2.1),
        static_cast<std::size_t>(kSampleRate * 2.7)));

    const std::string inherited_state_result = engine->update(
        R"(note(getTime() > 0 && getIsStarted() && getCps() == 1 ? "c4" : "h4").s("sine").gain(.15))");
    check("nonzero cycle and started state reach candidate evaluation", has_json_bool(inherited_state_result, "ok", true));
    const double inherited_tempo_start = json_cycle(engine->status());
    engine->render_host(static_cast<std::size_t>(kSampleRate / 4), paused_audio);
    const double inherited_tempo_end = json_cycle(engine->status());
    check("omitted-tempo Update inherits active cps", inherited_tempo_end - inherited_tempo_start > 0.2 &&
        inherited_tempo_end - inherited_tempo_start < 0.3);

    engine->pause();
    const double paused_updates_cycle = json_cycle(engine->status());
    const std::string paused_state_result = engine->update(
        R"(note(getTime() > 0 && !getIsStarted() && getCps() == 1 ? "c4" : "h4").s("triangle").gain(.2))");
    check("paused nonzero cycle and stopped state reach candidate evaluation", has_json_bool(paused_state_result, "ok", true));
    bool paused_updates_ok = true;
    std::string paused_update_error;
    for (int i = 0; i < 16; ++i) {
        const std::string paused_update = engine->update(R"(setcps(1); note("c4").s("triangle").gain(.2))");
        if (!has_json_bool(paused_update, "ok", true) && paused_update_error.empty()) {
            paused_update_error = paused_update;
        }
        paused_updates_ok = paused_updates_ok && has_json_bool(paused_update, "ok", true);
    }
    if (!paused_update_error.empty()) {
        std::cout << "paused update error: " << paused_update_error << '\n';
    }
    check("repeated paused updates stay accepted", paused_updates_ok);
    check("repeated paused updates keep cycle frozen", std::abs(json_cycle(engine->status()) - paused_updates_cycle) < 1e-9);
    const std::string query_clock_result = engine->update(
        R"(const anchor = getTime(); note("c4").gain(ref(() => getTime() < anchor + 1.5 ? .15 : 0)).s("sine"))");
    check("query clock candidate accepted", has_json_bool(query_clock_result, "ok", true));
    check("queries use current cycle instead of future lookahead", engine->play().empty());
    std::vector<float> query_clock_audio;
    engine->render_host(static_cast<std::size_t>(kSampleRate / 2), query_clock_audio);
    check("query clock keeps playback active", has_json_bool(engine->status(), "playing", true) && nonzero_finite(query_clock_audio));
    const std::string generative_result = engine->update(
        R"(setcps(1); note("<c3 e3 g3>").s("triangle").gain(.2))");
    check("generative pattern accepted", has_json_bool(generative_result, "ok", true));
    check("generative play resumes", engine->play().empty());
    std::vector<float> generative_audio;
    engine->render_host(static_cast<std::size_t>(kSampleRate * 4), generative_audio);
    check("generative audio continues after initial window", nonzero_finite_window(
        generative_audio,
        static_cast<std::size_t>(kSampleRate * 2.2),
        static_cast<std::size_t>(kSampleRate * 3.8)));

    const std::uint64_t syntax_generation = json_generation(engine->status());
    const std::string syntax_result = engine->update("setcps(1); note(");
    check("syntax failure is explicit", has_json_bool(syntax_result, "ok", false));
    check("syntax failure keeps playback", has_json_bool(engine->status(), "playing", true));
    check("syntax failure preserves generation", json_generation(engine->status()) == syntax_generation);

    const std::uint64_t unknown_generation = json_generation(engine->status());
    const std::string unknown_result = engine->update(R"(setcps(1); note("c4").s("sampler").gain(.2))");
    check("unknown audio fails explicitly", has_json_bool(unknown_result, "ok", false));
    check("unknown audio reports useful error", json_error_contains(unknown_result, "unsupported sound"));
    check("unknown audio keeps active generation", has_json_bool(engine->status(), "playing", true));
    check("unknown audio preserves generation", json_generation(engine->status()) == unknown_generation);

    const std::string midi_result = engine->update(R"(setcps(2); note(60).s("triangle").gain(.12))");
    check("numeric MIDI note is accepted", has_json_bool(midi_result, "ok", true));

    const std::string getter_result = engine->update(
        R"(setcps(1); globalThis.skotel = { get query() { while (true) {} }, update: globalThis.skotel.update }; note("c4").s("sine"))");
    check("hung query getter is interrupted", has_json_bool(getter_result, "ok", false));
    check("hung query getter reports interruption", json_error_contains(getter_result, "interrupted"));
    check("hung getter preserves playback", has_json_bool(engine->status(), "playing", true));

    const std::string hung_result = engine->update("while (true) {}");
    check("hung update is interrupted", has_json_bool(hung_result, "ok", false));
    check("hung update preserves playback", has_json_bool(engine->status(), "playing", true));

    const std::uint64_t concurrent_generation = json_generation(engine->status());
    std::atomic<bool> concurrent_started{false};
    std::string concurrent_first_result;
    std::thread concurrent_update([&] {
        concurrent_started.store(true, std::memory_order_release);
        concurrent_first_result = engine->update("setcps(1); while (true) {}");
    });
    while (!concurrent_started.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const std::string concurrent_second_result = engine->update(valid_source);
    concurrent_update.join();
    check("concurrent Update is rejected", has_json_bool(concurrent_second_result, "ok", false) &&
        json_error_contains(concurrent_second_result, "another candidate update"));
    check("concurrent Update preserves active playback", has_json_bool(concurrent_second_result, "playing", true) &&
        has_json_bool(engine->status(), "playing", true));
    check("concurrent Update preserves generation", json_generation(concurrent_second_result) == concurrent_generation &&
        json_generation(engine->status()) == concurrent_generation &&
        has_json_bool(concurrent_first_result, "ok", false));

    std::string pause_cancel_create_error;
    std::unique_ptr<skotel::NativeEngine> pause_cancel_engine =
        create_engine(bundle, asset_root, pause_cancel_create_error);
    check("pause-cancel scenario engine created", pause_cancel_engine != nullptr);
    if (pause_cancel_engine != nullptr) {
        check("pause-cancel scenario starts active code",
            has_json_bool(pause_cancel_engine->update(valid_source), "ok", true) &&
            pause_cancel_engine->play().empty());
        const std::uint64_t pause_cancel_generation = json_generation(pause_cancel_engine->status());
        std::atomic<bool> pause_update_started{false};
        std::string pause_cancel_result;
        std::thread pause_update([&] {
            pause_update_started.store(true, std::memory_order_release);
            pause_cancel_result = pause_cancel_engine->update("setcps(1); while (true) {}");
        });
        while (!pause_update_started.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        pause_cancel_engine->pause();
        pause_update.join();
        const std::string pause_cancel_status = pause_cancel_engine->status();
        check("Pause cancels a staged Update", has_json_bool(pause_cancel_result, "ok", false) &&
            json_error_contains(pause_cancel_result, "cancelled by pause"));
        check("Pause cancellation preserves generation", json_generation(pause_cancel_status) == pause_cancel_generation &&
            !has_json_bool(pause_cancel_status, "playing", true));
        std::vector<float> pause_cancel_audio;
        check("Pause cancellation preserves active program", pause_cancel_engine->play().empty());
        pause_cancel_engine->render_host(static_cast<std::size_t>(kSampleRate / 4), pause_cancel_audio);
        check("Pause cancellation resumes prior audio", nonzero_finite(pause_cancel_audio));
    } else {
        std::cout << "pause-cancel create error: " << pause_cancel_create_error << '\n';
        check("pause-cancel scenario starts active code", false);
        check("Pause cancels a staged Update", false);
        check("Pause cancellation preserves generation", false);
        check("Pause cancellation preserves active program", false);
        check("Pause cancellation resumes prior audio", false);
    }

    std::string stop_create_error;
    std::unique_ptr<skotel::NativeEngine> stop_engine =
        create_engine(bundle, asset_root, stop_create_error);
    check("shutdown scenario engine created", stop_engine != nullptr);
    if (stop_engine != nullptr) {
        std::atomic<bool> stop_update_started{false};
        std::string stop_update_result;
        std::thread stop_update([&] {
            stop_update_started.store(true, std::memory_order_release);
            stop_update_result = stop_engine->update("while (true) {}");
        });
        while (!stop_update_started.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const auto stop_begin = std::chrono::steady_clock::now();
        stop_engine.reset();
        stop_update.join();
        const double stop_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - stop_begin).count();
        std::cout << "shutdown in-flight Update_ms=" << stop_ms
                  << " response=" << stop_update_result << '\n';
        check("shutdown resolves an in-flight Update", has_json_bool(stop_update_result, "ok", false));
        check("shutdown resolves an in-flight Update promptly", stop_ms < 5000.0);
    } else {
        std::cout << "shutdown create error: " << stop_create_error << '\n';
        check("shutdown resolves an in-flight Update", false);
        check("shutdown resolves an in-flight Update promptly", false);
    }

    // Paced high-CPS load: a one-event-per-cycle sine pattern at the native
    // ceiling. Two-cycle staging is only 31.25 ms here, so the timeout must not
    // run on the scheduling worker.
    std::string wall_clock_create_error;
    std::unique_ptr<skotel::NativeEngine> wall_clock_engine =
        create_engine(bundle, asset_root, wall_clock_create_error);
    check("wall-clock scenario engine created", wall_clock_engine != nullptr);
    if (wall_clock_engine != nullptr) {
        using Clock = std::chrono::steady_clock;
        constexpr std::size_t kWallClockBlockFrames = 256;
        constexpr double kWallClockCps = 64.0;
        const double lookahead_ms = 2.0 * 1000.0 / kWallClockCps;
        std::cout << "wall-clock workload cps=" << kWallClockCps
                  << " candidate_query_ms=" << lookahead_ms
                  << " active_runway_ms=7000"
                  << " required_candidate_work_ms=6500"
                  << " block_ms=" << static_cast<double>(kWallClockBlockFrames) * 1000.0 /
                         static_cast<double>(kSampleRate)
                  << '\n';

        struct RenderBlock final {
            Clock::time_point begin;
            Clock::time_point end;
            bool finite = false;
            bool nonzero = false;
        };
        struct UpdateWindow final {
            const char* name = nullptr;
            Clock::time_point begin;
            Clock::time_point end;
            std::string response;
        };

        const std::string sustained_a =
            R"(setcps(64); note("c4").s("sine").gain(.15))";
        const std::string sustained_b =
            R"(setcps(64); note("e4").s("sine").gain(.15))";
        const std::string initial_result = wall_clock_engine->update(sustained_a);
        check("wall-clock sustained tone accepted", has_json_bool(initial_result, "ok", true));
        check("wall-clock sustained tone starts", wall_clock_engine->play().empty());

        std::vector<RenderBlock> render_blocks;
        render_blocks.reserve(4096);
        std::vector<UpdateWindow> update_windows;
        update_windows.reserve(3);
        std::atomic<bool> stop_rendering{false};
        const auto render_start = Clock::now();
        const auto block_period = std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(
                static_cast<double>(kWallClockBlockFrames) / static_cast<double>(kSampleRate)));
        std::thread render_thread([&] {
            std::vector<float> block(kWallClockBlockFrames * static_cast<std::size_t>(kChannels));
            std::size_t block_index = 0;
            while (!stop_rendering.load(std::memory_order_acquire)) {
                const auto begin = Clock::now();
                wall_clock_engine->render_audio(block.data(), static_cast<int>(kWallClockBlockFrames));
                const auto end = Clock::now();
                bool finite = true;
                bool nonzero = false;
                for (const float sample : block) {
                    finite = finite && std::isfinite(sample);
                    nonzero = nonzero || std::abs(sample) > 1e-5F;
                }
                render_blocks.push_back(RenderBlock{begin, end, finite, nonzero});
                ++block_index;
                std::this_thread::sleep_until(render_start + block_period * block_index);
            }
        });

        const auto run_wall_clock_update = [&](const char* name, const std::string& source) {
            UpdateWindow window;
            window.name = name;
            window.begin = Clock::now();
            window.response = wall_clock_engine->update(source);
            window.end = Clock::now();
            const double duration_ms =
                std::chrono::duration<double, std::milli>(window.end - window.begin).count();
            std::cout << "wall-clock " << name << " update_ms=" << duration_ms << '\n';
            std::cout << "wall-clock " << name << " response=" << window.response << '\n';
            update_windows.push_back(std::move(window));
        };

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        run_wall_clock_update("successful", sustained_b);
        run_wall_clock_update("syntax-invalid", "setcps(64); note(");
        run_wall_clock_update("timed-out", "setcps(64); while (true) {}");

        stop_rendering.store(true, std::memory_order_release);
        render_thread.join();

        check("wall-clock supported Update accepted", has_json_bool(update_windows[0].response, "ok", true));
        check("wall-clock syntax failure keeps playback active", has_json_bool(update_windows[1].response, "ok", false) &&
            has_json_bool(update_windows[1].response, "playing", true));
        check("wall-clock timeout keeps playback active", has_json_bool(update_windows[2].response, "ok", false) &&
            has_json_bool(update_windows[2].response, "playing", true) &&
            json_error_contains(update_windows[2].response, "interrupted"));
        check("wall-clock timeout uses bounded budget",
            std::chrono::duration<double, std::milli>(update_windows[2].end - update_windows[2].begin).count() >= 600.0);
        check("wall-clock final status remains active", has_json_bool(wall_clock_engine->status(), "playing", true));

        const auto pcm_overlaps_update = [&](const UpdateWindow& update) {
            std::size_t overlap_count = 0;
            std::size_t nonfinite_count = 0;
            std::size_t silent_run = 0;
            std::size_t max_silent_blocks = 0;
            for (const RenderBlock& block : render_blocks) {
                if (block.end <= update.begin || block.begin >= update.end) {
                    continue;
                }
                ++overlap_count;
                nonfinite_count += block.finite ? 0 : 1;
                if (block.nonzero) {
                    silent_run = 0;
                } else {
                    ++silent_run;
                    max_silent_blocks = std::max(max_silent_blocks, silent_run);
                }
            }
            std::cout << "wall-clock " << update.name
                      << " overlap_blocks=" << overlap_count
                      << " nonfinite_blocks=" << nonfinite_count
                      << " max_silent_blocks=" << max_silent_blocks << '\n';
            return overlap_count != 0 && nonfinite_count == 0 && max_silent_blocks == 0;
        };
        check("wall-clock PCM continuous through successful Update", pcm_overlaps_update(update_windows[0]));
        check("wall-clock PCM continuous through syntax failure", pcm_overlaps_update(update_windows[1]));
        check("wall-clock PCM continuous through timeout", pcm_overlaps_update(update_windows[2]));
    } else {
        std::cout << "wall-clock create error: " << wall_clock_create_error << '\n';
        check("wall-clock sustained tone accepted", false);
        check("wall-clock sustained tone starts", false);
        check("wall-clock supported Update accepted", false);
        check("wall-clock syntax failure keeps playback active", false);
        check("wall-clock timeout keeps playback active", false);
        check("wall-clock timeout uses bounded budget", false);
        check("wall-clock final status remains active", false);
        check("wall-clock PCM continuous through successful Update", false);
        check("wall-clock PCM continuous through syntax failure", false);
        check("wall-clock PCM continuous through timeout", false);
    }

    std::string capacity_create_error;
    std::unique_ptr<skotel::NativeEngine> capacity_engine =
        create_engine(bundle, asset_root, capacity_create_error);
    check("capacity-envelope scenario engine created", capacity_engine != nullptr);
    if (capacity_engine != nullptr) {
        const std::string dense_source =
            R"(setcps(64); note("c4 c4 c4 c4 c4 c4 c4 c4 c4 c4 c4 c4 c4 c4 c4 c4").s("sine").gain(.05))";
        const std::string dense_result = capacity_engine->update(dense_source);
        check("capacity-envelope dense pattern accepted", has_json_bool(dense_result, "ok", true));
        check("capacity-envelope playback starts", capacity_engine->play().empty());
        const auto capacity_update_begin = std::chrono::steady_clock::now();
        const std::string capacity_result =
            capacity_engine->update(R"(setcps(64); note("c4").s("sine").gain(.05))");
        const double capacity_update_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - capacity_update_begin).count();
        std::cout << "capacity-envelope workload cps=64 events_per_cycle=16 queue_capacity=4096"
                  << " candidate_update_ms=" << capacity_update_ms
                  << " response=" << capacity_result << '\n';
        check("candidate rejected before insufficient queue headroom",
            has_json_bool(capacity_result, "ok", false) &&
            has_json_bool(capacity_result, "playing", true) &&
            json_error_contains(capacity_result, "event queue capacity"));
    } else {
        std::cout << "capacity-envelope create error: " << capacity_create_error << '\n';
        check("capacity-envelope dense pattern accepted", false);
        check("capacity-envelope playback starts", false);
        check("candidate rejected before insufficient queue headroom", false);
    }

    // Candidates prime safe replacement events before commit. These failures
    // are beyond that frontier and exercise recovery after adoption.
    engine.reset();
    std::string recovery_create_error;
    std::unique_ptr<skotel::NativeEngine> recovery_engine =
        create_engine(bundle, asset_root, recovery_create_error);
    check("deferred recovery scenario engine created", recovery_engine != nullptr);
    if (recovery_engine != nullptr) {
        const std::string healthy_a =
            R"(setcps(1); note("<c3 e3 g3>").s("sine").gain(.15))";
        check("stateful predecessor accepted", has_json_bool(recovery_engine->update(healthy_a), "ok", true));
        check("stateful predecessor starts", recovery_engine->play().empty());

        const auto run_recovery_case = [&](const std::string& label,
                                           const std::string& failed_source,
                                           const std::string& expected_error) {
            const double phase_before = json_cycle(recovery_engine->status());
            const std::string staged = recovery_engine->update(failed_source);
            check((label + " candidate accepted").c_str(), has_json_bool(staged, "ok", true));
            const std::uint64_t failed_generation = json_generation(staged);
            check((label + " candidate source published before failure").c_str(),
                  json_string_equals(staged, "activeSource", failed_source));
            const std::string play_result = recovery_engine->play();
            check((label + " play request completes").c_str(), play_result.empty());

            std::vector<float> recovered_audio;
            recovery_engine->render_host(static_cast<std::size_t>(kSampleRate * 2), recovered_audio);
            const std::string recovered = recovery_engine->status();
            const double recovered_phase = json_cycle(recovered);
            const double expected_phase = phase_before + 2.0;
            const bool recovered_a = json_string_equals(recovered, "activeSource", healthy_a);
            const bool advanced_generation = json_generation(recovered) > failed_generation;
            const bool resumed = has_json_bool(recovered, "playing", true);
            const bool phase_preserved =
                std::isfinite(recovered_phase) && recovered_phase >= phase_before &&
                std::abs(recovered_phase - expected_phase) < 0.05;
            const bool reports_error = json_error_contains(recovered, expected_error);
            const bool audible = nonzero_finite_window(
                recovered_audio,
                static_cast<std::size_t>(kSampleRate * 1.25),
                static_cast<std::size_t>(kSampleRate * 1.9));
            if (!play_result.empty() || !recovered_a || !resumed || !phase_preserved || !audible) {
                std::cerr << label << " recovery details: phase_before=" << phase_before
                          << " expected_phase=" << expected_phase
                          << " actual_phase=" << recovered_phase
                          << " failed_generation=" << failed_generation
                          << " active_generation=" << json_generation(recovered)
                          << " play=" << play_result
                          << " status=" << recovered
                          << " audible=" << audible << '\n';
            }
            check((label + " restores active source A").c_str(), recovered_a);
            check((label + " advances past failed generation").c_str(), advanced_generation);
            check((label + " resumes playback").c_str(), resumed);
            check((label + " preserves current phase").c_str(), phase_preserved);
            check((label + " reports the failed draft error").c_str(), reports_error);
            check((label + " renders finite audible recovered tail").c_str(), audible);
        };

        run_recovery_case(
            "delayed unsupported asset",
            R"(setcps(1); note("c4").s("<sine sampler>").slow(12).gain(.15))",
            "unsupported sound");
        run_recovery_case(
            "later thrown query",
            R"(let firstBegin; globalThis.skotel.query = (begin, end) => { if (firstBegin === undefined) firstBegin = begin; if (begin >= firstBegin + 10) throw "deferred query boom"; return []; }; setcps(1); note("<c3 e3 g3>").s("sine").gain(.15))",
            "query rejected at cycle");
        run_recovery_case(
            "timed-out query",
            R"(let firstBegin; globalThis.skotel.query = (begin, end) => { if (firstBegin === undefined) firstBegin = begin; if (begin >= firstBegin + 10) { while (true) {} } return []; }; setcps(1); note("<c3 e3 g3>").s("sine").gain(.15))",
            "interrupted");
        // The earlier recovery cases advance the predecessor to cycle 6; cycle 18
        // is beyond candidate prefill and still inside active scheduling's horizon.
        run_recovery_case(
            "injected unavailable asset",
            R"(setcps(1); note("c4").s("<sine missingbank>").slow(18).gain(.15))",
            "unsupported sound");

        std::string sample_recovery_create_error;
        std::unique_ptr<skotel::NativeEngine> sample_recovery_engine =
            create_engine(bundle, asset_root, sample_recovery_create_error);
        const std::string healthy_sample_source = R"(setcps(1); s("bd").gain(.8))";
        const bool healthy_sample_accepted = sample_recovery_engine != nullptr &&
            has_json_bool(sample_recovery_engine->update(healthy_sample_source), "ok", true) &&
            sample_recovery_engine->play().empty();
        const std::string failing_sample_candidate =
            R"(let firstBegin; globalThis.skotel.query = (begin, end) => { if (firstBegin === undefined) firstBegin = begin; if (begin >= firstBegin + 10) throw "sample recovery boom"; return []; }; setcps(1); note("c4").s("sine").gain(.15))";
        const std::string failing_sample_update = healthy_sample_accepted
            ? sample_recovery_engine->update(failing_sample_candidate)
            : std::string{};
        const bool failing_sample_accepted = healthy_sample_accepted &&
            has_json_bool(failing_sample_update, "ok", true);
        const std::string sample_recovery_play = failing_sample_accepted
            ? sample_recovery_engine->play()
            : std::string("sample candidate was not accepted");
        std::vector<float> sample_recovery_audio;
        if (failing_sample_accepted && sample_recovery_play.empty()) {
            sample_recovery_engine->render_host(static_cast<std::size_t>(kSampleRate) * 2U, sample_recovery_audio);
        }
        const std::string sample_recovery_status = sample_recovery_engine != nullptr
            ? sample_recovery_engine->status()
            : std::string{};
        check("sample predecessor candidate and deferred query failure are accepted",
              healthy_sample_accepted && failing_sample_accepted);
        check("recovery prepares and pins predecessor sample events before publication",
              sample_recovery_play.empty() &&
                  json_string_equals(sample_recovery_status, "activeSource", healthy_sample_source) &&
                  has_json_bool(sample_recovery_status, "playing", true) &&
                  nonzero_finite_window(sample_recovery_audio, 0, static_cast<std::size_t>(kSampleRate)) &&
                  garden_sample_matches_window(sample_recovery_audio, garden_samples[0].get(), 0, 512, 0.8F));

        recovery_engine->pause();
        const std::string paused_recovery = recovery_engine->status();
        const double paused_recovery_cycle = json_cycle(paused_recovery);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const std::string still_paused_recovery = recovery_engine->status();
        check("recovery Pause stops playback", has_json_bool(paused_recovery, "playing", false));
        check("recovery Pause prevents automatic resume",
              has_json_bool(still_paused_recovery, "playing", false) &&
              std::abs(json_cycle(still_paused_recovery) - paused_recovery_cycle) < 1e-9);
    } else {
        std::cout << "deferred recovery create error: " << recovery_create_error << '\n';
        check("stateful predecessor accepted", false);
        check("stateful predecessor starts", false);
        check("deferred recovery cases", false);
        check("recovery Pause stops playback", false);
        check("recovery Pause prevents automatic resume", false);
    }

    std::string no_predecessor_create_error;
    std::unique_ptr<skotel::NativeEngine> no_predecessor_engine =
        create_engine(bundle, asset_root, no_predecessor_create_error);
    check("no-predecessor fatal scenario engine created", no_predecessor_engine != nullptr);
    if (no_predecessor_engine != nullptr) {
        const std::string no_predecessor_source =
            R"(let calls = 0; globalThis.skotel.query = (begin, end) => { if (++calls > 1) throw "no predecessor boom"; return []; }; setcps(1); note("c4").s("sine").gain(.15))";
        const std::string no_predecessor_update = no_predecessor_engine->update(no_predecessor_source);
        check("no-predecessor candidate accepted", has_json_bool(no_predecessor_update, "ok", true));
        const std::uint64_t no_predecessor_generation = json_generation(no_predecessor_update);
        const std::string no_predecessor_play = no_predecessor_engine->play();
        const std::string no_predecessor_status = no_predecessor_engine->status();
        check("no-predecessor fatal reports the failed query",
              no_predecessor_play.find("no healthy predecessor") != std::string::npos &&
              has_json_bool(no_predecessor_status, "fatal", true));
        check("no-predecessor fatal stops playback",
              has_json_bool(no_predecessor_status, "playing", false));
        check("no-predecessor fatal advances generation",
              json_generation(no_predecessor_status) > no_predecessor_generation);
    } else {
        std::cout << "no-predecessor create error: " << no_predecessor_create_error << '\n';
        check("no-predecessor candidate accepted", false);
        check("no-predecessor fatal reports the failed query", false);
        check("no-predecessor fatal stops playback", false);
        check("no-predecessor fatal advances generation", false);
    }

    std::string pause_recovery_create_error;
    std::unique_ptr<skotel::NativeEngine> pause_recovery_engine =
        create_engine(bundle, asset_root, pause_recovery_create_error);
    check("Pause-during-timeout recovery scenario engine created", pause_recovery_engine != nullptr);
    if (pause_recovery_engine != nullptr) {
        const std::string pause_healthy_a =
            R"(setcps(1); note("<c3 e3 g3>").s("sine").gain(.15))";
        const std::string pause_failed_b =
            R"(let firstBegin; globalThis.skotel.query = (begin, end) => { if (firstBegin === undefined) firstBegin = begin; if (begin >= firstBegin + 10) { while (true) {} } return []; }; setcps(1); note("c4").s("sine").gain(.15))";
        check("Pause-during-timeout predecessor accepted",
              has_json_bool(pause_recovery_engine->update(pause_healthy_a), "ok", true) &&
              pause_recovery_engine->play().empty());
        const std::string pause_failed_update = pause_recovery_engine->update(pause_failed_b);
        check("Pause-during-timeout candidate accepted", has_json_bool(pause_failed_update, "ok", true));

        std::atomic<bool> timeout_started{false};
        std::string timeout_play_result;
        std::thread timeout_play([&] {
            timeout_started.store(true, std::memory_order_release);
            timeout_play_result = pause_recovery_engine->play();
        });
        while (!timeout_started.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const auto pause_begin = std::chrono::steady_clock::now();
        pause_recovery_engine->pause();
        const double pause_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - pause_begin).count();
        timeout_play.join();
        const std::string pause_recovery_status = pause_recovery_engine->status();
        std::cout << "Pause-during-timeout pause_ms=" << pause_ms
                  << " play_response=" << timeout_play_result << '\n';
        check("Pause-during-timeout waits for bounded query",
              pause_ms >= 500.0 && pause_ms < 5000.0);
        const bool pause_restored_predecessor =
            json_string_equals(pause_recovery_status, "activeSource", pause_healthy_a) &&
            json_error_contains(pause_recovery_status, "interrupted");
        if (!pause_restored_predecessor) {
            std::cerr << "Pause-during-timeout recovery status: " << pause_recovery_status << '\n';
        }
        check("Pause-during-timeout restores predecessor", pause_restored_predecessor);
        check("Pause-during-timeout leaves recovery paused",
              has_json_bool(pause_recovery_status, "playing", false));
        const double pause_recovery_cycle = json_cycle(pause_recovery_status);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const std::string pause_recovery_still_paused = pause_recovery_engine->status();
        check("Pause-during-timeout does not auto-resume",
              has_json_bool(pause_recovery_still_paused, "playing", false) &&
              std::abs(json_cycle(pause_recovery_still_paused) - pause_recovery_cycle) < 1e-9);
    } else {
        std::cout << "Pause-during-timeout create error: " << pause_recovery_create_error << '\n';
        check("Pause-during-timeout predecessor accepted", false);
        check("Pause-during-timeout candidate accepted", false);
        check("Pause-during-timeout waits for bounded query", false);
        check("Pause-during-timeout restores predecessor", false);
        check("Pause-during-timeout leaves recovery paused", false);
        check("Pause-during-timeout does not auto-resume", false);
    }

    check("WAV output written", write_wav(argv[2], initial_audio));

    std::cout << "checks: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
