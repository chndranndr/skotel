#pragma once

#include "audio_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

struct JSContext;
struct JSRuntime;

namespace skotel {

class SampleAssetStore;
struct QuickJsContextState;

struct SchedulerState final {
    double cycle = 0.0;
    double cps = 0.5;
    bool started = false;
    std::uint64_t generation = 0;
};

class QuickJsSession final {
public:
    static std::unique_ptr<QuickJsSession> create(SampleAssetStore& sample_assets, std::string& error);
    ~QuickJsSession();

    QuickJsSession(const QuickJsSession&) = delete;
    QuickJsSession& operator=(const QuickJsSession&) = delete;

    bool load_bundle(const std::string& bundle, std::string& error);
    bool update(
        const SchedulerState& state,
        const std::string& source,
        double& cps,
        std::string& error,
        std::uint64_t request_id = 0,
        std::uint64_t pause_epoch = 0,
        const std::function<bool()>& cancelled = {});
    bool query(
        const SchedulerState& state,
        double begin_cycle,
        double end_cycle,
        QueryBatch& batch,
        std::string& error);

    // QuickJS requires the stack top to be refreshed when a runtime changes
    // threads. The completed candidate crosses to the scheduling worker only
    // after all candidate JS work has finished.
    void handoff_to_current_thread() noexcept;

private:
    explicit QuickJsSession(SampleAssetStore& sample_assets);

    bool set_state(const SchedulerState& state, std::string& error);

    JSRuntime* runtime_ = nullptr;
    JSContext* context_ = nullptr;
    struct InterruptBudget;
    std::unique_ptr<InterruptBudget> budget_;
    std::unique_ptr<QuickJsContextState> context_state_;
    bool bundle_loaded_ = false;
    SampleAssetStore* sample_assets_ = nullptr;
};

} // namespace skotel
