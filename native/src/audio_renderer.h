#pragma once

#include "audio_types.h"
#include "spsc_event_queue.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace skotel {

struct AudioState final {
    std::atomic<std::int64_t> rendered_frames{0};
    std::atomic<bool> playing{false};
    std::atomic<std::uint64_t> generation{1};
    std::atomic<std::uint32_t> queue_overflows{0};
    std::atomic<std::uint32_t> voice_overflows{0};
    std::atomic<int> stream_error_code{0};
};

class AudioRenderer final {
public:
    AudioRenderer(AudioState& state, SpscEventQueue<ScheduledEvent, kEventQueueCapacity>& events) noexcept;

    // Called by the AAudio callback or by the host WAV renderer. It only uses
    // fixed storage, atomics, and the SPSC queue; it never enters JS or JNI.
    void render(float* interleaved_output, int frame_count) noexcept;
    // Called after the audio callback stops and the scheduling worker joins.
    void reset_after_callback_stop() noexcept;

private:
    struct Voice final {
        bool active = false;
        bool retiring = false;
        std::int64_t begin_frame = 0;
        std::int64_t end_frame = 0;
        std::int64_t retire_start_frame = 0;
        std::int64_t retire_end_frame = 0;
        std::uint64_t start_order = 0;
        std::uint64_t dispatch_order = 0;
        double frequency = 0.0;
        double phase = 0.0;
        float gain = 0.0F;
        Waveform waveform = Waveform::Sine;
        SampleSlot* sample_slot = nullptr;
        const PreparedSample* sample = nullptr;
        double sample_offset_frames = 0.0;
        double sample_begin = 0.0;
        double sample_end = 1.0;
        double sample_speed = 1.0;
        double playback_rate = 1.0;
        SampleUnit sample_unit = SampleUnit::Unchanged;
        bool sample_reversed = false;
        std::int64_t sample_start_frame = 0;
        std::int64_t sample_hold_end_frame = 0;
        double sample_loop_begin = 0.0;
        double sample_loop_end = 1.0;
        double sample_attack_frames = 48.0;
        double sample_decay_frames = 48.0;
        double sample_sustain = 1.0;
        double sample_release_frames = 480.0;
        double sample_cut_group = 0.0;
        std::int64_t sample_cut_fade_start_frame = 0;
        std::int64_t sample_cut_fade_end_frame = 0;
        bool sample_loop = false;
        bool sample_has_cut = false;
        bool sample_cut_fading = false;
    };
    void clear_voices() noexcept;
    static void release_voice(Voice& voice) noexcept;
    void load_pending_event() noexcept;
    bool start_event(const ScheduledEvent& event, std::int64_t frame) noexcept;
    void mix_voice(Voice& voice, std::int64_t frame, float& left_mix, float& right_mix) noexcept;
    float oscillator(const Voice& voice) const noexcept;

    AudioState& state_;
    SpscEventQueue<ScheduledEvent, kEventQueueCapacity>& events_;
    Voice voices_[kMaxVoices]{};
    Voice retiring_voices_[kMaxVoices]{};
    // Exclusive ends of the potentially active prefixes; never move live voices.
    std::size_t voice_end_ = 0;
    std::size_t retiring_end_ = 0;
    std::uint64_t next_voice_order_ = 0;
    ScheduledEvent pending_event_{};
    bool has_pending_event_ = false;
    std::uint64_t active_generation_ = 1;
    std::uint64_t pending_generation_ = 0;
};

} // namespace skotel
