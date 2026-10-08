#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace skotel {

class PreparedSample;
class SampleSlot;
struct SampleAssetEntry;

constexpr int kAudioSampleRate = 48000;
constexpr int kAudioChannels = 2;
constexpr std::size_t kMaxEventsPerQuery = 256;
constexpr std::size_t kEventQueueCapacity = 4096;
constexpr std::size_t kMaxVoices = 128;
constexpr std::int64_t kSampleCutFadeFrames = kAudioSampleRate / 100;
constexpr double kMaxSampleNudgeSeconds = 7.0;

enum class Waveform : std::uint8_t {
    Sine,
    Saw,
    Square,
    Triangle,
};

enum class SampleUnit : std::uint8_t {
    Unchanged,
    Cycles,
};

struct CycleEvent {
    double begin = 0.0;
    double end = 0.0;
    double frequency = 0.0;
    float gain = 0.0F;
    Waveform waveform = Waveform::Sine;
    std::uint64_t query_order = 0;
    const SampleAssetEntry* sample_entry = nullptr;
    SampleSlot* sample_slot = nullptr;
    // Prepared on a non-callback worker and retained by sample_slot.
    const PreparedSample* sample = nullptr;
    double sample_offset_frames = 0.0;
    double sample_duration_seconds = 0.0;
    double sample_begin = 0.0;
    double sample_end = 1.0;
    double sample_speed = 1.0;
    double playback_rate = 1.0;
    SampleUnit sample_unit = SampleUnit::Unchanged;
    bool sample_reversed = false;
    double sample_hold_duration_cycles = 0.0;
    double sample_loop_begin = 0.0;
    double sample_loop_end = 1.0;
    double sample_attack_seconds = 0.001;
    double sample_decay_seconds = 0.001;
    double sample_sustain = 1.0;
    double sample_release_seconds = 0.01;
    double sample_nudge_seconds = 0.0;
    // A query at the current cycle may finish preparing after its first frame.
    // Future events still require readiness before their safe onset.
    bool sample_allow_late_start = false;
    double sample_cut_group = 0.0;
    bool sample_natural_duration = true;
    bool sample_loop = false;
    bool sample_has_cut = false;
};

struct QueryBatch {
    std::array<CycleEvent, kMaxEventsPerQuery> events{};
    std::size_t count = 0;
};

struct ScheduledEvent {
    std::uint64_t generation = 0;
    std::int64_t begin_frame = 0;
    std::int64_t publication_frame = 0;
    std::int64_t end_frame = 0;
    std::uint64_t dispatch_order = 0;
    double frequency = 0.0;
    float gain = 0.0F;
    Waveform waveform = Waveform::Sine;
    // One atomic slot pin moves from the scheduler queue to a callback voice.
    // The slot owner is retired only by SampleAssetStore's non-callback worker.
    SampleSlot* sample_slot = nullptr;
    bool sample_pinned = false;
    const PreparedSample* sample = nullptr;
    bool sample_allow_late_publication = false;
    double sample_offset_frames = 0.0;
    double sample_begin = 0.0;
    double sample_end = 1.0;
    double sample_speed = 1.0;
    double playback_rate = 1.0;
    SampleUnit sample_unit = SampleUnit::Unchanged;
    bool sample_reversed = false;
    std::int64_t sample_start_frame = 0;
    std::int64_t sample_hold_end_frame = 0;
    std::int64_t sample_stop_frame = 0;
    double sample_loop_begin = 0.0;
    double sample_loop_end = 1.0;
    double sample_attack_frames = 48.0;
    double sample_decay_frames = 48.0;
    double sample_sustain = 1.0;
    double sample_release_frames = 480.0;
    double sample_cut_group = 0.0;
    std::int64_t sample_cut_fade_start_frame = 0;
    std::int64_t sample_cut_fade_end_frame = 0;
    bool sample_cut_fading = false;
    bool sample_cut_predecessor_deferred = false;
    bool sample_loop = false;
    bool sample_has_cut = false;
};



} // namespace skotel
