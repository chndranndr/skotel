#include "audio_renderer.h"
#include "skotel/sample_assets.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace skotel {
namespace {

constexpr double kPi = 3.1415926535897932384626433832795;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kSampleRate = static_cast<double>(kAudioSampleRate);
constexpr std::int64_t kAttackFrames = 128;
constexpr std::int64_t kReleaseFrames = 480;
constexpr std::int64_t kVoiceRetireFrames = kAudioSampleRate / 4;

std::int64_t add_frames_saturated(std::int64_t frame, std::int64_t amount) noexcept {
    return frame > std::numeric_limits<std::int64_t>::max() - amount
        ? std::numeric_limits<std::int64_t>::max()
        : frame + amount;
}

} // namespace

AudioRenderer::AudioRenderer(
    AudioState& state,
    SpscEventQueue<ScheduledEvent, kEventQueueCapacity>& events) noexcept
    : state_(state), events_(events) {}

void AudioRenderer::clear_voices() noexcept {
    for (Voice& voice : voices_) {
        release_voice(voice);
    }
    for (Voice& voice : retiring_voices_) {
        release_voice(voice);
    }
    voice_end_ = 0;
    retiring_end_ = 0;
}

void AudioRenderer::release_voice(Voice& voice) noexcept {
    if (voice.sample_slot != nullptr) {
        SampleAssetStore::release_pin(voice.sample_slot);
        voice.sample_slot = nullptr;
    }
    voice.active = false;
    voice.sample = nullptr;
}

void AudioRenderer::reset_after_callback_stop() noexcept {
    clear_voices();
    if (has_pending_event_ && pending_event_.sample_slot != nullptr) {
        SampleAssetStore::release_pin(pending_event_.sample_slot);
    }
    pending_event_ = ScheduledEvent{};
    has_pending_event_ = false;
    ScheduledEvent discarded;
    while (events_.pop(discarded)) {
        if (discarded.sample_slot != nullptr) {
            SampleAssetStore::release_pin(discarded.sample_slot);
        }
    }
}

void AudioRenderer::load_pending_event() noexcept {
    if (has_pending_event_) {
        return;
    }
    ScheduledEvent event;
    while (events_.pop(event)) {
        if (event.generation < active_generation_ ||
            (pending_generation_ != 0 && event.generation < pending_generation_)) {
            if (event.sample_slot != nullptr) {
                SampleAssetStore::release_pin(event.sample_slot);
            }
            continue;
        }
        pending_event_ = event;
        has_pending_event_ = true;
        return;
    }
}

bool AudioRenderer::start_event(const ScheduledEvent& event, std::int64_t frame) noexcept {
    if (event.sample != nullptr && !event.sample_allow_late_publication &&
        event.publication_frame > event.sample_start_frame) {
        return false;
    }
    std::int64_t event_end_frame = event.end_frame;
    std::int64_t sample_start_frame = event.sample_start_frame;
    if (event.sample != nullptr && frame > sample_start_frame) {
        if (event.sample_stop_frame <= frame) {
            return false;
        }
        sample_start_frame = frame;
        event_end_frame = event.sample_stop_frame;
        if (!event.sample_loop) {
            const long double source_duration_frames = std::max(
                0.0L,
                static_cast<long double>(event.end_frame) -
                    static_cast<long double>(event.sample_start_frame));
            const long double source_end_frame =
                static_cast<long double>(frame) + source_duration_frames;
            if (std::isfinite(source_end_frame) &&
                source_end_frame < static_cast<long double>(std::numeric_limits<std::int64_t>::max())) {
                event_end_frame = std::min(
                    event_end_frame, static_cast<std::int64_t>(std::llround(source_end_frame)));
            }
        }
    }
    if (event_end_frame <= frame ||
        (event.gain == 0.0F && (event.sample == nullptr || !event.sample_has_cut)) ||
        (event.sample == nullptr && event.frequency <= 0.0) ||
        (event.sample != nullptr &&
         (event.sample->frame_count == 0 || event.playback_rate <= 0.0 || !std::isfinite(event.playback_rate)))) {
        return false;
    }

    for (Voice& voice : voices_) {
        if (voice.active && voice.end_frame <= frame) {
            release_voice(voice);
        }
    }
    for (Voice& voice : retiring_voices_) {
        if (voice.active && (voice.end_frame <= frame || voice.retire_end_frame <= frame)) {
            release_voice(voice);
        }
    }

    Voice* free_voice = nullptr;
    for (Voice& voice : voices_) {
        if (!voice.active) {
            free_voice = &voice;
            break;
        }
    }
    if (free_voice == nullptr) {
        Voice* oldest = nullptr;
        for (Voice& voice : voices_) {
            if (oldest == nullptr || voice.start_order < oldest->start_order) {
                oldest = &voice;
            }
        }
        if (oldest == nullptr) {
            state_.voice_overflows.fetch_add(1, std::memory_order_relaxed);
            state_.playing.store(false, std::memory_order_release);
            return false;
        }
        Voice* tail = nullptr;
        for (Voice& voice : retiring_voices_) {
            if (!voice.active) {
                tail = &voice;
                break;
            }
            if (tail == nullptr || voice.retire_start_frame < tail->retire_start_frame ||
                (voice.retire_start_frame == tail->retire_start_frame &&
                 voice.start_order < tail->start_order)) {
                tail = &voice;
            }
        }
        if (tail == nullptr) {
            state_.voice_overflows.fetch_add(1, std::memory_order_relaxed);
            state_.playing.store(false, std::memory_order_release);
            return false;
        }
        if (tail->active) {
            release_voice(*tail);
        }
        retiring_end_ = std::max(retiring_end_, static_cast<std::size_t>(tail - retiring_voices_) + 1);
        *tail = *oldest;
        tail->retiring = true;
        tail->retire_start_frame = frame;
        tail->retire_end_frame = add_frames_saturated(frame, kVoiceRetireFrames);
        free_voice = oldest;
        free_voice->active = false;
        free_voice->sample_slot = nullptr;
        free_voice->sample = nullptr;
    }

    if (event.sample != nullptr && event.sample_has_cut &&
        !event.sample_cut_predecessor_deferred) {
        Voice* previous = nullptr;
        const auto consider_cut_voice = [&event, &previous](Voice& voice) {
            const bool dispatch_precedes = voice.dispatch_order <= event.dispatch_order;
            if (voice.active && voice.sample != nullptr && voice.sample_has_cut &&
                voice.sample_cut_group == event.sample_cut_group && dispatch_precedes &&
                (previous == nullptr || voice.dispatch_order > previous->dispatch_order ||
                 (voice.dispatch_order == previous->dispatch_order &&
                  voice.start_order > previous->start_order))) {
                previous = &voice;
            }
        };
        for (Voice& voice : voices_) {
            consider_cut_voice(voice);
        }
        for (Voice& voice : retiring_voices_) {
            consider_cut_voice(voice);
        }
        if (previous != nullptr) {
            previous->sample_cut_fading = true;
            previous->sample_cut_fade_start_frame = event.sample_start_frame;
            previous->sample_cut_fade_end_frame =
                add_frames_saturated(event.sample_start_frame, kSampleCutFadeFrames);
        }
    }


    voice_end_ = std::max(voice_end_, static_cast<std::size_t>(free_voice - voices_) + 1);
    free_voice->active = true;
    free_voice->retiring = false;
    free_voice->begin_frame = event.begin_frame;
    free_voice->end_frame = event_end_frame;
    free_voice->retire_start_frame = 0;
    free_voice->retire_end_frame = 0;
    free_voice->start_order = next_voice_order_++;
    free_voice->dispatch_order = event.dispatch_order;
    free_voice->frequency = event.frequency;
    free_voice->phase = 0.0;
    free_voice->gain = event.gain;
    free_voice->waveform = event.waveform;
    free_voice->sample_slot = event.sample_slot;
    free_voice->sample = event.sample;
    free_voice->sample_offset_frames = event.sample_offset_frames;
    free_voice->sample_begin = event.sample_begin;
    free_voice->sample_end = event.sample_end;
    free_voice->sample_speed = event.sample_speed;
    free_voice->sample_unit = event.sample_unit;
    free_voice->playback_rate = event.playback_rate;
    free_voice->sample_reversed = event.sample_reversed;
    free_voice->sample_start_frame = sample_start_frame;
    free_voice->sample_hold_end_frame = event.sample_hold_end_frame;
    free_voice->sample_loop_begin = event.sample_loop_begin;
    free_voice->sample_loop_end = event.sample_loop_end;
    free_voice->sample_attack_frames = event.sample_attack_frames;
    free_voice->sample_decay_frames = event.sample_decay_frames;
    free_voice->sample_sustain = event.sample_sustain;
    free_voice->sample_release_frames = event.sample_release_frames;
    free_voice->sample_cut_group = event.sample_cut_group;
    free_voice->sample_loop = event.sample_loop;
    free_voice->sample_has_cut = event.sample_has_cut;
    free_voice->sample_cut_fading = event.sample_cut_fading;
    free_voice->sample_cut_fade_start_frame = event.sample_cut_fade_start_frame;
    free_voice->sample_cut_fade_end_frame = event.sample_cut_fade_end_frame;
    if (event.sample == nullptr) {
        const double elapsed = static_cast<double>(std::max<std::int64_t>(0, frame - event.begin_frame));
        free_voice->phase = std::fmod(elapsed * event.frequency / kSampleRate, 1.0);
        if (free_voice->phase < 0.0) {
            free_voice->phase += 1.0;
        }
    }
    return true;
}

float AudioRenderer::oscillator(const Voice& voice) const noexcept {
    switch (voice.waveform) {
    case Waveform::Sine:
        return static_cast<float>(std::sin(voice.phase * kTwoPi));
    case Waveform::Saw:
        return static_cast<float>(2.0 * voice.phase - 1.0);
    case Waveform::Square:
        return voice.phase < 0.5 ? 1.0F : -1.0F;
    case Waveform::Triangle:
        return static_cast<float>(1.0 - 4.0 * std::abs(voice.phase - 0.5));
    }
    return 0.0F;
}

void AudioRenderer::mix_voice(
    Voice& voice,
    std::int64_t frame,
    float& left_mix,
    float& right_mix) noexcept {
    if (!voice.active) {
        return;
    }
    if (frame >= voice.end_frame || (voice.retiring && frame >= voice.retire_end_frame)) {
        release_voice(voice);
        return;
    }

    const float retirement_gain = voice.retiring
        ? static_cast<float>(voice.retire_end_frame - frame) /
              static_cast<float>(voice.retire_end_frame - voice.retire_start_frame)
        : 1.0F;

    if (voice.sample != nullptr) {
        double offset = voice.sample_offset_frames +
                        static_cast<double>(frame - voice.sample_start_frame) * voice.playback_rate;
        if (voice.sample_loop) {
            const double loop_begin = voice.sample_loop_begin * voice.sample->frame_count;
            const double loop_end = voice.sample_loop_end * voice.sample->frame_count;
            const double loop_length = loop_end - loop_begin;
            if (offset >= loop_end) {
                offset = loop_begin + std::fmod(offset - loop_end, loop_length);
            }
        }
        const double source_position = voice.sample_reversed
            ? static_cast<double>(voice.sample->frame_count - 1U) - offset
            : offset;
        if (!std::isfinite(source_position) || source_position < 0.0 ||
            source_position >= static_cast<double>(voice.sample->frame_count)) {
            release_voice(voice);
            return;
        }
        const std::size_t sample_frames = static_cast<std::size_t>(voice.sample->frame_count);
        const std::size_t source_first_frame = static_cast<std::size_t>(source_position);
        const std::size_t second_frame = std::min(source_first_frame + 1U, sample_frames - 1U);
        const float fraction =
            static_cast<float>(source_position - static_cast<double>(source_first_frame));
        const std::size_t first_offset = source_first_frame * kAudioChannels;
        const std::size_t second_offset = second_frame * kAudioChannels;
        float envelope = 1.0F;
        if (frame >= voice.begin_frame) {
            const double hold_frames =
                static_cast<double>(voice.sample_hold_end_frame - voice.begin_frame);
            const auto hold_value = [&](double age) {
                if (age < voice.sample_attack_frames) {
                    return age / voice.sample_attack_frames;
                }
                if (age < voice.sample_attack_frames + voice.sample_decay_frames) {
                    return 1.0 + (age - voice.sample_attack_frames) *
                                     (voice.sample_sustain - 1.0) / voice.sample_decay_frames;
                }
                return voice.sample_sustain;
            };
            if (frame < voice.sample_hold_end_frame) {
                envelope = static_cast<float>(hold_value(static_cast<double>(frame - voice.begin_frame)));
            } else if (voice.sample_release_frames > 0.0) {
                const double release_age =
                    static_cast<double>(frame - voice.sample_hold_end_frame);
                envelope = release_age < voice.sample_release_frames
                    ? static_cast<float>(
                          hold_value(hold_frames) * (1.0 - release_age / voice.sample_release_frames))
                    : 0.0F;
            } else {
                envelope = 0.0F;
            }
        }
        float cut_gain = 1.0F;
        if (voice.sample_cut_fading && frame >= voice.sample_cut_fade_start_frame) {
            const std::int64_t fade_frames =
                voice.sample_cut_fade_end_frame - voice.sample_cut_fade_start_frame;
            cut_gain = fade_frames > 0 && frame < voice.sample_cut_fade_end_frame
                ? static_cast<float>(voice.sample_cut_fade_end_frame - frame) /
                      static_cast<float>(fade_frames)
                : 0.0F;
        }
        const float sample_gain = voice.gain * envelope * cut_gain * retirement_gain;
        left_mix += (voice.sample->interleaved_pcm[first_offset] * (1.0F - fraction) +
                     voice.sample->interleaved_pcm[second_offset] * fraction) * sample_gain;
        right_mix += (voice.sample->interleaved_pcm[first_offset + 1U] * (1.0F - fraction) +
                      voice.sample->interleaved_pcm[second_offset + 1U] * fraction) * sample_gain;
        return;
    }

    const std::int64_t age = frame - voice.begin_frame;
    const std::int64_t remaining = voice.end_frame - frame;
    float envelope = 1.0F;
    if (age < kAttackFrames) {
        envelope = std::min(envelope, static_cast<float>(age) / static_cast<float>(kAttackFrames));
    }
    if (remaining < kReleaseFrames) {
        envelope = std::min(envelope, static_cast<float>(remaining) / static_cast<float>(kReleaseFrames));
    }
    const float oscillator_sample =
        oscillator(voice) * voice.gain * std::max(0.0F, envelope) * retirement_gain;
    left_mix += oscillator_sample;
    right_mix += oscillator_sample;
    voice.phase += voice.frequency / kSampleRate;
    voice.phase -= std::floor(voice.phase);
}


void AudioRenderer::render(float* interleaved_output, int frame_count) noexcept {
    if (interleaved_output == nullptr || frame_count <= 0) {
        return;
    }

    const std::uint64_t requested_generation = state_.generation.load(std::memory_order_acquire);
    if (requested_generation != active_generation_) {
        pending_generation_ = requested_generation;
        if (has_pending_event_ && pending_event_.generation < requested_generation) {
            if (pending_event_.sample_slot != nullptr) {
                SampleAssetStore::release_pin(pending_event_.sample_slot);
            }
            pending_event_ = ScheduledEvent{};
            has_pending_event_ = false;
        }
    }

    const bool playing = state_.playing.load(std::memory_order_acquire);
    const std::size_t output_samples = static_cast<std::size_t>(frame_count) * kAudioChannels;
    for (std::size_t i = 0; i < output_samples; ++i) {
        interleaved_output[i] = 0.0F;
    }
    if (!playing) {
        // AAudio normally keeps invoking this callback while paused. Drain
        // stale generations here so repeated paused updates cannot fill the
        // bounded queue; keep one current event pending for resume.
        load_pending_event();
        return;
    }

    const std::int64_t first_frame = state_.rendered_frames.load(std::memory_order_relaxed);
    for (int frame_index = 0; frame_index < frame_count; ++frame_index) {
        const std::int64_t frame = first_frame + frame_index;
        const std::uint64_t current_generation = state_.generation.load(std::memory_order_acquire);
        if (current_generation != active_generation_) {
            pending_generation_ = current_generation;
            if (has_pending_event_ && pending_event_.generation < current_generation) {
                if (pending_event_.sample_slot != nullptr) {
                    SampleAssetStore::release_pin(pending_event_.sample_slot);
                }
                pending_event_ = ScheduledEvent{};
                has_pending_event_ = false;
            }
        }

        load_pending_event();
        while (has_pending_event_ && pending_event_.generation <= current_generation &&
               (pending_event_.sample != nullptr ? pending_event_.sample_start_frame : pending_event_.begin_frame) <=
                   frame) {
            if (pending_event_.generation > active_generation_) {
                clear_voices();
                active_generation_ = pending_event_.generation;
                pending_generation_ = 0;
            }
            const bool accepted = start_event(pending_event_, frame);
            if (!accepted && pending_event_.sample_slot != nullptr) {
                SampleAssetStore::release_pin(pending_event_.sample_slot);
            }
            pending_event_ = ScheduledEvent{};
            has_pending_event_ = false;
            load_pending_event();
        }

        float left_mix = 0.0F;
        float right_mix = 0.0F;
        for (std::size_t i = 0; i < voice_end_; ++i) {
            mix_voice(voices_[i], frame, left_mix, right_mix);
        }
        for (std::size_t i = 0; i < retiring_end_; ++i) {
            mix_voice(retiring_voices_[i], frame, left_mix, right_mix);
        }

        const std::size_t output_index = static_cast<std::size_t>(frame_index) * kAudioChannels;
        interleaved_output[output_index] = std::clamp(left_mix, -1.0F, 1.0F);
        interleaved_output[output_index + 1] = std::clamp(right_mix, -1.0F, 1.0F);
    }
    // Trim once per buffer, not per sample. Interior holes keep their original
    // positions so the mix order, cut groups and voice stealing stay identical.
    while (voice_end_ > 0 && !voices_[voice_end_ - 1].active) --voice_end_;
    while (retiring_end_ > 0 && !retiring_voices_[retiring_end_ - 1].active) --retiring_end_;
    state_.rendered_frames.fetch_add(frame_count, std::memory_order_release);
}

} // namespace skotel
