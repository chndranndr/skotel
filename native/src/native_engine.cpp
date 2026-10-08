#include "skotel/native_engine.h"

#include "audio_renderer.h"
#include "quickjs_session.h"
#include "spsc_event_queue.h"

#if defined(__ANDROID__)
#include "android_audio.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <iomanip>
#include <limits>
#include <locale>
#include <mutex>
#include <new>
#include <sstream>
#include <string_view>
#include <thread>
#include <utility>

namespace skotel {
namespace {

using SteadyClock = std::chrono::steady_clock;

constexpr double kDefaultCps = 0.5;
constexpr double kTimingUnavailableMs = -1.0;
// ponytail: validate only two cycles ahead; a complete-program proof would
// require unbounded execution. Candidate work has one bounded worker and one
// pending result so it cannot block active scheduling or grow a worker pool.
constexpr double kLookaheadCycles = 2.0;
// Candidate staging stays inside the 6.5 s active headroom budget; each
// QuickJS bundle, Update, and query operation retains its existing time limit.
constexpr double kCandidateWorkBudgetSeconds = 6.5;
constexpr double kActiveLookaheadSeconds = 7.0;
// Publish only starts earlier than the query frontier minus the maximum
// negative nudge, with a frame guard for cycle/frame rounding.
constexpr std::int64_t kMaxSampleNudgeFrames = static_cast<std::int64_t>(
    kMaxSampleNudgeSeconds * static_cast<double>(kAudioSampleRate));
constexpr std::int64_t kNudgeOrderingGuardFrames = 2;
// A failed query may consume its 750 ms budget before the 1 s predecessor
// recovery query, with 500 ms reserved for scheduling overhead.
constexpr double kRecoveryWorkBudgetSeconds = 1.0;
constexpr double kQuickJsQueryBudgetSeconds = 0.75;
constexpr double kCandidateReplacementRunwaySeconds =
    kRecoveryWorkBudgetSeconds + kQuickJsQueryBudgetSeconds + 0.5;
constexpr double kCandidateReplacementHorizonSeconds =
    kMaxSampleNudgeSeconds + kCandidateReplacementRunwaySeconds +
    static_cast<double>(kNudgeOrderingGuardFrames - 1) / static_cast<double>(kAudioSampleRate);
constexpr std::size_t kRenderChunkFrames = 256;

double elapsed_ms(SteadyClock::time_point begin, SteadyClock::time_point end) {
    if (begin == SteadyClock::time_point{}) {
        return kTimingUnavailableMs;
    }
    const double elapsed = std::chrono::duration<double, std::milli>(end - begin).count();
    return std::isfinite(elapsed) ? std::max(0.0, elapsed) : kTimingUnavailableMs;
}

std::string json_escape(std::string_view value) {
    std::string escaped;
    escaped.reserve(value.size() + 8);
    for (const char character : value) {
        switch (character) {
        case '\\': escaped += "\\\\"; break;
        case '"': escaped += "\\\""; break;
        case '\n': escaped += "\\n"; break;
        case '\r': escaped += "\\r"; break;
        case '\t': escaped += "\\t"; break;
        default:
            if (static_cast<unsigned char>(character) < 0x20U) {
                escaped += '?';
            } else {
                escaped += character;
            }
            break;
        }
    }
    return escaped;
}

std::string json_number(double value) {
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::setprecision(17) << value;
    return stream.str();
}

std::string error_json(const std::string& error) {
    return "\"" + json_escape(error) + "\"";
}

} // namespace

struct NativeEngine::Impl final {
    enum class RequestType : std::uint8_t {
        LoadBundle,
        Update,
        InstallCatalog,
        Play,
        Pause,
        Status,
#if !defined(__ANDROID__)
        HostCheckSnapshot,
#endif
        Stop,
    };

    enum class UpdateState : std::uint8_t {
        Pending,
        Committing,
        Committed,
        Cancelled,
        Rejected,
    };

    struct UpdateTiming final {
        SteadyClock::time_point started_at{};
        double request_queue_preflight_ms = kTimingUnavailableMs;
        double runtime_creation_ms = kTimingUnavailableMs;
        double bundle_load_ms = kTimingUnavailableMs;
        double code_evaluation_ms = kTimingUnavailableMs;
        double initial_query_ms = kTimingUnavailableMs;
        double conversion_adoption_ms = kTimingUnavailableMs;
        double total_update_ms = kTimingUnavailableMs;
    };

    struct UpdateControl final {
        std::atomic<UpdateState> state{UpdateState::Pending};
    };

    struct Response final {
        std::mutex mutex;
        std::condition_variable condition;
        bool done = false;
        std::string value;
    };

    struct Request final {
        RequestType type = RequestType::Status;
        std::string text;
        std::shared_ptr<Response> response;
        std::shared_ptr<UpdateControl> update_control;
        SteadyClock::time_point update_started{};
        std::shared_ptr<SampleAssetStore> catalog;
    };

    struct Program final {
        // Keep the catalog alive until QuickJS, pending jobs, and event staging
        // for this immutable program have all been retired.
        std::shared_ptr<SampleAssetStore> sample_assets;
        std::unique_ptr<QuickJsSession> js;
        std::uint64_t request_id = 0;
    };


    struct RetainedRuntime final {
        std::unique_ptr<Program> program;
        std::string source;
        double cps = kDefaultCps;
        std::int64_t anchor_frame = 0;
        double anchor_cycle = 0.0;
        std::int64_t scheduled_until_frame = 0;
    };

    struct CandidateRequest final {
        std::string source;
        const std::string* bundle = nullptr;
        SchedulerState evaluation_state;
        std::shared_ptr<UpdateControl> update_control;
        std::shared_ptr<SampleAssetStore> sample_assets;
        UpdateTiming timing;
        std::uint64_t generation = 0;
        std::uint64_t pause_epoch = 0;
        std::int64_t anchor_frame = 0;
        double anchor_cycle = 0.0;
        double active_cps = kDefaultCps;
        bool started_playing = false;
        std::uint64_t request_id = 0;
    };

    struct CandidateResult final {
        std::unique_ptr<Program> program;
        std::shared_ptr<SampleAssetStore> sample_assets;
        std::string source;
        std::array<ScheduledEvent, kEventQueueCapacity> events{};
        std::size_t event_count = 0;
        std::shared_ptr<UpdateControl> update_control;
        UpdateTiming timing;
        std::uint64_t generation = 0;
        std::uint64_t next_dispatch_order = 0;
        std::int64_t query_anchor_frame = 0;
        double query_anchor_cycle = 0.0;
        double cps = kDefaultCps;
        double query_begin = 0.0;
        double query_end = 0.0;
        std::uint64_t pause_epoch = 0;
        std::string error;
        bool ok = false;
        bool started_playing = false;
        std::uint64_t request_id = 0;
    };

    struct PendingSampleEvent final {
        CycleEvent event;
        std::shared_ptr<SampleAssetStore> sample_assets;
        SamplePrepareTicket ticket;
        std::uint64_t dispatch_order_base = 0;
        std::uint64_t generation = 0;
        double query_begin = 0.0;
        double query_end = 0.0;
        std::int64_t frame_anchor = 0;
        double cycle_anchor = 0.0;
        std::int64_t latest_start_frame = 0;
        bool allow_late_start = false;
    };

    struct CandidateSampleEvent final {
        PendingSampleEvent pending;
        SamplePrepareCompletion completion;
        bool ready = false;
    };

    enum class ScheduleResult : std::uint8_t {
        Ready,
        CapacityLimited,
        Failed,
    };
    // Worker queries enter QuickJS; keep their bounded scratch off the worker stack.
    QueryBatch worker_batch{};
    std::array<ScheduledEvent, kMaxEventsPerQuery> worker_converted{};
    std::array<PendingSampleEvent, kEventQueueCapacity> pending_sample_events{};
    std::size_t pending_sample_event_count = 0;
    SpscEventQueue<ScheduledEvent, kEventQueueCapacity> events;
    std::array<ScheduledEvent, kEventQueueCapacity> staged_events{};
    std::size_t staged_event_count = 0;
    std::uint64_t staged_generation = 0;
    AudioState audio_state;
    AudioRenderer renderer;
    std::shared_ptr<SampleAssetStore> sample_assets;
    std::vector<std::shared_ptr<SampleAssetStore>> retired_sample_assets;

    std::mutex request_mutex;
    std::condition_variable request_condition;
    std::deque<Request> requests;
    bool accepting_requests = true;
    std::thread worker;

    std::mutex candidate_mutex;
    std::condition_variable candidate_condition;
    std::unique_ptr<CandidateRequest> candidate_request;
    std::unique_ptr<CandidateResult> candidate_result;
    std::unique_ptr<CandidateResult> staged_candidate;
    bool stopping_candidate = false;
    std::thread candidate_worker;
    std::shared_ptr<Response> pending_update_response;
    std::shared_ptr<UpdateControl> pending_update_control;

    std::string bundle;
    std::unique_ptr<Program> program;
    std::unique_ptr<RetainedRuntime> predecessor;
    std::string active_source;
    std::string last_error;
    bool paused_due_error = false;
    bool fatal_error = false;
    double cps = kDefaultCps;
    std::int64_t anchor_frame = 0;
    double anchor_cycle = 0.0;
    std::int64_t scheduled_until_frame = 0;
    double query_until_cycle = 0.0;
    std::int64_t query_until_frame = 0;
    std::uint64_t next_dispatch_order = 0;
    std::uint64_t next_candidate_request_id = 1;
    std::atomic<std::uint64_t> pause_epoch{0};
    void* android_audio = nullptr;

    explicit Impl(std::shared_ptr<SampleAssetStore> sample_assets_value)
        : renderer(audio_state, events), sample_assets(std::move(sample_assets_value)) {
        candidate_worker = std::thread(&Impl::candidate_loop, this);
        worker = std::thread(&Impl::worker_loop, this);
    }

    ~Impl() {
        stop();
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(request_mutex);
            if (!accepting_requests) {
                if (worker.joinable()) {
                    request_condition.notify_all();
                }
            } else {
                accepting_requests = false;
                requests.push_back(Request{RequestType::Stop, {}, nullptr});
                request_condition.notify_all();
            }
        }
        if (worker.joinable()) {
            worker.join();
        }
        renderer.reset_after_callback_stop();
        if (pending_update_response != nullptr) {
            if (pending_update_control != nullptr) {
                pending_update_control->state.store(UpdateState::Cancelled, std::memory_order_release);
            }
            finish(pending_update_response, "{\"ok\":false,\"error\":\"engine stopped\"}");
            pending_update_response.reset();
            pending_update_control.reset();
        }
        if (program != nullptr) {
            program->js->handoff_to_current_thread();
            program.reset();
        }
        if (predecessor != nullptr && predecessor->program != nullptr) {
            predecessor->program->js->handoff_to_current_thread();
            predecessor.reset();
        }
        std::unique_ptr<CandidateResult> abandoned_staged_candidate = std::move(staged_candidate);
        if (abandoned_staged_candidate != nullptr && abandoned_staged_candidate->program != nullptr) {
            abandoned_staged_candidate->program->js->handoff_to_current_thread();
        }
        abandoned_staged_candidate.reset();
        {
            std::lock_guard<std::mutex> lock(candidate_mutex);
            stopping_candidate = true;
        }
        candidate_condition.notify_all();
        if (candidate_worker.joinable()) {
            candidate_worker.join();
        }
    }

    std::string submit(
        RequestType type,
        std::string text = {},
        std::shared_ptr<UpdateControl> update_control = nullptr,
        SteadyClock::time_point update_started = {},
        std::shared_ptr<SampleAssetStore> catalog = nullptr) {
        auto response = std::make_shared<Response>();
        {
            std::lock_guard<std::mutex> lock(request_mutex);
            if (!accepting_requests) {
                const std::string result = type == RequestType::Status
                                                ? "{\"playing\":false,\"cycle\":0,\"error\":\"engine is stopped\"}"
                                                : "engine is stopped";
                if (update_control != nullptr) {
                    update_control->state.store(UpdateState::Rejected, std::memory_order_release);
                }
                return result;
            }
            requests.push_back(Request{
                type,
                std::move(text),
                response,
                std::move(update_control),
                update_started,
                std::move(catalog),
            });
        }
        request_condition.notify_one();

        std::unique_lock<std::mutex> lock(response->mutex);
        response->condition.wait(lock, [&response] { return response->done; });
        return response->value;
    }

    void finish(const std::shared_ptr<Response>& response, std::string value) {
        if (response == nullptr) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(response->mutex);
            response->value = std::move(value);
            response->done = true;
        }
        response->condition.notify_one();
    }

    double current_cycle() const noexcept {
        const std::int64_t frame = audio_state.rendered_frames.load(std::memory_order_acquire);
        const double elapsed_frames = static_cast<double>(frame - anchor_frame);
        return anchor_cycle + elapsed_frames * cps / static_cast<double>(kAudioSampleRate);
    }

    static std::int64_t cycle_to_frame(
        double cycle,
        double rate,
        std::int64_t frame_anchor,
        double cycle_anchor,
        std::string& error) {
        if (!std::isfinite(cycle) || !std::isfinite(rate) || rate <= 0.0 || !std::isfinite(cycle_anchor)) {
            error = "event cycle cannot be converted to an audio frame";
            return 0;
        }
        const long double frame = static_cast<long double>(frame_anchor) +
                                  (static_cast<long double>(cycle) - static_cast<long double>(cycle_anchor)) *
                                      static_cast<long double>(kAudioSampleRate) /
                                      static_cast<long double>(rate);
        if (frame < static_cast<long double>(std::numeric_limits<std::int64_t>::min() + 1) ||
            frame > static_cast<long double>(std::numeric_limits<std::int64_t>::max() - 1)) {
            error = "event cycle is outside the native frame range";
            return 0;
        }
        return static_cast<std::int64_t>(std::llround(frame));
    }

    double cycle_at_frame(std::int64_t frame) const noexcept {
        const double elapsed_frames = static_cast<double>(frame - anchor_frame);
        return anchor_cycle + elapsed_frames * cps / static_cast<double>(kAudioSampleRate);
    }

    static bool convert_batch(
        const QueryBatch& batch,
        double rate,
        std::uint64_t generation,
        std::uint64_t dispatch_order_base,
        std::int64_t now_frame,
        std::int64_t frame_anchor,
        double cycle_anchor,
        double query_begin,
        double query_end,
        std::array<ScheduledEvent, kMaxEventsPerQuery>& converted,
        std::size_t& converted_count,
        std::string& error) {
        converted_count = 0;
        if (batch.count > std::numeric_limits<std::uint64_t>::max() - dispatch_order_base) {
            error = "native trigger dispatch order exhausted for generation";
            return false;
        }
        for (std::size_t i = 0; i < batch.count; ++i) {
            const CycleEvent& event = batch.events[i];
            if (event.begin < query_begin - 1e-9 || event.begin > query_end + 1e-9) {
                error = "query returned an event outside its requested cycle window";
                return false;
            }
            ScheduledEvent scheduled;
            scheduled.generation = generation;
            scheduled.dispatch_order = dispatch_order_base + event.query_order;
            scheduled.begin_frame = cycle_to_frame(event.begin, rate, frame_anchor, cycle_anchor, error);
            if (!error.empty()) {
                return false;
            }
            const std::int64_t event_end_frame =
                cycle_to_frame(event.end, rate, frame_anchor, cycle_anchor, error);
            if (!error.empty()) {
                return false;
            }
            if (event_end_frame <= scheduled.begin_frame ||
                event_end_frame <= now_frame - kAudioSampleRate) {
                error = "query returned an event with an invalid native duration";
                return false;
            }
            scheduled.end_frame = event_end_frame;
            scheduled.sample_slot = event.sample_slot;
            scheduled.sample = event.sample;
            if (event.sample != nullptr) {
                scheduled.sample_allow_late_publication = event.sample_allow_late_start;
                const long double sample_seconds =
                    static_cast<long double>(event.sample->frame_count) / static_cast<long double>(kAudioSampleRate);
                const long double sample_playback_rate = static_cast<long double>(event.playback_rate) *
                    (event.sample_unit == SampleUnit::Cycles ? sample_seconds : 1.0L);
                const long double hold_cycles =
                    static_cast<long double>(event.sample_hold_duration_cycles);
                const long double region_fraction = std::abs(
                    static_cast<long double>(event.sample_end) - static_cast<long double>(event.sample_begin));
                const long double hold_seconds = event.sample_natural_duration
                    ? region_fraction * sample_seconds / sample_playback_rate
                    : hold_cycles / static_cast<long double>(rate);
                const long double hold_frames = hold_seconds * kAudioSampleRate;
                const long double release_frames =
                    static_cast<long double>(event.sample_release_seconds) * kAudioSampleRate;
                const long double nudge_frames =
                    static_cast<long double>(event.sample_nudge_seconds) * kAudioSampleRate;
                const long double stop_frames =
                    static_cast<long double>(scheduled.begin_frame) + hold_frames + release_frames + 480.0L;
                const long double hold_end_frame =
                    static_cast<long double>(scheduled.begin_frame) + hold_frames;
                if (!std::isfinite(nudge_frames)) {
                    error = "query returned a sample outside the native frame range";
                    return false;
                }
                if (std::abs(nudge_frames) >
                    static_cast<long double>(kMaxSampleNudgeFrames)) {
                    error = "sample nudge exceeds the 7-second ordering limit";
                    return false;
                }
                if (event.sample->frame_count == 0 ||
                    !std::isfinite(event.sample_duration_seconds) || event.sample_duration_seconds < 0.0 ||
                    !std::isfinite(event.sample_offset_frames) || event.sample_offset_frames < 0.0 ||
                    !std::isfinite(event.sample_begin) || !std::isfinite(event.sample_end) ||
                    !std::isfinite(event.sample_speed) || !std::isfinite(sample_playback_rate) ||
                    sample_playback_rate <= 0.0L || !std::isfinite(hold_frames) || hold_frames < 0.0L ||
                    !std::isfinite(release_frames) || release_frames < 0.0L ||
                    !std::isfinite(event.sample_attack_seconds) || event.sample_attack_seconds < 0.0 ||
                    !std::isfinite(event.sample_decay_seconds) || event.sample_decay_seconds < 0.0 ||
                    !std::isfinite(event.sample_sustain) ||
                    !std::isfinite(event.sample_cut_group) ||
                    (event.sample_loop &&
                     !(event.sample_loop_begin >= 0.0 &&
                       event.sample_loop_begin < event.sample_loop_end &&
                       event.sample_loop_end <= 1.0)) ||
                    !std::isfinite(stop_frames) || !std::isfinite(hold_end_frame) ||
                    stop_frames > static_cast<long double>(std::numeric_limits<std::int64_t>::max()) ||
                    stop_frames < static_cast<long double>(std::numeric_limits<std::int64_t>::min()) ||
                    hold_end_frame > static_cast<long double>(std::numeric_limits<std::int64_t>::max()) ||
                    hold_end_frame < static_cast<long double>(std::numeric_limits<std::int64_t>::min())) {
                    error = "query returned a sample outside the native frame range";
                    return false;
                }
                const std::int64_t rounded_nudge = static_cast<std::int64_t>(std::llround(nudge_frames));
                if ((rounded_nudge > 0 &&
                     scheduled.begin_frame > std::numeric_limits<std::int64_t>::max() - rounded_nudge) ||
                    (rounded_nudge < 0 &&
                     scheduled.begin_frame < std::numeric_limits<std::int64_t>::min() - rounded_nudge)) {
                    error = "query returned a sample outside the native frame range";
                    return false;
                }
                scheduled.sample_start_frame = scheduled.begin_frame + rounded_nudge;
                scheduled.sample_hold_end_frame = static_cast<std::int64_t>(std::llround(hold_end_frame));
                scheduled.sample_stop_frame = static_cast<std::int64_t>(std::llround(stop_frames));
                long double sample_end_frame = stop_frames;
                if (!event.sample_loop) {
                    sample_end_frame = std::min(
                        sample_end_frame,
                        static_cast<long double>(scheduled.sample_start_frame) +
                            (static_cast<long double>(event.sample->frame_count) -
                             static_cast<long double>(event.sample_offset_frames)) /
                            sample_playback_rate * kAudioSampleRate);
                }
                if (!std::isfinite(sample_end_frame) ||
                    sample_end_frame > static_cast<long double>(std::numeric_limits<std::int64_t>::max()) ||
                    sample_end_frame < static_cast<long double>(std::numeric_limits<std::int64_t>::min())) {
                    error = "query returned a sample outside the native frame range";
                    return false;
                }
                scheduled.end_frame = static_cast<std::int64_t>(std::llround(sample_end_frame));
                scheduled.sample_offset_frames = event.sample_offset_frames *
                    static_cast<double>(event.sample->frame_count);
                scheduled.sample_begin = event.sample_begin;
                scheduled.sample_end = event.sample_end;
                scheduled.sample_speed = event.sample_speed;
                scheduled.sample_unit = event.sample_unit;
                scheduled.playback_rate = static_cast<double>(sample_playback_rate);
                scheduled.sample_reversed = event.sample_reversed;
                scheduled.sample_loop_begin = event.sample_loop_begin;
                scheduled.sample_loop_end = event.sample_loop_end;
                scheduled.sample_attack_frames = event.sample_attack_seconds * kAudioSampleRate;
                scheduled.sample_decay_frames = event.sample_decay_seconds * kAudioSampleRate;
                scheduled.sample_sustain = event.sample_sustain;
                scheduled.sample_release_frames = static_cast<double>(release_frames);
                scheduled.sample_cut_group = event.sample_cut_group;
                scheduled.sample_loop = event.sample_loop;
                scheduled.sample_has_cut = event.sample_has_cut;
            }
            scheduled.frequency = event.frequency;
            scheduled.gain = event.gain;
            scheduled.waveform = event.waveform;
            if (converted_count >= converted.size()) {
                error = "query batch exceeded native event capacity";
                return false;
            }
            converted[converted_count++] = scheduled;
        }
        for (std::size_t i = 1; i < converted_count; ++i) {
            const ScheduledEvent event = converted[i];
            const std::int64_t start_frame = event_start_frame(event);
            std::size_t position = i;
            while (position > 0 && event_start_frame(converted[position - 1]) > start_frame) {
                converted[position] = converted[position - 1];
                --position;
            }
            converted[position] = event;
        }
        mark_deferred_cut_fades(
            converted.data(), converted_count, converted.data(), converted_count);
        return true;
    }

    bool push_events(
        SampleAssetStore& assets,
        ScheduledEvent* converted,
        std::size_t converted_count,
        std::string& error) {
        if (events.free_slots_approx() < converted_count) {
            error = "native event queue is full; playback paused instead of dropping events";
            audio_state.queue_overflows.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        std::array<bool, kEventQueueCapacity> acquired{};
        for (std::size_t i = 0; i < converted_count; ++i) {
            if (converted[i].sample == nullptr || converted[i].sample_pinned) {
                continue;
            }
            if (converted[i].sample_slot == nullptr ||
                !assets.pin(converted[i].sample_slot, converted[i].sample)) {
                for (std::size_t prior = 0; prior < i; ++prior) {
                    if (acquired[prior]) {
                        SampleAssetStore::release_pin(converted[prior].sample_slot);
                        converted[prior].sample_pinned = false;
                    }
                }
                error = "could not retain prepared sample for queue publication";
                return false;
            }
            acquired[i] = true;
            converted[i].sample_pinned = true;
        }
        const std::int64_t publication_frame =
            audio_state.rendered_frames.load(std::memory_order_acquire);
        for (std::size_t i = 0; i < converted_count; ++i) {
            ScheduledEvent published = converted[i];
            published.publication_frame = publication_frame;
            published.sample_pinned = published.sample_slot != nullptr && published.sample != nullptr;
            if (!events.push(published)) {
                for (std::size_t pending = i; pending < converted_count; ++pending) {
                    if (acquired[pending]) {
                        SampleAssetStore::release_pin(converted[pending].sample_slot);
                        converted[pending].sample_pinned = false;
                    }
                }
                error = "native event queue overflow; playback paused instead of dropping events";
                audio_state.queue_overflows.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            converted[i].sample_pinned = false;
        }
        return true;
    }
    static std::int64_t event_start_frame(const ScheduledEvent& event) noexcept {
        return event.sample != nullptr ? event.sample_start_frame : event.begin_frame;
    }
    static bool event_before(const ScheduledEvent& left, const ScheduledEvent& right) noexcept {
        const std::int64_t left_frame = event_start_frame(left);
        const std::int64_t right_frame = event_start_frame(right);
        return left_frame < right_frame ||
               (left_frame == right_frame && left.dispatch_order < right.dispatch_order);
    }
    static bool dispatch_before(const ScheduledEvent& left, const ScheduledEvent& right) noexcept {
        return left.generation == right.generation &&
               left.dispatch_order < right.dispatch_order;
    }

    static void mark_deferred_cut_fades(
        ScheduledEvent* events,
        std::size_t count,
        const ScheduledEvent* current_events,
        std::size_t current_count) noexcept {
        for (std::size_t i = 0; i < count; ++i) {
            events[i].sample_cut_fading = false;
            events[i].sample_cut_fade_start_frame = 0;
            events[i].sample_cut_fade_end_frame = 0;
            events[i].sample_cut_predecessor_deferred = false;
        }
        for (std::size_t i = 0; i < current_count; ++i) {
            const ScheduledEvent& current = current_events[i];
            if (current.sample == nullptr || !current.sample_has_cut) {
                continue;
            }
            std::size_t current_position = count;
            std::size_t predecessor = count;
            for (std::size_t candidate = 0; candidate < count; ++candidate) {
                const ScheduledEvent& event = events[candidate];
                if (event.generation == current.generation &&
                    event.dispatch_order == current.dispatch_order) {
                    current_position = candidate;
                }
                if (event.sample == nullptr || !event.sample_has_cut ||
                    event.sample_cut_group != current.sample_cut_group ||
                    !dispatch_before(event, current)) {
                    continue;
                }
                if (predecessor == count || dispatch_before(events[predecessor], event)) {
                    predecessor = candidate;
                }
            }
            if (predecessor != count && current_position != count &&
                event_start_frame(events[predecessor]) >= event_start_frame(events[current_position])) {
                ScheduledEvent& prior = events[predecessor];
                prior.sample_cut_fading = true;
                prior.sample_cut_fade_start_frame = current.sample_start_frame;
                prior.sample_cut_fade_end_frame =
                    current.sample_start_frame >
                            std::numeric_limits<std::int64_t>::max() - kSampleCutFadeFrames
                    ? std::numeric_limits<std::int64_t>::max()
                    : current.sample_start_frame + kSampleCutFadeFrames;
                for (std::size_t candidate = 0; candidate < count; ++candidate) {
                    ScheduledEvent& event = events[candidate];
                    if (event.generation == current.generation &&
                        event.dispatch_order == current.dispatch_order) {
                        event.sample_cut_predecessor_deferred = true;
                    }
                }
            }
        }
    }


    void clear_staged_events() noexcept {
        for (std::size_t i = 0; i < staged_event_count; ++i) {
            if (staged_events[i].sample_pinned) {
                SampleAssetStore::release_pin(staged_events[i].sample_slot);
                staged_events[i].sample_pinned = false;
            }
        }
        staged_event_count = 0;
        staged_generation = 0;
    }

    void clear_pending_sample_events() noexcept {
        for (std::size_t i = 0; i < pending_sample_event_count; ++i) {
            if (pending_sample_events[i].sample_assets != nullptr) {
                pending_sample_events[i].sample_assets->cancel_prepare(pending_sample_events[i].ticket);
            }
            pending_sample_events[i] = PendingSampleEvent{};
        }
        pending_sample_event_count = 0;
    }

    static void release_candidate_event_pins(CandidateResult& result) noexcept {
        for (std::size_t i = 0; i < result.event_count; ++i) {
            if (result.events[i].sample_pinned) {
                SampleAssetStore::release_pin(result.events[i].sample_slot);
                result.events[i].sample_pinned = false;
            }
        }
    }

    bool stage_events(
        SampleAssetStore& assets,
        const std::array<ScheduledEvent, kMaxEventsPerQuery>& converted,
        std::size_t converted_count,
        std::uint64_t generation,
        std::string& error) {
        if (converted_count > staged_events.size() - staged_event_count) {
            error = "native event staging is full; waiting for scheduled events to be consumed";
            return false;
        }
        if (staged_event_count != 0 && staged_generation != generation) {
            error = "native event staging contains a stale generation";
            return false;
        }
        std::array<bool, kMaxEventsPerQuery> acquired{};
        for (std::size_t i = 0; i < converted_count; ++i) {
            if (converted[i].sample == nullptr) {
                continue;
            }
            if (converted[i].sample_slot == nullptr ||
                !assets.pin(converted[i].sample_slot, converted[i].sample)) {
                for (std::size_t prior = 0; prior < i; ++prior) {
                    if (acquired[prior]) {
                        SampleAssetStore::release_pin(converted[prior].sample_slot);
                    }
                }
                error = "could not retain prepared sample for its queued event";
                return false;
            }
            acquired[i] = true;
        }
        std::array<ScheduledEvent, kMaxEventsPerQuery> incoming_events{};
        std::copy_n(converted.begin(), converted_count, incoming_events.begin());
        for (std::size_t i = 0; i < converted_count; ++i) {
            incoming_events[i].sample_pinned = acquired[i];
        }
        std::size_t existing = staged_event_count;
        std::size_t incoming = converted_count;
        std::size_t output = existing + incoming;
        while (existing > 0 && incoming > 0) {
            if (event_before(incoming_events[incoming - 1], staged_events[existing - 1])) {
                --output;
                --existing;
                staged_events[output] = staged_events[existing];
            } else {
                --output;
                --incoming;
                staged_events[output] = incoming_events[incoming];
            }
        }
        while (existing > 0) {
            --output;
            --existing;
            staged_events[output] = staged_events[existing];
        }
        while (incoming > 0) {
            --output;
            --incoming;
            staged_events[output] = incoming_events[incoming];
        }
        staged_event_count += converted_count;
        staged_generation = staged_event_count == 0 ? 0 : generation;
        mark_deferred_cut_fades(
            staged_events.data(), staged_event_count, staged_events.data(), staged_event_count);
        return true;
    }

    std::size_t safe_staged_count(std::int64_t safe_before_frame) const noexcept {
        std::size_t count = 0;
        while (count < staged_event_count &&
               event_start_frame(staged_events[count]) < safe_before_frame) {
            ++count;
        }
        return count;
    }

    bool publish_staged_events(
        std::uint64_t generation,
        std::int64_t safe_before_frame,
        std::size_t reserved_slots,
        std::string& error) {
        if (staged_event_count == 0) {
            return true;
        }
        if (staged_generation != generation) {
            error = "native event staging contains a stale generation";
            return false;
        }
        const std::size_t safe_count = safe_staged_count(safe_before_frame);
        const std::size_t free_slots = events.free_slots_approx();
        const std::size_t writable_slots = free_slots > reserved_slots ? free_slots - reserved_slots : 0;
        const std::size_t publish_count = std::min(safe_count, writable_slots);
        const std::int64_t publication_frame =
            audio_state.rendered_frames.load(std::memory_order_acquire);
        std::size_t published_count = 0;
        for (std::size_t i = 0; i < publish_count; ++i) {
            ScheduledEvent published = staged_events[i];
            published.publication_frame = publication_frame;
            if (!events.push(published)) {
                published_count = i;
                error = "native event queue overflow; playback paused instead of dropping events";
                audio_state.queue_overflows.fetch_add(1, std::memory_order_relaxed);
                for (std::size_t moved = 0; moved < published_count; ++moved) {
                    staged_events[moved].sample_pinned = false;
                }
                for (std::size_t remaining = published_count; remaining < staged_event_count; ++remaining) {
                    staged_events[remaining - published_count] = staged_events[remaining];
                }
                staged_event_count -= published_count;
                if (staged_event_count == 0) staged_generation = 0;
                return false;
            }
            ++published_count;
        }
        for (std::size_t moved = 0; moved < published_count; ++moved) {
            staged_events[moved].sample_pinned = false;
        }
        for (std::size_t i = publish_count; i < staged_event_count; ++i) {
            staged_events[i - publish_count] = staged_events[i];
        }
        staged_event_count -= publish_count;
        if (staged_event_count == 0) {
            staged_generation = 0;
        }
        return publish_count == safe_count;
    }

    bool pending_scope_matches(
        const SamplePrepareScope& actual,
        const SamplePrepareScope& expected) const noexcept {
        return actual.request_id == expected.request_id && actual.generation == expected.generation &&
               actual.catalog_version == expected.catalog_version && actual.pause_epoch == expected.pause_epoch;
    }

    bool poll_pending_sample_events(
        std::uint64_t generation,
        std::string& error) {
        const std::int64_t now_frame = audio_state.rendered_frames.load(std::memory_order_acquire);
        std::size_t index = 0;
        while (index < pending_sample_event_count) {
            PendingSampleEvent& pending = pending_sample_events[index];
            const SamplePrepareScope expected = pending.ticket.scope;
            if (pending.generation != generation || expected.generation != generation) {
                if (pending.sample_assets != nullptr) {
                    pending.sample_assets->cancel_prepare(pending.ticket);
                }
                pending_sample_events[index] = pending_sample_events[--pending_sample_event_count];
                pending_sample_events[pending_sample_event_count] = PendingSampleEvent{};
                continue;
            }
            SamplePrepareCompletion completion;
            if (pending.sample_assets == nullptr ||
                !pending.sample_assets->take_prepare(pending.ticket, completion)) {
                if (!pending.allow_late_start && now_frame >= pending.latest_start_frame) {
                    error = "sample preparation missed its safe onset for " +
                            pending.event.sample_entry->logical_path;
                    clear_pending_sample_events();
                    return false;
                }
                ++index;
                continue;
            }
            if (completion.job_id != pending.ticket.job_id ||
                !pending_scope_matches(completion.scope, expected)) {
                error = "stale sample preparation completion did not match its pending event";
                clear_pending_sample_events();
                return false;
            }
            if (completion.result.sample == nullptr || completion.result.slot.get() != pending.event.sample_slot) {
                error = "could not prepare later sample event " + pending.event.sample_entry->logical_path +
                        ": " + completion.result.error;
                clear_pending_sample_events();
                return false;
            }

            QueryBatch prepared_batch;
            prepared_batch.count = 1;
            prepared_batch.events[0] = pending.event;
            prepared_batch.events[0].sample = completion.result.sample.get();
            prepared_batch.events[0].sample_allow_late_start = pending.allow_late_start;
            prepared_batch.events[0].sample_duration_seconds =
                static_cast<double>(completion.result.sample->frame_count) / static_cast<double>(kAudioSampleRate);
            std::array<ScheduledEvent, kMaxEventsPerQuery> converted{};
            std::size_t converted_count = 0;
            if (!convert_batch(
                    prepared_batch,
                    cps,
                    generation,
                    pending.dispatch_order_base,
                    now_frame,
                    pending.frame_anchor,
                    pending.cycle_anchor,
                    pending.query_begin,
                    pending.query_end,
                    converted,
                    converted_count,
                    error) ||
                converted_count != 1 ||
                !stage_events(*pending.sample_assets, converted, converted_count, generation, error)) {
                if (error.empty()) {
                    error = "later sample event could not be staged";
                }
                clear_pending_sample_events();
                return false;
            }
            pending_sample_events[index] = pending_sample_events[--pending_sample_event_count];
            pending_sample_events[pending_sample_event_count] = PendingSampleEvent{};
        }
        if (program != nullptr && program->sample_assets != nullptr) {
            program->sample_assets->reclaim_idle();
        }
        return true;
    }

    bool queue_pending_sample_event(
        const std::shared_ptr<SampleAssetStore>& assets,
        const CycleEvent& event,
        std::uint64_t dispatch_order_base,
        std::uint64_t generation,
        std::uint64_t scheduling_pause_epoch,
        double query_begin,
        double query_end,
        std::int64_t frame_anchor,
        double cycle_anchor,
        std::string& error) {
        if (event.sample_entry == nullptr || event.sample_slot == nullptr) {
            error = "sample event is missing its frozen local asset identity";
            return false;
        }
        if (pending_sample_event_count == pending_sample_events.size()) {
            error = "pending sample event capacity reached (4096 events)";
            return false;
        }
        std::int64_t onset_frame = cycle_to_frame(event.begin, cps, frame_anchor, cycle_anchor, error);
        if (!error.empty()) {
            return false;
        }
        const long double nudge_frames = static_cast<long double>(event.sample_nudge_seconds) * kAudioSampleRate;
        if (!std::isfinite(nudge_frames) || std::abs(nudge_frames) > static_cast<long double>(kMaxSampleNudgeFrames)) {
            error = "sample nudge exceeds the 7-second ordering limit";
            return false;
        }
        const std::int64_t rounded_nudge = static_cast<std::int64_t>(std::llround(nudge_frames));
        if ((rounded_nudge > 0 && onset_frame > std::numeric_limits<std::int64_t>::max() - rounded_nudge) ||
            (rounded_nudge < 0 && onset_frame < std::numeric_limits<std::int64_t>::min() - rounded_nudge)) {
            error = "sample onset is outside the native frame range";
            return false;
        }
        onset_frame += rounded_nudge;

        SamplePrepareScope scope{
            program->request_id == 0 ? generation : program->request_id,
            generation,
            assets->catalog_version(),
            scheduling_pause_epoch,
        };
        SamplePrepareTicket ticket;
        while (!assets->submit_prepare(*event.sample_entry, scope, ticket, error)) {
            if (error.find("capacity is full") == std::string::npos) {
                return false;
            }
            if (pause_epoch.load(std::memory_order_acquire) != scheduling_pause_epoch) {
                error = "sample preparation cancelled by Pause or audio-focus loss";
                return false;
            }
            if (!poll_pending_sample_events(generation, error)) {
                return false;
            }
            if (pending_sample_event_count != 0) {
                const PendingSampleEvent& first = pending_sample_events[0];
                if (first.sample_assets != nullptr) {
                    first.sample_assets->wait_prepare(first.ticket, std::chrono::milliseconds(5));
                }
            } else {
                error = "sample preparation service capacity is occupied by another bounded request";
                return false;
            }
            error.clear();
        }
        PendingSampleEvent pending;
        pending.event = event;
        pending.sample_assets = assets;
        pending.ticket = std::move(ticket);
        pending.dispatch_order_base = dispatch_order_base;
        pending.generation = generation;
        pending.query_begin = query_begin;
        pending.query_end = query_end;
        pending.frame_anchor = frame_anchor;
        pending.cycle_anchor = cycle_anchor;
        pending.latest_start_frame = onset_frame;
        pending.allow_late_start = onset_frame <=
            audio_state.rendered_frames.load(std::memory_order_acquire);
        pending_sample_events[pending_sample_event_count++] = std::move(pending);
        return true;
    }

    std::uint64_t next_generation(std::string& error) const {
        const std::uint64_t current = audio_state.generation.load(std::memory_order_acquire);
        if (current == std::numeric_limits<std::uint64_t>::max()) {
            error = "native generation counter exhausted";
            return 0;
        }
        return current + 1;
    }

    void fatal_playback_failure(const std::string& error, std::uint64_t generation = 0) {
        if (generation != 0) {
            // The caller reserved this generation with next_generation().
            // Publish it even when no predecessor can be recovered so stale
            // queued events cannot become audible after the fatal stop.
            audio_state.generation.store(generation, std::memory_order_release);
        }
        last_error = "fatal playback failure: " + error;
        fatal_error = true;
        paused_due_error = true;
        audio_state.playing.store(false, std::memory_order_release);
        program.reset();
        predecessor.reset();
        clear_pending_sample_events();
        clear_staged_events();
    }

    ScheduleResult recover_after_failure(
        const std::string& failure,
        bool starting,
        std::uint64_t recovery_pause_epoch) {
        clear_pending_sample_events();
        const bool should_play = audio_state.playing.load(std::memory_order_acquire) || starting;
        const std::int64_t now_frame = audio_state.rendered_frames.load(std::memory_order_acquire);
        const std::int64_t headroom_frames = std::max<std::int64_t>(0, scheduled_until_frame - now_frame);
        const std::int64_t required_headroom = static_cast<std::int64_t>(std::ceil(
            kRecoveryWorkBudgetSeconds * static_cast<double>(kAudioSampleRate)));

        std::string generation_error;
        const std::uint64_t recovery_generation = next_generation(generation_error);
        if (!generation_error.empty()) {
            fatal_playback_failure(generation_error + "; failed query: " + failure);
            return ScheduleResult::Failed;
        }

        if (predecessor == nullptr || predecessor->program == nullptr) {
            fatal_playback_failure(
                "no healthy predecessor is retained; failed query: " + failure,
                recovery_generation);
            return ScheduleResult::Failed;
        }
        const std::shared_ptr<SampleAssetStore> recovery_assets = predecessor->program->sample_assets;
        if (headroom_frames < required_headroom) {
            fatal_playback_failure(
                "recovery headroom expired (" +
                json_number(static_cast<double>(headroom_frames) * 1000.0 /
                            static_cast<double>(kAudioSampleRate)) +
                " ms available); failed query: " + failure,
                recovery_generation);
            return ScheduleResult::Failed;
        }

        const double phase_cycle = cycle_at_frame(now_frame);
        bool resume = should_play &&
                      pause_epoch.load(std::memory_order_acquire) == recovery_pause_epoch;
        const SchedulerState recovery_state{
            phase_cycle,
            predecessor->cps,
            resume,
            recovery_generation,
        };
        const double query_end = phase_cycle + kLookaheadCycles;
        std::string recovery_error;
        if (!predecessor->program->js->query(
                recovery_state,
                phase_cycle,
                query_end,
                worker_batch,
                recovery_error)) {
            fatal_playback_failure(
                "current and predecessor programs failed; predecessor query rejected: " + recovery_error +
                "; failed query: " + failure,
                recovery_generation);
            return ScheduleResult::Failed;
        }

        if (resume) {
            struct RecoverySampleCleanup final {
                SampleAssetStore* store;
                std::vector<SamplePrepareTicket>* tickets;
                ~RecoverySampleCleanup() {
                    for (const SamplePrepareTicket& ticket : *tickets) {
                        store->cancel_prepare(ticket);
                    }
                }
            };
            std::vector<SamplePrepareTicket> recovery_tickets;
            std::vector<SamplePrepareCompletion> recovery_completions;
            try {
                recovery_tickets.reserve(worker_batch.count);
                recovery_completions.reserve(worker_batch.count);
            } catch (const std::bad_alloc&) {
                fatal_playback_failure(
                    "current and predecessor programs failed; recovery sample preparation exceeded available memory; failed query: " +
                    failure,
                    recovery_generation);
                return ScheduleResult::Failed;
            }
            RecoverySampleCleanup recovery_sample_cleanup{recovery_assets.get(), &recovery_tickets};
            const auto recovery_deadline = SteadyClock::now() +
                std::chrono::duration<double>(kRecoveryWorkBudgetSeconds);
            const SamplePrepareScope recovery_scope{
                predecessor->program->request_id == 0
                    ? recovery_generation
                    : predecessor->program->request_id,
                recovery_generation,
                recovery_assets->catalog_version(),
                recovery_pause_epoch,
            };
            for (std::size_t i = 0; i < worker_batch.count; ++i) {
                CycleEvent& event = worker_batch.events[i];
                if (event.sample_entry == nullptr) {
                    continue;
                }
                if (event.sample_slot == nullptr || event.sample_entry->slot.get() != event.sample_slot) {
                    recovery_error = "predecessor sample event has no stable local sample slot";
                    break;
                }

                std::string onset_error;
                std::int64_t onset_frame = cycle_to_frame(
                    event.begin,
                    predecessor->cps,
                    now_frame,
                    phase_cycle,
                    onset_error);
                const long double nudge_frames =
                    static_cast<long double>(event.sample_nudge_seconds) * kAudioSampleRate;
                if (!onset_error.empty() || !std::isfinite(nudge_frames) ||
                    std::abs(nudge_frames) > static_cast<long double>(kMaxSampleNudgeFrames)) {
                    recovery_error = onset_error.empty()
                        ? "predecessor sample onset exceeds the native ordering range"
                        : onset_error;
                    break;
                }
                const std::int64_t rounded_nudge = static_cast<std::int64_t>(std::llround(nudge_frames));
                if ((rounded_nudge > 0 && onset_frame > std::numeric_limits<std::int64_t>::max() - rounded_nudge) ||
                    (rounded_nudge < 0 && onset_frame < std::numeric_limits<std::int64_t>::min() - rounded_nudge)) {
                    recovery_error = "predecessor sample onset is outside the native frame range";
                    break;
                }
                onset_frame += rounded_nudge;
                event.sample_allow_late_start = onset_frame <= now_frame;

                SamplePrepareTicket ticket;
                std::string submit_error;
                for (;;) {
                    if (pause_epoch.load(std::memory_order_acquire) != recovery_pause_epoch) {
                        resume = false;
                        break;
                    }
                    if (recovery_assets->submit_prepare(
                            *event.sample_entry, recovery_scope, ticket, submit_error)) {
                        break;
                    }
                    if (submit_error.find("capacity is full") == std::string::npos) {
                        recovery_error = "predecessor sample request rejected: " + submit_error;
                        break;
                    }
                    if (SteadyClock::now() >= recovery_deadline) {
                        recovery_error = "predecessor sample preparation capacity exceeded the recovery budget";
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    submit_error.clear();
                }
                if (!resume || !recovery_error.empty()) {
                    break;
                }
                recovery_tickets.push_back(ticket);

                bool completed = false;
                while (!completed) {
                    if (pause_epoch.load(std::memory_order_acquire) != recovery_pause_epoch) {
                        recovery_assets->cancel_prepare(ticket);
                        resume = false;
                        break;
                    }
                    const auto remaining = recovery_deadline - SteadyClock::now();
                    if (remaining <= SteadyClock::duration::zero()) {
                        recovery_error = "predecessor sample preparation exceeded the recovery budget";
                        break;
                    }
                    const auto wait = std::min(
                        std::chrono::duration_cast<std::chrono::milliseconds>(remaining),
                        std::chrono::milliseconds(5));
                    completed = recovery_assets->wait_prepare(ticket, wait);
                }
                if (!resume || !recovery_error.empty()) {
                    break;
                }

                SamplePrepareCompletion completion;
                if (!recovery_assets->take_prepare(ticket, completion) ||
                    completion.job_id != ticket.job_id ||
                    !pending_scope_matches(completion.scope, ticket.scope)) {
                    recovery_error = "predecessor sample completion did not match its recovery request";
                    break;
                }
                if (completion.result.sample == nullptr ||
                    completion.result.slot.get() != event.sample_slot) {
                    recovery_error = "predecessor sample preparation failed for " +
                        event.sample_entry->logical_path + ": " + completion.result.error;
                    break;
                }
                event.sample = completion.result.sample.get();
                event.sample_duration_seconds = static_cast<double>(event.sample->frame_count) /
                    static_cast<double>(kAudioSampleRate);
                recovery_completions.push_back(std::move(completion));
            }
            if (!resume) {
                worker_batch.count = 0;
            } else if (!recovery_error.empty()) {
                fatal_playback_failure(
                    "current and predecessor programs failed; predecessor sample preparation rejected: " +
                    recovery_error + "; failed query: " + failure,
                    recovery_generation);
                return ScheduleResult::Failed;
            }
        }

        resume = should_play &&
                 pause_epoch.load(std::memory_order_acquire) == recovery_pause_epoch;
        std::size_t converted_count = 0;
        if (!convert_batch(
                worker_batch,
                predecessor->cps,
                recovery_generation,
                0,
                now_frame,
                now_frame,
                phase_cycle,
                phase_cycle,
                query_end,
                worker_converted,
                converted_count,
                recovery_error)) {
            fatal_playback_failure(
                "current and predecessor programs failed; predecessor batch rejected: " + recovery_error +
                "; failed query: " + failure,
                recovery_generation);
            return ScheduleResult::Failed;
        }
        const std::int64_t next_query_until = cycle_to_frame(
            query_end,
            predecessor->cps,
            now_frame,
            phase_cycle,
            recovery_error);
        if (!recovery_error.empty()) {
            fatal_playback_failure(
                "current and predecessor programs failed; predecessor schedule rejected: " + recovery_error +
                "; failed query: " + failure,
                recovery_generation);
            return ScheduleResult::Failed;
        }
        resume = should_play &&
                 pause_epoch.load(std::memory_order_acquire) == recovery_pause_epoch;

        bool recovery_events_published = false;
        clear_staged_events();
        std::int64_t recovered_until = now_frame;
        if (resume) {
            constexpr std::int64_t kActiveLookaheadFrames = static_cast<std::int64_t>(
                kActiveLookaheadSeconds * static_cast<double>(kAudioSampleRate));
            if (now_frame > std::numeric_limits<std::int64_t>::max() - kActiveLookaheadFrames - 1) {
                fatal_playback_failure(
                    "recovery scheduling horizon exceeds the native frame range; failed query: " + failure,
                    recovery_generation);
                return ScheduleResult::Failed;
            }
            const std::int64_t safe_before_frame = std::min(
                next_query_until - kMaxSampleNudgeFrames - (kNudgeOrderingGuardFrames - 1),
                now_frame + kActiveLookaheadFrames + 1);
            if (!stage_events(
                    *predecessor->program->sample_assets,
                    worker_converted,
                    converted_count,
                    recovery_generation,
                    recovery_error)) {
                fatal_playback_failure(
                    "current and predecessor programs failed; predecessor events could not be staged: " +
                    recovery_error + "; failed query: " + failure,
                    recovery_generation);
                return ScheduleResult::Failed;
            }
            const bool fully_published =
                publish_staged_events(recovery_generation, safe_before_frame, 0, recovery_error);
            if (!recovery_error.empty()) {
                fatal_playback_failure(
                    "current and predecessor programs failed; predecessor events could not be published: " +
                    recovery_error + "; failed query: " + failure,
                    recovery_generation);
                return ScheduleResult::Failed;
            }
            recovery_events_published = staged_event_count < converted_count;
            recovered_until = fully_published
                ? safe_before_frame
                : std::min(safe_before_frame, event_start_frame(staged_events[0]));
        }

        // Pause wins before predecessor adoption. Preserve any published event prefix
        // and its ordinals so a later Play can continue the recovery generation.
        if (pause_epoch.load(std::memory_order_acquire) != recovery_pause_epoch) {
            resume = false;
            if (!recovery_events_published) {
                clear_staged_events();
            }
            recovered_until = now_frame;
        }
        const bool recovery_progress_preserved = resume || recovery_events_published;

        std::unique_ptr<Program> failed_program = std::move(program);
        std::unique_ptr<RetainedRuntime> recovered = std::move(predecessor);
        program = std::move(recovered->program);
        active_source = std::move(recovered->source);
        cps = recovered->cps;
        anchor_frame = now_frame;
        anchor_cycle = phase_cycle;
        query_until_cycle = recovery_progress_preserved ? query_end : phase_cycle;
        query_until_frame = recovery_progress_preserved ? next_query_until : now_frame;
        scheduled_until_frame = recovered_until;
        next_dispatch_order =
            recovery_progress_preserved ? static_cast<std::uint64_t>(converted_count) : 0;
        // Queue publication precedes generation publication; the renderer
        // ignores any newer-generation event until this generation is active.
        audio_state.generation.store(recovery_generation, std::memory_order_release);
        fatal_error = false;
        paused_due_error = false;
        last_error = "recovered previous active source after " + failure;
        if (!resume) {
            audio_state.playing.store(false, std::memory_order_release);
        }

        failed_program.reset();
        recovered.reset();

        if (!resume) {
            return ScheduleResult::Ready;
        }

        const ScheduleResult fill_result = schedule_more(false, false);
        if (fill_result == ScheduleResult::Failed) {
            const std::string refill_error = last_error;
            fatal_playback_failure(
                "recovered predecessor failed while refilling: " + refill_error +
                "; failed query: " + failure);
        }
        return fill_result;
    }

    ScheduleResult schedule_more(bool starting = false, bool allow_recovery = true) {
        const bool playing = audio_state.playing.load(std::memory_order_acquire) || starting;
        if (program == nullptr || !playing) {
            return ScheduleResult::Ready;
        }

        const std::uint64_t scheduling_pause_epoch = pause_epoch.load(std::memory_order_acquire);
        const std::int64_t now_frame = audio_state.rendered_frames.load(std::memory_order_acquire);
        constexpr std::int64_t kActiveLookaheadFrames = static_cast<std::int64_t>(
            kActiveLookaheadSeconds * static_cast<double>(kAudioSampleRate));
        const std::int64_t scheduling_span =
            kActiveLookaheadFrames + kMaxSampleNudgeFrames + kNudgeOrderingGuardFrames;
        if (now_frame > std::numeric_limits<std::int64_t>::max() - scheduling_span) {
            last_error = "active scheduling horizon exceeds the native frame range";
            paused_due_error = true;
            audio_state.playing.store(false, std::memory_order_release);
            return ScheduleResult::Failed;
        }

        const std::int64_t horizon_frame = now_frame + kActiveLookaheadFrames;
        const std::int64_t order_horizon_frame = now_frame + scheduling_span;
        const std::size_t reserved_slots = pending_update_response != nullptr ? kMaxEventsPerQuery : 0;
        const std::uint64_t generation = audio_state.generation.load(std::memory_order_acquire);
        if (staged_event_count != 0 && staged_generation != generation) {
            last_error = "native event staging contains a stale generation";
            paused_due_error = true;
            audio_state.playing.store(false, std::memory_order_release);
            return ScheduleResult::Failed;
        }

        std::string pending_error;
        if (!poll_pending_sample_events(generation, pending_error)) {
            const std::string failure = "later sample preparation failed: " + pending_error;
            if (allow_recovery) {
                return recover_after_failure(failure, starting, scheduling_pause_epoch);
            }
            last_error = failure;
            paused_due_error = true;
            audio_state.playing.store(false, std::memory_order_release);
            return ScheduleResult::Failed;
        }

        const auto publish_ready_staged = [&]() -> ScheduleResult {
            const std::int64_t safe_before_frame = std::min(
                query_until_frame - kMaxSampleNudgeFrames - (kNudgeOrderingGuardFrames - 1),
                horizon_frame + 1);
            const std::int64_t earliest_pending_start = [&] {
                std::int64_t earliest = std::numeric_limits<std::int64_t>::max();
                for (std::size_t i = 0; i < pending_sample_event_count; ++i) {
                    if (pending_sample_events[i].generation == generation) {
                        earliest = std::min(earliest, pending_sample_events[i].latest_start_frame);
                    }
                }
                return earliest;
            }();
            const std::int64_t publish_before_frame = std::min(safe_before_frame, earliest_pending_start);
            std::string error;
            if (!publish_staged_events(generation, publish_before_frame, reserved_slots, error)) {
                if (!error.empty()) {
                    last_error = error;
                    paused_due_error = true;
                    audio_state.playing.store(false, std::memory_order_release);
                    return ScheduleResult::Failed;
                }
                return ScheduleResult::CapacityLimited;
            }
            return ScheduleResult::Ready;
        };

        // Sample preparation is asynchronous. A completion can arrive after the
        // active horizon was fully queried, so publish every newly safe staged
        // event even when no further query window is needed.
        const ScheduleResult initial_publish_result = publish_ready_staged();
        if (initial_publish_result != ScheduleResult::Ready) {
            return initial_publish_result;
        }

        while (scheduled_until_frame < horizon_frame) {
            if (pause_epoch.load(std::memory_order_acquire) != scheduling_pause_epoch) {
                clear_pending_sample_events();
                return ScheduleResult::Ready;
            }
            if (!poll_pending_sample_events(generation, pending_error)) {
                const std::string failure = "later sample preparation failed: " + pending_error;
                if (allow_recovery) {
                    return recover_after_failure(failure, starting, scheduling_pause_epoch);
                }
                last_error = failure;
                paused_due_error = true;
                audio_state.playing.store(false, std::memory_order_release);
                return ScheduleResult::Failed;
            }

            const ScheduleResult publish_result = publish_ready_staged();
            if (publish_result != ScheduleResult::Ready) {
                return publish_result;
            }

            if (query_until_frame >= order_horizon_frame) {
                scheduled_until_frame = horizon_frame;
                return ScheduleResult::Ready;
            }
            if (staged_event_count > staged_events.size() - kMaxEventsPerQuery ||
                events.free_slots_approx() < kMaxEventsPerQuery + reserved_slots) {
                return ScheduleResult::CapacityLimited;
            }

            std::string error;
            const double query_begin = query_until_cycle;
            const double query_end =
                std::min(query_begin + kLookaheadCycles, cycle_at_frame(order_horizon_frame));
            const std::int64_t chunk_end_frame =
                cycle_to_frame(query_end, cps, anchor_frame, anchor_cycle, error);
            if (!error.empty() || chunk_end_frame <= query_until_frame) {
                last_error = error.empty() ? "active scheduling chunk did not advance the audio horizon" : error;
                paused_due_error = true;
                audio_state.playing.store(false, std::memory_order_release);
                return ScheduleResult::Failed;
            }

            const SchedulerState query_state{
                cycle_at_frame(now_frame),
                cps,
                true,
                generation,
            };
            if (!program->js->query(query_state, query_begin, query_end, worker_batch, error)) {
                const std::string failure = "query rejected at cycle " + json_number(query_begin) + ": " + error;
                if (allow_recovery) {
                    return recover_after_failure(failure, starting, scheduling_pause_epoch);
                }
                last_error = failure;
                paused_due_error = true;
                audio_state.playing.store(false, std::memory_order_release);
                return ScheduleResult::Failed;
            }
            if (pause_epoch.load(std::memory_order_acquire) != scheduling_pause_epoch) {
                clear_pending_sample_events();
                return ScheduleResult::Ready;
            }

            QueryBatch immediate_batch;
            const std::uint64_t dispatch_order_base = next_dispatch_order;
            bool queued_samples = true;
            for (std::size_t i = 0; i < worker_batch.count; ++i) {
                const CycleEvent& event = worker_batch.events[i];
                if (event.sample_entry != nullptr) {
                    if (!queue_pending_sample_event(
                            program->sample_assets,
                            event,
                            dispatch_order_base,
                            generation,
                            scheduling_pause_epoch,
                            query_begin,
                            query_end,
                            anchor_frame,
                            anchor_cycle,
                            error)) {
                        queued_samples = false;
                        break;
                    }
                } else {
                    immediate_batch.events[immediate_batch.count++] = event;
                }
            }
            if (!queued_samples) {
                const std::string failure = "later sample job rejected at cycle " +
                    json_number(query_begin) + ": " + error;
                if (allow_recovery) {
                    return recover_after_failure(failure, starting, scheduling_pause_epoch);
                }
                last_error = failure;
                paused_due_error = true;
                audio_state.playing.store(false, std::memory_order_release);
                return ScheduleResult::Failed;
            }
            std::size_t converted_count = 0;
            if (immediate_batch.count != 0 &&
                (!convert_batch(
                     immediate_batch,
                     cps,
                     generation,
                     dispatch_order_base,
                     now_frame,
                     anchor_frame,
                     anchor_cycle,
                     query_begin,
                     query_end,
                     worker_converted,
                     converted_count,
                     error) ||
                 !stage_events(*program->sample_assets, worker_converted, converted_count, generation, error))) {
                const std::string failure = "query rejected at cycle " + json_number(query_begin) + ": " + error;
                if (allow_recovery) {
                    return recover_after_failure(failure, starting, scheduling_pause_epoch);
                }
                last_error = failure;
                paused_due_error = true;
                audio_state.playing.store(false, std::memory_order_release);
                return ScheduleResult::Failed;
            }
            next_dispatch_order += static_cast<std::uint64_t>(worker_batch.count);
            query_until_cycle = query_end;
            query_until_frame = chunk_end_frame;
        }
        return ScheduleResult::Ready;
    }

    void reap_retired_sample_assets() noexcept {
        std::size_t index = 0;
        while (index < retired_sample_assets.size()) {
            const std::shared_ptr<SampleAssetStore>& retired = retired_sample_assets[index];
            if (retired != nullptr) {
                retired->reclaim_idle();
            }
            if (retired == nullptr ||
                (retired.use_count() == 1 &&
                 retired->live_slot_pin_count() == 0 &&
                 retired->outstanding_prepare_job_count() == 0)) {
                retired_sample_assets.erase(retired_sample_assets.begin() + index);
                continue;
            }
            ++index;
        }
    }

    std::string process_install_catalog(std::shared_ptr<SampleAssetStore> replacement) {
        if (replacement == nullptr || replacement->catalog_version().empty()) {
            return "sample catalog snapshot is not initialized";
        }
        if (pending_update_response != nullptr) {
            return "catalog install rejected while a candidate Update is in progress";
        }
        if (sample_assets != nullptr) {
            retired_sample_assets.push_back(sample_assets);
        }
        sample_assets = std::move(replacement);
        reap_retired_sample_assets();
        return {};
    }

    std::string status_json() {
        refresh_async_errors();
        const bool playing = audio_state.playing.load(std::memory_order_acquire);
        std::string result = "{\"playing\":" + std::string(playing ? "true" : "false") +
                              ",\"cycle\":" + json_number(current_cycle()) +
                              ",\"generation\":" +
                              std::to_string(audio_state.generation.load(std::memory_order_acquire)) +
                              ",\"activeSource\":" + error_json(active_source) +
                              ",\"voiceOverflows\":" +
                              std::to_string(audio_state.voice_overflows.load(std::memory_order_acquire)) +
                              ",\"fatal\":" + std::string(fatal_error ? "true" : "false") +
                              ",\"error\":" + error_json(last_error) + "}";
        return result;
    }

#if !defined(__ANDROID__)
    std::string host_check_snapshot_json() {
        refresh_async_errors();
        reap_retired_sample_assets();
        const bool playing = audio_state.playing.load(std::memory_order_acquire);
        std::size_t retired_live_pins = 0;
        std::size_t retired_prepare_jobs = 0;
        for (const std::shared_ptr<SampleAssetStore>& retired : retired_sample_assets) {
            if (retired != nullptr) {
                retired_live_pins += retired->live_slot_pin_count();
                retired_prepare_jobs += retired->outstanding_prepare_job_count();
            }
        }
        return "{\"playing\":" + std::string(playing ? "true" : "false") +
               ",\"cycle\":" + json_number(current_cycle()) +
               ",\"renderedFrames\":" +
               std::to_string(audio_state.rendered_frames.load(std::memory_order_acquire)) +
               ",\"catalogVersion\":" + error_json(sample_assets == nullptr ? std::string{} : sample_assets->catalog_version()) +
               ",\"retiredCatalogCount\":" + std::to_string(retired_sample_assets.size()) +
               ",\"retiredCatalogLivePins\":" + std::to_string(retired_live_pins) +
               ",\"retiredCatalogPrepareJobs\":" + std::to_string(retired_prepare_jobs) +
               ",\"queryUntilCycle\":" + json_number(query_until_cycle) +
               ",\"pendingSampleEvents\":" + std::to_string(pending_sample_event_count) +
               ",\"queuedEvents\":" + std::to_string(events.size_approx()) +
               ",\"stagedEvents\":" + std::to_string(staged_event_count) +
               ",\"error\":" + error_json(last_error) + "}";
    }
#endif

    std::string update_json(bool ok, const std::string& error, UpdateTiming timing) {
        timing.total_update_ms = elapsed_ms(timing.started_at, SteadyClock::now());
        const std::string timing_json =
            "{\"requestQueuePreflightMs\":" + json_number(timing.request_queue_preflight_ms) +
            ",\"quickJsRuntimeCreationMs\":" + json_number(timing.runtime_creation_ms) +
            ",\"runtimeBundleLoadMs\":" + json_number(timing.bundle_load_ms) +
            ",\"codeEvaluationMs\":" + json_number(timing.code_evaluation_ms) +
            ",\"initialQueryMs\":" + json_number(timing.initial_query_ms) +
            ",\"conversionAdoptionMs\":" + json_number(timing.conversion_adoption_ms) +
            ",\"totalUpdateMs\":" + json_number(timing.total_update_ms) + "}";
        return "{\"ok\":" + std::string(ok ? "true" : "false") +
               ",\"error\":" + error_json(error) +
               ",\"playing\":" + std::string(audio_state.playing.load(std::memory_order_acquire) ? "true" : "false") +
               ",\"cycle\":" + json_number(current_cycle()) +
               ",\"generation\":" + std::to_string(audio_state.generation.load(std::memory_order_acquire)) +
               ",\"activeSource\":" + error_json(active_source) +
               ",\"fatal\":" + std::string(fatal_error ? "true" : "false") +
               ",\"timing\":" + timing_json + "}";
    }

    void refresh_async_errors() {
        const int stream_error = audio_state.stream_error_code.load(std::memory_order_acquire);
        if (stream_error != 0) {
            fatal_playback_failure("AAudio stream disconnected (error " + std::to_string(stream_error) + ")");
        }
        if (audio_state.voice_overflows.load(std::memory_order_acquire) != 0) {
            last_error = "native voice capacity exceeded; playback paused after overflow";
            paused_due_error = true;
            audio_state.playing.store(false, std::memory_order_release);
        }
    }

    void stage_candidate(const CandidateRequest& request, CandidateResult& result) {
        result.update_control = request.update_control;
        result.started_playing = request.started_playing;
        result.pause_epoch = request.pause_epoch;
        result.request_id = request.request_id;
        result.source = request.source;
        if (request.bundle == nullptr || request.bundle->empty()) {
            result.error = "runtime bundle is not loaded";
            return;
        }

        std::string session_error;
        const auto runtime_creation_begin = SteadyClock::now();
        std::unique_ptr<QuickJsSession> candidate_js =
            QuickJsSession::create(*request.sample_assets, session_error);
        result.timing.runtime_creation_ms = elapsed_ms(runtime_creation_begin, SteadyClock::now());
        if (candidate_js == nullptr) {
            result.error = session_error.empty() ? "could not create isolated QuickJS update runtime" : session_error;
            return;
        }
        const auto bundle_load_begin = SteadyClock::now();
        const bool bundle_loaded = candidate_js->load_bundle(*request.bundle, session_error);
        result.timing.bundle_load_ms = elapsed_ms(bundle_load_begin, SteadyClock::now());
        if (!bundle_loaded) {
            result.error = session_error.empty() ? "could not create isolated QuickJS update runtime" : session_error;
            return;
        }

        double candidate_cps = request.evaluation_state.cps;
        const auto code_evaluation_begin = SteadyClock::now();
        const auto candidate_cancelled = [&request, this] {
            return (request.update_control != nullptr &&
                    request.update_control->state.load(std::memory_order_acquire) != UpdateState::Pending) ||
                   (request.started_playing &&
                    pause_epoch.load(std::memory_order_acquire) != request.pause_epoch);
        };
        const bool code_evaluated = candidate_js->update(
            request.evaluation_state,
            request.source,
            candidate_cps,
            session_error,
            request.request_id,
            request.pause_epoch,
            candidate_cancelled);
        result.timing.code_evaluation_ms = elapsed_ms(code_evaluation_begin, SteadyClock::now());
        if (!code_evaluated) {
            result.error = session_error;
            return;
        }

        result.generation = request.generation;
        result.cps = candidate_cps;
        std::vector<CandidateSampleEvent> sample_events;
        sample_events.reserve(256);
        struct SampleJobCleanup final {
            SampleAssetStore* store;
            std::vector<CandidateSampleEvent>* jobs;
            ~SampleJobCleanup() {
                for (const CandidateSampleEvent& job : *jobs) {
                    store->cancel_prepare(job.pending.ticket);
                }
            }
        } sample_job_cleanup{request.sample_assets.get(), &sample_events};
        const auto collect_candidate_samples = [&](std::string& error) {
            for (CandidateSampleEvent& candidate_sample : sample_events) {
                if (candidate_sample.ready) {
                    continue;
                }
                SamplePrepareCompletion completion;
                if (!request.sample_assets->take_prepare(candidate_sample.pending.ticket, completion)) {
                    continue;
                }
                if (completion.job_id != candidate_sample.pending.ticket.job_id ||
                    !pending_scope_matches(completion.scope, candidate_sample.pending.ticket.scope)) {
                    error = "stale candidate sample completion did not match its request scope";
                    return false;
                }
                if (completion.result.sample == nullptr ||
                    completion.result.slot.get() != candidate_sample.pending.event.sample_slot) {
                    error = "candidate sample preparation failed for " +
                        candidate_sample.pending.event.sample_entry->logical_path + ": " +
                        completion.result.error;
                    return false;
                }
                candidate_sample.completion = std::move(completion);
                candidate_sample.ready = true;
            }
            return true;
        };
        bool has_query_window = false;
        bool queried_once = false;
        double query_begin = 0.0;
        double query_end = 0.0;
        for (;;) {
            if ((request.update_control != nullptr &&
                 request.update_control->state.load(std::memory_order_acquire) != UpdateState::Pending) ||
                (request.started_playing &&
                 pause_epoch.load(std::memory_order_acquire) != request.pause_epoch)) {
                result.error = "candidate update cancelled";
                return;
            }

            const std::int64_t query_frame = audio_state.rendered_frames.load(std::memory_order_acquire);
            const double query_cycle = request.anchor_cycle +
                static_cast<double>(query_frame - request.anchor_frame) * request.active_cps /
                    static_cast<double>(kAudioSampleRate);
            if (!std::isfinite(query_cycle)) {
                result.error = "candidate query cycle is outside the native range";
                return;
            }
            if (!has_query_window || query_end <= query_cycle) {
                for (const CandidateSampleEvent& candidate_sample : sample_events) {
                    request.sample_assets->cancel_prepare(candidate_sample.pending.ticket);
                }
                sample_events.clear();
                result.event_count = 0;
                result.next_dispatch_order = 0;
                result.query_anchor_frame = query_frame;
                result.query_anchor_cycle = query_cycle;
                query_begin = query_cycle;
                query_end = query_cycle;
                has_query_window = true;
            }

            query_end = query_begin + kLookaheadCycles;
            const SchedulerState query_state{
                query_cycle,
                candidate_cps,
                audio_state.playing.load(std::memory_order_acquire),
                request.generation,
            };
            QueryBatch batch;
            const auto query_started = SteadyClock::now();
            const bool queried =
                candidate_js->query(query_state, query_begin, query_end, batch, session_error);
            const double query_elapsed = elapsed_ms(query_started, SteadyClock::now());
            if (!queried_once) {
                result.timing.initial_query_ms = query_elapsed;
            }
            if (!queried) {
                result.error = queried_once
                    ? "candidate replacement query rejected: " + session_error
                    : "initial query rejected: " + session_error;
                return;
            }
            queried_once = true;

            const std::int64_t current_frame = audio_state.rendered_frames.load(std::memory_order_acquire);
            const double current_cycle = request.anchor_cycle +
                static_cast<double>(current_frame - request.anchor_frame) * request.active_cps /
                    static_cast<double>(kAudioSampleRate);
            if (!std::isfinite(current_cycle)) {
                result.error = "candidate query cycle is outside the native range";
                return;
            }
            if (request.timing.started_at != SteadyClock::time_point{} &&
                SteadyClock::now() - request.timing.started_at >
                    std::chrono::duration<double>(kCandidateWorkBudgetSeconds)) {
                result.error = "candidate rejected: safe replacement runway exceeded the active scheduling budget";
                return;
            }
            if (query_end <= current_cycle) {
                continue;
            }

            const std::uint64_t dispatch_order_base = result.next_dispatch_order;
            QueryBatch immediate_batch;
            for (std::size_t i = 0; i < batch.count; ++i) {
                const CycleEvent& event = batch.events[i];
                if (event.sample_entry == nullptr) {
                    immediate_batch.events[immediate_batch.count++] = event;
                    continue;
                }
                if (event.sample_slot == nullptr || event.sample_entry->slot.get() != event.sample_slot) {
                    result.error = "candidate sample event is missing its frozen local slot";
                    return;
                }

                PendingSampleEvent pending;
                pending.event = event;
                pending.sample_assets = request.sample_assets;
                pending.dispatch_order_base = dispatch_order_base;
                pending.generation = request.generation;
                pending.query_begin = query_begin;
                pending.query_end = query_end;
                pending.frame_anchor = result.query_anchor_frame;
                pending.cycle_anchor = result.query_anchor_cycle;
                std::int64_t onset_frame = cycle_to_frame(
                    event.begin,
                    candidate_cps,
                    result.query_anchor_frame,
                    result.query_anchor_cycle,
                    session_error);
                const long double nudge_frames =
                    static_cast<long double>(event.sample_nudge_seconds) * kAudioSampleRate;
                if (std::isfinite(nudge_frames) &&
                    std::abs(nudge_frames) > static_cast<long double>(kMaxSampleNudgeFrames)) {
                    result.error = "sample nudge exceeds the 7-second ordering limit";
                    return;
                }
                if (!session_error.empty() || !std::isfinite(nudge_frames)) {
                    result.error = "candidate sample onset is outside the native frame range";
                    return;
                }
                const std::int64_t rounded_nudge = static_cast<std::int64_t>(std::llround(nudge_frames));
                if ((rounded_nudge > 0 && onset_frame > std::numeric_limits<std::int64_t>::max() - rounded_nudge) ||
                    (rounded_nudge < 0 && onset_frame < std::numeric_limits<std::int64_t>::min() - rounded_nudge)) {
                    result.error = "candidate sample onset is outside the native frame range";
                    return;
                }
                onset_frame += rounded_nudge;
                pending.latest_start_frame = onset_frame;
                pending.allow_late_start = onset_frame <=
                    audio_state.rendered_frames.load(std::memory_order_acquire);

                SamplePrepareScope scope{
                    request.request_id,
                    request.generation,
                    request.sample_assets->catalog_version(),
                    request.pause_epoch,
                };
                std::string submit_error;
                while (!request.sample_assets->submit_prepare(
                    *event.sample_entry, scope, pending.ticket, submit_error)) {
                    if (submit_error.find("capacity is full") == std::string::npos) {
                        result.error = "candidate sample request rejected: " + submit_error;
                        return;
                    }
                    if (candidate_cancelled()) {
                        result.error = "candidate update cancelled while waiting for sample capacity";
                        return;
                    }
                    if (request.timing.started_at != SteadyClock::time_point{} &&
                        SteadyClock::now() - request.timing.started_at >
                            std::chrono::duration<double>(kCandidateWorkBudgetSeconds)) {
                        result.error = "candidate rejected: sample preparation capacity did not recover before the active scheduling budget";
                        return;
                    }
                    if (!collect_candidate_samples(session_error)) {
                        result.error = session_error;
                        return;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    submit_error.clear();
                }
                CandidateSampleEvent candidate_sample;
                candidate_sample.pending = std::move(pending);
                sample_events.push_back(std::move(candidate_sample));
            }

            std::array<ScheduledEvent, kMaxEventsPerQuery> converted{};
            std::size_t converted_count = 0;
            std::string conversion_error;
            if (immediate_batch.count != 0 && !convert_batch(
                    immediate_batch,
                    candidate_cps,
                    request.generation,
                    dispatch_order_base,
                    current_frame,
                    result.query_anchor_frame,
                    result.query_anchor_cycle,
                    query_begin,
                    query_end,
                    converted,
                    converted_count,
                    conversion_error)) {
                result.error = "candidate query conversion rejected: " + conversion_error;
                return;
            }
            if (converted_count > result.events.size() - result.event_count) {
                result.error = "candidate replacement query exceeded native event staging capacity";
                return;
            }
            std::copy_n(converted.begin(), converted_count, result.events.begin() + result.event_count);
            result.event_count += converted_count;
            result.next_dispatch_order += static_cast<std::uint64_t>(batch.count);
            result.query_begin = result.query_anchor_cycle;
            result.query_end = query_end;
            if (!collect_candidate_samples(session_error)) {
                result.error = session_error;
                return;
            }

            if (!audio_state.playing.load(std::memory_order_acquire)) {
                break;
            }

            const std::int64_t runway_frame = audio_state.rendered_frames.load(std::memory_order_acquire);
            const double runway_cycle = request.anchor_cycle +
                static_cast<double>(runway_frame - request.anchor_frame) * request.active_cps /
                    static_cast<double>(kAudioSampleRate);
            const double target_cycle =
                runway_cycle + candidate_cps * kCandidateReplacementHorizonSeconds;
            if (!std::isfinite(runway_cycle) || !std::isfinite(target_cycle)) {
                result.error = "candidate replacement horizon is outside the native cycle range";
                return;
            }
            if (query_end >= target_cycle) {
                break;
            }
            query_begin = query_end;
        }

        while (true) {
            if (candidate_cancelled()) {
                result.error = "candidate update cancelled while preparing its replacement events";
                return;
            }
            if (request.timing.started_at != SteadyClock::time_point{} &&
                SteadyClock::now() - request.timing.started_at >
                    std::chrono::duration<double>(kCandidateWorkBudgetSeconds)) {
                result.error = "candidate rejected: sample preparation exceeded the active scheduling budget";
                return;
            }
            if (!collect_candidate_samples(session_error)) {
                result.error = session_error;
                return;
            }
            const auto pending = std::find_if(
                sample_events.begin(), sample_events.end(), [](const CandidateSampleEvent& job) {
                    return !job.ready;
                });
            if (pending == sample_events.end()) {
                break;
            }
            request.sample_assets->wait_prepare(pending->pending.ticket, std::chrono::milliseconds(5));
        }

        for (CandidateSampleEvent& candidate_sample : sample_events) {
            const std::int64_t now_frame = audio_state.rendered_frames.load(std::memory_order_acquire);
            if (!candidate_sample.pending.allow_late_start &&
                now_frame >= candidate_sample.pending.latest_start_frame) {
                result.error = "candidate rejected: sample preparation missed its safe onset for " +
                    candidate_sample.pending.event.sample_entry->logical_path;
                return;
            }
            QueryBatch prepared_batch;
            prepared_batch.count = 1;
            prepared_batch.events[0] = candidate_sample.pending.event;
            prepared_batch.events[0].sample = candidate_sample.completion.result.sample.get();
            prepared_batch.events[0].sample_allow_late_start = candidate_sample.pending.allow_late_start;
            prepared_batch.events[0].sample_duration_seconds = static_cast<double>(
                candidate_sample.completion.result.sample->frame_count) / static_cast<double>(kAudioSampleRate);
            std::array<ScheduledEvent, kMaxEventsPerQuery> converted{};
            std::size_t converted_count = 0;
            std::string conversion_error;
            if (!convert_batch(
                    prepared_batch,
                    candidate_cps,
                    request.generation,
                    candidate_sample.pending.dispatch_order_base,
                    now_frame,
                    candidate_sample.pending.frame_anchor,
                    candidate_sample.pending.cycle_anchor,
                    candidate_sample.pending.query_begin,
                    candidate_sample.pending.query_end,
                    converted,
                    converted_count,
                    conversion_error) || converted_count != 1) {
                result.error = "candidate sample conversion rejected: " + conversion_error;
                return;
            }
            if (result.event_count == result.events.size()) {
                result.error = "candidate replacement query exceeded native event staging capacity";
                return;
            }
            ScheduledEvent& converted_event = converted[0];
            if (!request.sample_assets->pin(converted_event.sample_slot, converted_event.sample)) {
                result.error = "candidate sample could not acquire its prepared event lease";
                return;
            }
            converted_event.sample_pinned = true;
            result.events[result.event_count++] = converted_event;
        }

        std::sort(
            result.events.begin(),
            result.events.begin() + result.event_count,
            [](const ScheduledEvent& left, const ScheduledEvent& right) {
                const std::int64_t left_start = event_start_frame(left);
                const std::int64_t right_start = event_start_frame(right);
                return left_start < right_start ||
                       (left_start == right_start && left.dispatch_order < right.dispatch_order);
            });
        mark_deferred_cut_fades(
            result.events.data(),
            result.event_count,
            result.events.data(),
            result.event_count);

        auto candidate = std::make_unique<Program>();
        candidate->sample_assets = request.sample_assets;
        candidate->js = std::move(candidate_js);
        candidate->request_id = request.request_id;
        result.program = std::move(candidate);
        result.ok = true;
    }

    void candidate_loop() {
        for (;;) {
            std::unique_ptr<CandidateRequest> request;
            {
                std::unique_lock<std::mutex> lock(candidate_mutex);
                candidate_condition.wait(lock, [this] {
                    return stopping_candidate || candidate_request != nullptr;
                });
                if (stopping_candidate) {
                    candidate_request.reset();
                    if (candidate_result != nullptr && candidate_result->program != nullptr) {
                        candidate_result->program->js->handoff_to_current_thread();
                    }
                    candidate_result.reset();
                    lock.unlock();
                    return;
                }
                request = std::move(candidate_request);
            }

            auto result = std::make_unique<CandidateResult>();
            result->timing = request->timing;
            result->sample_assets = request->sample_assets;
            try {
                stage_candidate(*request, *result);
            } catch (const std::exception& exception) {
                result->error = std::string("candidate worker exception: ") + exception.what();
            } catch (...) {
                result->error = "candidate worker exception";
            }

            {
                std::lock_guard<std::mutex> lock(candidate_mutex);
                candidate_result = std::move(result);
            }
            request_condition.notify_one();
        }
    }

    bool begin_update(
        std::string source,
        const std::shared_ptr<Response>& response,
        const std::shared_ptr<UpdateControl>& update_control,
        SteadyClock::time_point update_started,
        UpdateTiming& timing,
        std::string& error) {
        timing.started_at = update_started;
        const auto mark_queue_preflight = [&] {
            timing.request_queue_preflight_ms = elapsed_ms(update_started, SteadyClock::now());
        };
        if (bundle.empty()) {
            error = "runtime bundle is not loaded";
            mark_queue_preflight();
            return false;
        }
        if (pending_update_response != nullptr) {
            error = "another candidate update is already in progress";
            mark_queue_preflight();
            return false;
        }
        if (update_control == nullptr ||
            update_control->state.load(std::memory_order_acquire) != UpdateState::Pending) {
            error = "candidate update was cancelled";
            mark_queue_preflight();
            return false;
        }

        const bool was_playing = audio_state.playing.load(std::memory_order_acquire);
        if (was_playing) {
            const ScheduleResult schedule_result = schedule_more();
            const std::int64_t now_frame = audio_state.rendered_frames.load(std::memory_order_acquire);
            const std::int64_t headroom_frames = scheduled_until_frame - now_frame;
            const double headroom_ms = std::max<std::int64_t>(0, headroom_frames) * 1000.0 /
                                       static_cast<double>(kAudioSampleRate);
            if (schedule_result == ScheduleResult::Failed) {
                error = "candidate rejected: active scheduling failed: " + last_error;
                mark_queue_preflight();
                return false;
            }
            if (headroom_frames < static_cast<std::int64_t>(kCandidateWorkBudgetSeconds * kAudioSampleRate)) {
                error = "candidate rejected: event queue capacity provides " + json_number(headroom_ms) +
                        " ms active headroom; " +
                        json_number(kCandidateWorkBudgetSeconds * 1000.0) + " ms are required";
                mark_queue_preflight();
                return false;
            }
            const std::size_t free_slots = events.free_slots_approx();
            if (free_slots < kMaxEventsPerQuery) {
                error = "candidate rejected: event queue has only " + std::to_string(free_slots) +
                        " free slots; 256 are required for safe staging";
                mark_queue_preflight();
                return false;
            }
        }

        const std::uint64_t active_generation = audio_state.generation.load(std::memory_order_acquire);
        if (active_generation == std::numeric_limits<std::uint64_t>::max()) {
            error = "native generation counter exhausted";
            mark_queue_preflight();
            return false;
        }
        if (next_candidate_request_id == 0 ||
            next_candidate_request_id == (std::numeric_limits<std::uint64_t>::max)()) {
            error = "candidate request id space is exhausted";
            mark_queue_preflight();
            return false;
        }

        const std::int64_t evaluation_frame = audio_state.rendered_frames.load(std::memory_order_acquire);
        auto request = std::make_unique<CandidateRequest>();
        request->source = std::move(source);
        request->bundle = &bundle;
        request->update_control = update_control;
        request->sample_assets = sample_assets;
        request->evaluation_state = SchedulerState{
            cycle_at_frame(evaluation_frame),
            cps,
            was_playing,
            active_generation + 1,
        };
        request->generation = active_generation + 1;
        request->pause_epoch = pause_epoch.load(std::memory_order_acquire);
        request->anchor_frame = anchor_frame;
        request->anchor_cycle = anchor_cycle;
        request->active_cps = cps;
        request->started_playing = was_playing;
        request->request_id = next_candidate_request_id++;

        {
            std::lock_guard<std::mutex> lock(candidate_mutex);
            if (candidate_request != nullptr || candidate_result != nullptr) {
                error = "another candidate update is already in progress";
                mark_queue_preflight();
                return false;
            }
            timing.request_queue_preflight_ms = elapsed_ms(update_started, SteadyClock::now());
            request->timing = std::move(timing);
            candidate_request = std::move(request);
        }
        pending_update_control = update_control;
        pending_update_response = response;
        candidate_condition.notify_one();
        return true;
    }

    void complete_candidate() {
        if (staged_candidate == nullptr) {
            std::lock_guard<std::mutex> lock(candidate_mutex);
            staged_candidate = std::move(candidate_result);
        }
        if (staged_candidate == nullptr) {
            return;
        }

        CandidateResult& result = *staged_candidate;
        UpdateTiming timing = result.timing;
        if (result.program != nullptr) {
            // QuickJS documents JS_UpdateStackTop for a runtime moved between
            // threads. No JS value crosses this boundary; only the completed
            // runtime owner moves to the scheduling worker.
            result.program->js->handoff_to_current_thread();
        }

        const bool candidate_stage_succeeded = result.ok && result.program != nullptr;
        const auto conversion_adoption_begin = candidate_stage_succeeded ? SteadyClock::now()
                                                                          : SteadyClock::time_point{};
        bool ok = candidate_stage_succeeded;
        std::string error = result.error;
        std::int64_t now_frame = audio_state.rendered_frames.load(std::memory_order_acquire);
        double preserved_cycle = cycle_at_frame(now_frame);
        const bool was_playing = audio_state.playing.load(std::memory_order_acquire);
        const bool cancellation_requested = result.update_control != nullptr &&
                                             result.update_control->state.load(std::memory_order_acquire) ==
                                                 UpdateState::Cancelled;
        const bool pause_requested = result.started_playing &&
                                     pause_epoch.load(std::memory_order_acquire) != result.pause_epoch;
        if (cancellation_requested || (result.started_playing && !was_playing) || pause_requested) {
            error = result.started_playing && !was_playing
                        ? "candidate update cancelled by pause"
                        : (pause_requested ? "candidate update cancelled by pause" : "candidate update cancelled");
            ok = false;
        }
        std::string conversion_error;
        std::size_t publish_count = 0;
        std::int64_t next_query_until = now_frame;
        std::int64_t candidate_safe_before = now_frame;
        std::int64_t adoption_shift = 0;
        if (ok) {
            const std::int64_t mapped_query_begin = cycle_to_frame(
                result.query_begin,
                result.cps,
                now_frame,
                preserved_cycle,
                conversion_error);
            if (!conversion_error.empty()) {
                error = "candidate rejected: " + conversion_error;
            } else {
                const long double shift =
                    static_cast<long double>(mapped_query_begin) -
                    static_cast<long double>(result.query_anchor_frame);
                if (shift < static_cast<long double>(std::numeric_limits<std::int64_t>::min()) ||
                    shift > static_cast<long double>(std::numeric_limits<std::int64_t>::max())) {
                    error = "candidate rejected: replacement event rebase is outside the native frame range";
                } else {
                    adoption_shift = static_cast<std::int64_t>(shift);
                }
            }
        }

        if (ok && was_playing) {
            const double required_query_cycle =
                preserved_cycle + result.cps * kCandidateReplacementHorizonSeconds;
            if (!std::isfinite(required_query_cycle) || result.query_end < required_query_cycle) {
                error = "candidate rejected: safe replacement runway expired before adoption";
            } else {
                next_query_until = cycle_to_frame(
                    result.query_end,
                    result.cps,
                    now_frame,
                    preserved_cycle,
                    conversion_error);
                if (!conversion_error.empty()) {
                    error = "candidate rejected: " + conversion_error;
                }
            }
            constexpr std::int64_t kActiveLookaheadFrames = static_cast<std::int64_t>(
                kActiveLookaheadSeconds * static_cast<double>(kAudioSampleRate));
            if (error.empty()) {
                if (now_frame > std::numeric_limits<std::int64_t>::max() - kActiveLookaheadFrames - 1) {
                    error = "candidate rejected: active scheduling horizon exceeds the native frame range";
                } else {
                    candidate_safe_before = std::min(
                        next_query_until - kMaxSampleNudgeFrames - (kNudgeOrderingGuardFrames - 1),
                        now_frame + kActiveLookaheadFrames + 1);
                    const long double staged_safe_before =
                        static_cast<long double>(candidate_safe_before) -
                        static_cast<long double>(adoption_shift);
                    if (staged_safe_before <
                            static_cast<long double>(std::numeric_limits<std::int64_t>::min()) ||
                        staged_safe_before >
                            static_cast<long double>(std::numeric_limits<std::int64_t>::max())) {
                        error = "candidate rejected: replacement event horizon is outside the native frame range";
                    } else {
                        const std::int64_t safe_before_unshifted =
                            static_cast<std::int64_t>(staged_safe_before);
                        while (publish_count < result.event_count &&
                               event_start_frame(result.events[publish_count]) < safe_before_unshifted) {
                            ++publish_count;
                        }
                        if (events.free_slots_approx() < publish_count) {
                            error = "candidate rejected: event queue headroom cannot stage its safe initial events";
                        }
                    }
                }
            }
        }

        if (ok && error.empty()) {
            const auto shift_frame = [adoption_shift, &error](std::int64_t& frame) {
                const long double shifted =
                    static_cast<long double>(frame) + static_cast<long double>(adoption_shift);
                if (shifted < static_cast<long double>(std::numeric_limits<std::int64_t>::min()) ||
                    shifted > static_cast<long double>(std::numeric_limits<std::int64_t>::max())) {
                    error = "candidate rejected: replacement event rebase is outside the native frame range";
                    return false;
                }
                frame = static_cast<std::int64_t>(shifted);
                return true;
            };
            for (std::size_t i = 0; i < result.event_count && error.empty(); ++i) {
                ScheduledEvent& event = result.events[i];
                if (!shift_frame(event.begin_frame) || !shift_frame(event.end_frame)) {
                    break;
                }
                if (event.sample != nullptr &&
                    (!shift_frame(event.sample_start_frame) ||
                     !shift_frame(event.sample_hold_end_frame) ||
                     !shift_frame(event.sample_stop_frame))) {
                    break;
                }
                if (event.sample_cut_fading &&
                    (!shift_frame(event.sample_cut_fade_start_frame) ||
                     !shift_frame(event.sample_cut_fade_end_frame))) {
                    break;
                }
            }
            if (!error.empty()) {
                ok = false;
            }
        }
        if (ok && !error.empty()) {
            ok = false;
        }

        if (ok) {
            const std::uint64_t active_generation =
                audio_state.generation.load(std::memory_order_acquire);
            if (active_generation == std::numeric_limits<std::uint64_t>::max() ||
                result.generation != active_generation + 1) {
                error = "candidate rejected: active generation changed while replacement was staged";
                ok = false;
            }
        }
        if (ok && result.update_control != nullptr) {
            UpdateState expected = UpdateState::Pending;
            if (!result.update_control->state.compare_exchange_strong(
                    expected,
                    UpdateState::Committing,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                error = expected == UpdateState::Cancelled
                            ? "candidate update cancelled"
                            : "candidate update was already resolved";
                ok = false;
            }
        }
        if (ok && result.started_playing &&
            pause_epoch.load(std::memory_order_acquire) != result.pause_epoch) {
            error = "candidate update cancelled by pause";
            ok = false;
        }
        if (ok && was_playing &&
            !push_events(*result.program->sample_assets, result.events.data(), publish_count, error)) {
            error = "candidate rejected: event queue publication failed without replacing active code";
            ok = false;
        }

        if (ok) {
            clear_pending_sample_events();
            clear_staged_events();
            next_dispatch_order = was_playing ? result.next_dispatch_order : 0;
            if (was_playing) {
                staged_event_count = result.event_count - publish_count;
                std::copy(
                    result.events.begin() + publish_count,
                    result.events.begin() + result.event_count,
                    staged_events.begin());
                staged_generation = staged_event_count == 0 ? 0 : result.generation;
                for (std::size_t i = 0; i < result.event_count; ++i) {
                    result.events[i].sample_pinned = false;
                }
                query_until_cycle = result.query_end;
                query_until_frame = next_query_until;
            } else {
                release_candidate_event_pins(result);
                query_until_cycle = preserved_cycle;
                query_until_frame = now_frame;
            }

            auto candidate = std::move(result.program);
            if (program != nullptr) {
                auto retained = std::make_unique<RetainedRuntime>();
                retained->program = std::move(program);
                retained->source = std::move(active_source);
                retained->cps = cps;
                retained->anchor_frame = anchor_frame;
                retained->anchor_cycle = anchor_cycle;
                retained->scheduled_until_frame = scheduled_until_frame;
                predecessor = std::move(retained);
            } else {
                predecessor.reset();
            }
            program = std::move(candidate);
            active_source = std::move(result.source);
            cps = result.cps;
            anchor_frame = now_frame;
            anchor_cycle = preserved_cycle;
            scheduled_until_frame = was_playing ? candidate_safe_before : now_frame;
            // Publish generation after its safe replacement events are visible.
            audio_state.generation.store(result.generation, std::memory_order_release);
            audio_state.queue_overflows.store(0, std::memory_order_release);
            audio_state.voice_overflows.store(0, std::memory_order_release);
            last_error.clear();
            fatal_error = false;
            paused_due_error = false;
            if (result.update_control != nullptr) {
                result.update_control->state.store(UpdateState::Committed, std::memory_order_release);
            }
            result.event_count = 0;
        }

        if (!ok) {
            if (error.empty()) {
                error = "candidate update was rejected";
            }
            last_error = error;
        }
        if (!ok && result.update_control != nullptr) {
            result.update_control->state.store(UpdateState::Rejected, std::memory_order_release);
        }
        if (!ok) {
            release_candidate_event_pins(result);
        }
        if (candidate_stage_succeeded) {
            timing.conversion_adoption_ms = elapsed_ms(conversion_adoption_begin, SteadyClock::now());
        }
        const std::shared_ptr<Response> response = std::move(pending_update_response);
        pending_update_control.reset();
        staged_candidate.reset();
        if (response != nullptr) {
            finish(response, update_json(ok, error, std::move(timing)));
        }
    }

    bool process_load(const std::string& next_bundle, std::string& error) {
        if (pending_update_response != nullptr) {
            error = "bundle load rejected while a candidate update is in progress";
            return false;
        }
        std::string session_error;
        std::unique_ptr<QuickJsSession> session = QuickJsSession::create(*sample_assets, session_error);
        if (session == nullptr || !session->load_bundle(next_bundle, session_error)) {
            error = session_error.empty() ? "could not load runtime bundle" : session_error;
            return false;
        }
        bundle = next_bundle;
        program.reset();
        predecessor.reset();
        active_source.clear();
        audio_state.playing.store(false, std::memory_order_release);
        audio_state.rendered_frames.store(0, std::memory_order_release);
        audio_state.generation.store(0, std::memory_order_release);
        cps = kDefaultCps;
        anchor_frame = 0;
        anchor_cycle = 0.0;
        scheduled_until_frame = 0;
        query_until_frame = 0;
        query_until_cycle = 0.0;
        next_dispatch_order = 0;
        clear_pending_sample_events();
        clear_staged_events();
        fatal_error = false;
        paused_due_error = false;
        return true;
    }

    std::string process_play() {
        refresh_async_errors();
        if (program == nullptr) {
            return "no code has been successfully updated";
        }
        if (paused_due_error && !last_error.empty()) {
            return last_error;
        }
        const std::uint64_t play_pause_epoch = pause_epoch.load(std::memory_order_acquire);
        const ScheduleResult schedule_result = schedule_more(true);
        if (schedule_result == ScheduleResult::Failed) {
            return last_error;
        }
        if (pause_epoch.load(std::memory_order_acquire) != play_pause_epoch) {
            audio_state.playing.store(false, std::memory_order_release);
            return "play cancelled by pause";
        }
        audio_state.playing.store(true, std::memory_order_release);
        return {};
    }

    void process_pause() {
        if (pending_update_control != nullptr) {
            pending_update_control->state.store(UpdateState::Cancelled, std::memory_order_release);
        }
        // Pause freezes the current program timeline. Keep its already queued,
        // staged, and in-flight sample events so resume continues without
        // duplicating query windows or invalidating event leases.
        audio_state.playing.store(false, std::memory_order_release);
    }

    void process_request(Request request) {
        try {
            switch (request.type) {
            case RequestType::LoadBundle: {
                std::string error;
                process_load(request.text, error);
                finish(request.response, error);
                break;
            }
            case RequestType::Update: {
                std::string error;
                UpdateTiming timing;
                if (begin_update(
                        std::move(request.text),
                        request.response,
                        request.update_control,
                        request.update_started,
                        timing,
                        error)) {
                    break;
                }
                if (request.update_control != nullptr) {
                    request.update_control->state.store(UpdateState::Rejected, std::memory_order_release);
                }
                last_error = error;
                finish(request.response, update_json(false, error, std::move(timing)));
                break;
            }
            case RequestType::InstallCatalog: {
                const std::string error = process_install_catalog(std::move(request.catalog));
                finish(request.response, error);
                break;
            }
            case RequestType::Play:
                finish(request.response, process_play());
                break;
            case RequestType::Pause:
                process_pause();
                finish(request.response, {});
                break;
            case RequestType::Status:
                finish(request.response, status_json());
                break;
#if !defined(__ANDROID__)
            case RequestType::HostCheckSnapshot:
                finish(request.response, host_check_snapshot_json());
                break;
#endif
            case RequestType::Stop:
                if (pending_update_response != nullptr) {
                    if (pending_update_control != nullptr) {
                        pending_update_control->state.store(UpdateState::Cancelled, std::memory_order_release);
                    }
                    finish(pending_update_response, update_json(false, "engine stopped", UpdateTiming{}));
                    pending_update_response.reset();
                    pending_update_control.reset();
                }
                audio_state.playing.store(false, std::memory_order_release);
                clear_pending_sample_events();
                clear_staged_events();
                program.reset();
                break;
            }
        } catch (const std::exception& exception) {
            last_error = std::string("native worker exception: ") + exception.what();
            audio_state.playing.store(false, std::memory_order_release);
            finish(request.response, request.type == RequestType::Status
#if !defined(__ANDROID__)
                                         || request.type == RequestType::HostCheckSnapshot
#endif
                                         ? status_json()
                                         : last_error);
        } catch (...) {
            last_error = "native worker exception";
            audio_state.playing.store(false, std::memory_order_release);
            finish(request.response, request.type == RequestType::Status
#if !defined(__ANDROID__)
                                         || request.type == RequestType::HostCheckSnapshot
#endif
                                         ? status_json()
                                         : last_error);
        }
    }

    void worker_loop() {
        for (;;) {
            Request request;
            bool has_request = false;
            {
                std::unique_lock<std::mutex> lock(request_mutex);
                request_condition.wait_for(lock, std::chrono::milliseconds(5), [this] { return !requests.empty(); });
                if (!requests.empty()) {
                    request = std::move(requests.front());
                    requests.pop_front();
                    has_request = true;
                }
            }
            if (has_request) {
                const bool stop_requested = request.type == RequestType::Stop;
                process_request(std::move(request));
                if (stop_requested) {
                    return;
                }
            }
            complete_candidate();
            refresh_async_errors();
            reap_retired_sample_assets();
            if (program != nullptr && audio_state.playing.load(std::memory_order_acquire)) {
                schedule_more();
            }
        }
    }
};

NativeEngine::NativeEngine(std::shared_ptr<SampleAssetStore> sample_assets)
    : impl_(std::make_unique<Impl>(std::move(sample_assets))) {}

NativeEngine::~NativeEngine() {
#if defined(__ANDROID__)
    stop_android_audio(impl_->android_audio);
#endif
    impl_.reset();
}

std::unique_ptr<NativeEngine> NativeEngine::create(
    const std::string& bundle,
    std::unique_ptr<SampleAssetSource> asset_source,
    std::string& error) {
    error.clear();
    if (asset_source == nullptr) {
        error = "sample asset source is unavailable";
        return nullptr;
    }
    auto sample_assets = std::make_shared<SampleAssetStore>(std::move(asset_source));
    if (!sample_assets->initialize(error)) {
        return nullptr;
    }
    auto engine = std::unique_ptr<NativeEngine>(new NativeEngine(std::move(sample_assets)));
    const std::string result = engine->impl_->submit(Impl::RequestType::LoadBundle, bundle);
    if (!result.empty()) {
        error = result;
        return nullptr;
    }
#if defined(__ANDROID__)
    if (!start_android_audio(engine.get(), engine->impl_->android_audio, error)) {
        return nullptr;
    }
#endif
    return engine;
}

std::string NativeEngine::update(const std::string& source) {
    const auto update_started = SteadyClock::now();
    return impl_->submit(
        Impl::RequestType::Update,
        source,
        std::make_shared<Impl::UpdateControl>(),
        update_started);
}

bool NativeEngine::install_sample_catalog(
    std::unique_ptr<SampleAssetSource> asset_source,
    std::string& catalog_version,
    std::string& error) {
    catalog_version.clear();
    error.clear();
    if (asset_source == nullptr) {
        error = "sample asset source is unavailable";
        return false;
    }
    try {
        auto snapshot = std::make_shared<SampleAssetStore>(std::move(asset_source));
        if (!snapshot->initialize(error)) {
            return false;
        }
        const std::string validated_version = snapshot->catalog_version();
        const std::string adoption_error = impl_->submit(
            Impl::RequestType::InstallCatalog,
            {},
            nullptr,
            {},
            snapshot);
        if (!adoption_error.empty()) {
            error = adoption_error;
            return false;
        }
        catalog_version = validated_version;
        return true;
    } catch (const std::exception& exception) {
        error = std::string("sample catalog installation failed: ") + exception.what();
    } catch (...) {
        error = "sample catalog installation failed";
    }
    return false;
}

std::string NativeEngine::play() {
    return impl_->submit(Impl::RequestType::Play);
}

void NativeEngine::signal_pause() noexcept {
    impl_->pause_epoch.fetch_add(1, std::memory_order_acq_rel);
}

void NativeEngine::pause() {
    signal_pause();
    impl_->submit(Impl::RequestType::Pause);
}

std::string NativeEngine::status() {
    return impl_->submit(Impl::RequestType::Status);
}

#if !defined(__ANDROID__)
std::string NativeEngine::host_check_snapshot() {
    return impl_->submit(Impl::RequestType::HostCheckSnapshot);
}
#endif

void NativeEngine::render_host(std::size_t frames, std::vector<float>& interleaved_output) {
    interleaved_output.assign(frames * static_cast<std::size_t>(kAudioChannels), 0.0F);
    std::size_t rendered = 0;
    while (rendered < frames) {
        const std::size_t chunk = std::min(kRenderChunkFrames, frames - rendered);
        render_audio(interleaved_output.data() + rendered * kAudioChannels, static_cast<int>(chunk));
        rendered += chunk;
        if (impl_->audio_state.playing.load(std::memory_order_acquire) && impl_->events.size_approx() == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

void NativeEngine::report_stream_error(int error_code) noexcept {
    impl_->audio_state.stream_error_code.store(error_code, std::memory_order_release);
}

void NativeEngine::render_audio(float* interleaved_output, int frame_count) noexcept {
    impl_->renderer.render(interleaved_output, frame_count);
}

} // namespace skotel
