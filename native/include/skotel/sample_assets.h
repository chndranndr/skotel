#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace skotel {

// Converts a pinned Strudel github: identity into its raw GitHub URL. The
// conversion is local and is used only for catalog identity matching.
std::string github_http_identity(std::string_view identity);

class SampleSlot;

class SampleAssetSource {
public:
    virtual ~SampleAssetSource() = default;
    // Garden remains the packaged default. Imported immutable snapshots may
    // provide a different validated manifest path within the same local root.
    virtual std::string manifest_path() const { return "samples/garden/manifest.tsv"; }
    virtual bool read(
        const std::string& logical_path,
        std::size_t maximum_bytes,
        std::vector<std::uint8_t>& bytes,
        std::string& error) const = 0;
};

bool is_safe_sample_asset_path(std::string_view path) noexcept;
std::unique_ptr<SampleAssetSource> make_directory_sample_asset_source(
    const std::string& root,
    std::string manifest_path = "samples/garden/manifest.tsv");

struct SampleAssetLimits final {
    // Explicit operational ceilings while most canonical payload sizes remain
    // unmeasured; these are not a claim that the full Strudel corpus fits.
    std::size_t max_manifest_bytes = 8U * 1024U * 1024U;
    std::size_t max_asset_bytes = 8U * 1024U * 1024U;
    std::size_t max_sample_pcm_bytes = 32U * 1024U * 1024U;
    std::size_t max_cached_pcm_bytes = 32U * 1024U * 1024U;
    std::size_t max_manifest_entries = 8192U;
    std::size_t max_pending_prepare_jobs = 8192U;
};

struct SampleAssetEntry final {
    std::string original_reference;
    std::string lookup_reference;
    std::string upstream_map;
    std::string map_name;
    std::string alias;
    std::string source_alias;
    std::uint32_t variant = 0;
    std::string original_base_reference;
    std::string effective_base_reference;
    std::string relative_path;
    std::string logical_path;
    std::uint64_t compressed_bytes = 0;
    std::array<std::uint8_t, 32> sha256{};
    std::string pitch_key;
    std::shared_ptr<SampleSlot> slot;
};

struct SampleConversionMetadata final {
    std::string source_format;
    std::uint32_t source_channels = 0;
    std::uint32_t source_sample_rate = 0;
    std::uint32_t output_channels = 2;
    std::uint32_t output_sample_rate = 48000;
};

class PreparedSample final {
public:
    PreparedSample(
        std::string identity,
        SampleConversionMetadata conversion,
        std::uint64_t frame_count,
        std::vector<float> interleaved_pcm);

    const std::string identity;
    const SampleConversionMetadata conversion;
    const std::uint64_t frame_count;
    const std::vector<float> interleaved_pcm;
};

using PreparedSamplePtr = std::shared_ptr<const PreparedSample>;

// Callback-visible stable storage. The PCM owner is retained and retired by
// SampleAssetStore; callbacks only inspect the raw pointer and adjust pins.
class SampleSlot final {
public:
    const PreparedSample* prepared() const noexcept {
        return sample_.load(std::memory_order_acquire);
    }

    std::uint32_t live_uses() const noexcept {
        return live_uses_.load(std::memory_order_acquire);
    }

    bool retain() noexcept;
    void release() noexcept;

private:
    friend class SampleAssetStore;
    std::atomic<const PreparedSample*> sample_{nullptr};
    std::atomic<std::uint32_t> live_uses_{0};
    PreparedSamplePtr retired_owner_;
};

struct SamplePrepareResult final {
    PreparedSamplePtr sample;
    std::shared_ptr<SampleSlot> slot;
    std::string error;
};

struct SamplePrepareScope final {
    std::uint64_t request_id = 0;
    std::uint64_t generation = 0;
    std::string catalog_version;
    std::uint64_t pause_epoch = 0;
};

struct SamplePrepareTicket final {
    std::uint64_t job_id = 0;
    SamplePrepareScope scope;
};

struct SamplePrepareCompletion final {
    std::uint64_t job_id = 0;
    SamplePrepareScope scope;
    SamplePrepareResult result;
};

class SampleAssetStore final {
public:
    explicit SampleAssetStore(
        std::unique_ptr<SampleAssetSource> source,
        SampleAssetLimits limits = {});
    ~SampleAssetStore();

    SampleAssetStore(const SampleAssetStore&) = delete;
    SampleAssetStore& operator=(const SampleAssetStore&) = delete;

    bool initialize(std::string& error);
    bool prepare_all(std::string& error);
    const std::vector<SampleAssetEntry>* resolve_alias(const std::string& alias) const noexcept;
    const SampleAssetEntry* resolve_variant(
        const std::string& alias,
        std::uint32_t variant,
        const std::string& pitch_key) const noexcept;
    SamplePrepareResult prepare_variant(
        const std::string& alias,
        std::uint32_t variant,
        const std::string& pitch_key);
    SamplePrepareResult prepare(const SampleAssetEntry& entry);
    bool submit_prepare(
        const SampleAssetEntry& entry,
        SamplePrepareScope scope,
        SamplePrepareTicket& ticket,
        std::string& error);
    bool submit_prepare_variant(
        const std::string& alias,
        std::uint32_t variant,
        const std::string& pitch_key,
        SamplePrepareScope scope,
        SamplePrepareTicket& ticket,
        std::string& error);
    bool wait_prepare(const SamplePrepareTicket& ticket, std::chrono::milliseconds timeout);
    bool take_prepare(const SamplePrepareTicket& ticket, SamplePrepareCompletion& completion);
    void cancel_prepare(const SamplePrepareTicket& ticket) noexcept;
    bool pin(SampleSlot* slot, const PreparedSample* sample) noexcept;
    static void release_pin(SampleSlot* slot) noexcept;
    void reclaim_idle() noexcept;
    std::size_t live_slot_pin_count() const noexcept;
    std::size_t outstanding_prepare_job_count() const noexcept;
    std::string catalog_version() const;
    std::string catalog_json() const;

    std::size_t cached_asset_count() const noexcept;
    std::size_t cached_pcm_bytes() const noexcept;
    // Call only after the audio callback and every prepared-sample lease stop using the cache.
    void clear() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace skotel
