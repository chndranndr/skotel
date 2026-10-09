#include "quickjs_session.h"

#include "skotel/sample_assets.h"

#include <quickjs.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <thread>
#include <unordered_map>
#include <string_view>

namespace skotel {
namespace {

constexpr std::size_t kQuickJsMemoryLimit = 64U * 1024U * 1024U;
constexpr std::size_t kMaxBundleBytes = 32U * 1024U * 1024U;
constexpr std::size_t kMaxSourceBytes = 1U * 1024U * 1024U;
constexpr double kMaxCps = 64.0;
constexpr double kMaxSafeGeneration = 9007199254740991.0;
constexpr auto kTrustedBundleBudget = std::chrono::seconds(5);
constexpr auto kUntrustedOperationBudget = std::chrono::milliseconds(750);
constexpr std::size_t kQuickJsStackLimit = 512U * 1024U;

struct QuickJsInterruptBudget {
    std::chrono::steady_clock::time_point deadline{};
    bool armed = false;
};

class OperationScope final {
public:
    OperationScope(QuickJsInterruptBudget& budget, std::chrono::steady_clock::duration duration)
        : budget_(budget) {
        budget_.deadline = std::chrono::steady_clock::now() + duration;
        budget_.armed = true;
    }

    ~OperationScope() {
        budget_.armed = false;
    }

    OperationScope(const OperationScope&) = delete;
    OperationScope& operator=(const OperationScope&) = delete;

private:
    QuickJsInterruptBudget& budget_;
};

int interrupt_handler(JSRuntime*, void* opaque) {
    const auto* budget = static_cast<const QuickJsInterruptBudget*>(opaque);
    return budget->armed && std::chrono::steady_clock::now() >= budget->deadline ? 1 : 0;
}

std::string exception_text(JSContext* context, const char* fallback) {
    JSValue exception = JS_GetException(context);
    const char* message = JS_ToCString(context, exception);
    std::string result = message != nullptr ? message : fallback;
    if (message != nullptr) {
        JS_FreeCString(context, message);
    }
    JS_FreeValue(context, exception);
    return result;
}

bool is_allowed_key(std::string_view key, const char* const* allowed, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        if (key == allowed[i]) {
            return true;
        }
    }
    return false;
}

bool validate_keys(
    JSContext* context,
    JSValueConst object,
    const char* const* allowed,
    std::size_t allowed_count,
    std::string& error) {
    JSPropertyEnum* properties = nullptr;
    std::uint32_t property_count = 0;
    if (JS_GetOwnPropertyNames(
            context,
            &properties,
            &property_count,
            object,
            JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
        error = exception_text(context, "could not inspect event properties");
        return false;
    }

    bool valid = true;
    for (std::uint32_t i = 0; i < property_count; ++i) {
        const char* key = JS_AtomToCString(context, properties[i].atom);
        if (key == nullptr) {
            error = exception_text(context, "could not read event property name");
            valid = false;
            break;
        }
        if (!is_allowed_key(key, allowed, allowed_count)) {
            error = "unsupported audio parameter '" + std::string(key) + "'";
            JS_FreeCString(context, key);
            valid = false;
            break;
        }
        JS_FreeCString(context, key);
    }
    JS_FreePropertyEnum(context, properties, property_count);
    return valid;
}

bool get_required_number(JSContext* context, JSValueConst object, const char* name, double& value, std::string& error) {
    JSValue property = JS_GetPropertyStr(context, object, name);
    if (JS_IsException(property)) {
        error = exception_text(context, "could not read numeric event field");
        return false;
    }
    if (!JS_IsNumber(property) || JS_ToFloat64(context, &value, property) < 0 || !std::isfinite(value)) {
        JS_FreeValue(context, property);
        error = std::string("event field '") + name + "' must be a finite number";
        return false;
    }
    JS_FreeValue(context, property);
    return true;
}

bool get_optional_number(
    JSContext* context,
    JSValueConst object,
    const char* name,
    bool& present,
    double& value,
    std::string& error) {
    present = false;
    JSValue property = JS_GetPropertyStr(context, object, name);
    if (JS_IsException(property)) {
        error = exception_text(context, "could not read optional event field");
        return false;
    }
    if (JS_IsUndefined(property)) {
        JS_FreeValue(context, property);
        return true;
    }
    present = true;
    if (!JS_IsNumber(property) || JS_ToFloat64(context, &value, property) < 0 || !std::isfinite(value)) {
        JS_FreeValue(context, property);
        error = std::string("event field '") + name + "' must be a finite number";
        return false;
    }
    JS_FreeValue(context, property);
    return true;
}
bool get_optional_number_nullish(
    JSContext* context,
    JSValueConst object,
    const char* name,
    bool& present,
    double& value,
    std::string& error) {
    present = false;
    JSValue property = JS_GetPropertyStr(context, object, name);
    if (JS_IsException(property)) {
        error = exception_text(context, "could not read optional event field");
        return false;
    }
    if (JS_IsUndefined(property) || JS_IsNull(property)) {
        JS_FreeValue(context, property);
        return true;
    }
    present = true;
    if (!JS_IsNumber(property) || JS_ToFloat64(context, &value, property) < 0 || !std::isfinite(value)) {
        JS_FreeValue(context, property);
        error = std::string("event field '") + name + "' must be a finite number";
        return false;
    }
    JS_FreeValue(context, property);
    return true;
}

bool get_optional_truthy(
    JSContext* context,
    JSValueConst object,
    const char* name,
    bool& present,
    bool& value,
    std::string& error) {
    present = false;
    JSValue property = JS_GetPropertyStr(context, object, name);
    if (JS_IsException(property)) {
        error = exception_text(context, "could not read optional event field");
        return false;
    }
    if (JS_IsUndefined(property) || JS_IsNull(property)) {
        JS_FreeValue(context, property);
        return true;
    }
    present = true;
    value = JS_ToBool(context, property) != 0;
    JS_FreeValue(context, property);
    return true;
}

bool get_optional_string(
    JSContext* context,
    JSValueConst object,
    const char* name,
    bool& present,
    std::string& value,
    std::string& error) {
    present = false;
    JSValue property = JS_GetPropertyStr(context, object, name);
    if (JS_IsException(property)) {
        error = exception_text(context, "could not read optional event field");
        return false;
    }
    if (JS_IsUndefined(property)) {
        JS_FreeValue(context, property);
        return true;
    }
    present = true;
    if (!JS_IsString(property)) {
        JS_FreeValue(context, property);
        error = std::string("event field '") + name + "' must be a string";
        return false;
    }
    const char* text = JS_ToCString(context, property);
    if (text == nullptr) {
        JS_FreeValue(context, property);
        error = exception_text(context, "could not read event string");
        return false;
    }
    value = text;
    JS_FreeCString(context, text);
    JS_FreeValue(context, property);
    return true;
}

bool get_optional_note_value(
    JSContext* context,
    JSValueConst object,
    bool& present,
    bool& valid,
    bool& numeric,
    double& midi,
    std::string& note,
    std::string& error) {
    present = false;
    valid = true;
    numeric = false;
    JSValue property = JS_GetPropertyStr(context, object, "note");
    if (JS_IsException(property)) {
        error = exception_text(context, "could not read optional note");
        return false;
    }
    if (JS_IsUndefined(property)) {
        JS_FreeValue(context, property);
        return true;
    }
    present = true;
    if (JS_IsString(property)) {
        const char* text = JS_ToCString(context, property);
        if (text == nullptr) {
            JS_FreeValue(context, property);
            error = exception_text(context, "could not read note string");
            return false;
        }
        note = text;
        JS_FreeCString(context, text);
    } else if (JS_IsNumber(property)) {
        numeric = true;
        valid = JS_ToFloat64(context, &midi, property) >= 0 && std::isfinite(midi);
    } else {
        valid = false;
    }
    JS_FreeValue(context, property);
    return true;
}

bool get_optional_selection_number(
    JSContext* context,
    JSValueConst object,
    double& value,
    std::string& error) {
    JSValue property = JS_GetPropertyStr(context, object, "n");
    if (JS_IsException(property)) {
        error = exception_text(context, "could not read sample selection index");
        return false;
    }
    if (JS_IsUndefined(property) || JS_IsNull(property)) {
        JS_FreeValue(context, property);
        value = 0.0;
        return true;
    }
    const int converted = JS_ToFloat64(context, &value, property);
    JS_FreeValue(context, property);
    if (converted < 0) {
        error = exception_text(context, "could not convert sample selection index");
        return false;
    }
    if (std::isnan(value)) {
        value = 0.0;
        return true;
    }
    if (!std::isfinite(value)) {
        error = "event field 'n' must not be infinite";
        return false;
    }
    return true;
}

bool get_optional_array(JSContext* context, JSValueConst object, const char* name, std::string& error) {
    JSValue property = JS_GetPropertyStr(context, object, name);
    if (JS_IsException(property)) {
        error = exception_text(context, "could not read locations");
        return false;
    }
    if (!JS_IsUndefined(property) && !JS_IsArray(property)) {
        JS_FreeValue(context, property);
        error = "event field 'locations' must be an array";
        return false;
    }
    JS_FreeValue(context, property);
    return true;
}

std::string lower_ascii(std::string value) {
    for (char& character : value) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return value;
}

bool parse_waveform(const std::string& name, Waveform& waveform, std::string& error) {
    const std::string normalized = lower_ascii(name);
    if (normalized == "sine" || normalized == "sin") {
        waveform = Waveform::Sine;
        return true;
    }
    if (normalized == "saw" || normalized == "sawtooth") {
        waveform = Waveform::Saw;
        return true;
    }
    if (normalized == "square" || normalized == "sqr") {
        waveform = Waveform::Square;
        return true;
    }
    if (normalized == "triangle" || normalized == "tri") {
        waveform = Waveform::Triangle;
        return true;
    }
    error = "unsupported sound '" + name + "'; supported sounds are sine, sawtooth, square, triangle";
    return false;
}

bool parse_sample_note_midi(std::string_view note, double& midi) {
    if (note.empty()) {
        return false;
    }
    int semitone = 0;
    switch (note[0] >= 'A' && note[0] <= 'G' ? note[0] : static_cast<char>(note[0] - 'a' + 'A')) {
    case 'C': semitone = 0; break;
    case 'D': semitone = 2; break;
    case 'E': semitone = 4; break;
    case 'F': semitone = 5; break;
    case 'G': semitone = 7; break;
    case 'A': semitone = 9; break;
    case 'B': semitone = 11; break;
    default: return false;
    }
    std::size_t position = 1;
    while (position < note.size() &&
           (note[position] == '#' || note[position] == 'b' ||
            note[position] == 's' || note[position] == 'f')) {
        semitone += note[position] == '#' || note[position] == 's' ? 1 : -1;
        ++position;
    }
    long double octave = 3.0L;
    if (position < note.size()) {
        int sign = 1;
        if (note[position] == '-') {
            sign = -1;
            ++position;
        }
        if (position == note.size()) {
            return false;
        }
        octave = 0.0L;
        for (; position < note.size(); ++position) {
            const char digit = note[position];
            if (digit < '0' || digit > '9') {
                return false;
            }
            octave = octave * 10.0L + static_cast<long double>(digit - '0');
            if (!std::isfinite(octave)) {
                return false;
            }
        }
        octave *= sign;
    }
    const long double value = (octave + 1.0L) * 12.0L + static_cast<long double>(semitone);
    midi = static_cast<double>(value);
    return std::isfinite(value) && std::isfinite(midi);
}

bool normalize_sample_index(double value, std::size_t count, std::size_t& index, std::string& error) {
    if (count == 0 || !std::isfinite(value)) {
        error = "sample selection has no valid variants";
        return false;
    }
    const double rounded = std::floor(value + 0.5);
    double wrapped = std::fmod(rounded, static_cast<double>(count));
    if (!std::isfinite(wrapped)) {
        error = "sample selection index is not finite";
        return false;
    }
    if (wrapped < 0.0) {
        wrapped += static_cast<double>(count);
    }
    index = static_cast<std::size_t>(wrapped);
    return index < count;
}

bool resolve_sample_entry(
    SampleAssetStore& sample_assets,
    const std::string& alias,
    double selection,
    double target_midi,
    const SampleAssetEntry*& selected_entry,
    double& transpose,
    std::string& error) {
    const std::string normalized = lower_ascii(alias);
    const std::vector<SampleAssetEntry>* const variants = sample_assets.resolve_alias(normalized);
    if (variants == nullptr || variants->empty()) {
        error = "unsupported sample alias '" + alias + "'";
        return false;
    }

    const bool pitch_map = !variants->front().pitch_key.empty();
    std::string selected_pitch;
    double selected_pitch_midi = 36.0;
    if (pitch_map) {
        double closest_distance = std::numeric_limits<double>::infinity();
        for (const SampleAssetEntry& entry : *variants) {
            if (entry.pitch_key.empty() || entry.pitch_key.front() == '_') {
                continue;
            }
            double key_midi = 0.0;
            if (!parse_sample_note_midi(entry.pitch_key, key_midi)) {
                error = "sample pitch-map key '" + entry.pitch_key + "' is not a note";
                return false;
            }
            const double distance = std::abs(key_midi - target_midi);
            if (distance < closest_distance) {
                closest_distance = distance;
                selected_pitch = entry.pitch_key;
                selected_pitch_midi = key_midi;
            }
        }
        if (selected_pitch.empty()) {
            error = "sample pitch map '" + alias + "' has no playable pitch keys";
            return false;
        }
        transpose = target_midi - selected_pitch_midi;
    } else {
        transpose = target_midi - 36.0;
    }

    std::size_t variant_count = 0;
    for (const SampleAssetEntry& entry : *variants) {
        if (entry.pitch_key == selected_pitch) {
            ++variant_count;
        }
    }
    std::size_t variant_index = 0;
    if (!normalize_sample_index(selection, variant_count, variant_index, error)) {
        error = "sample alias '" + alias + "': " + error;
        return false;
    }
    const auto selected = std::find_if(
        variants->begin(),
        variants->end(),
        [&](const SampleAssetEntry& entry) {
            return entry.pitch_key == selected_pitch && entry.variant == variant_index;
        });
    if (selected == variants->end()) {
        error = "sample alias '" + alias + "' has no selected variant";
        return false;
    }
    selected_entry = &*selected;
    return true;
}

struct SampleEventIdentity final {
    bool present = false;
    std::string alias;
    const SampleAssetEntry* entry = nullptr;
};

bool read_sample_event_identity(
    JSContext* context,
    JSValueConst event,
    SampleAssetStore& sample_assets,
    SampleEventIdentity& identity,
    std::string& error) {
    identity = {};
    JSValue metadata = JS_GetPropertyStr(context, event, "__skotelSample");
    if (JS_IsException(metadata)) {
        error = exception_text(context, "could not read sample event identity");
        return false;
    }
    if (JS_IsUndefined(metadata) || JS_IsNull(metadata)) {
        JS_FreeValue(context, metadata);
        return true;
    }
    identity.present = true;
    if (!JS_IsObject(metadata)) {
        JS_FreeValue(context, metadata);
        error = "sample event identity must be an object";
        return false;
    }

    std::string native_alias;
    std::string source_reference;
    std::string map_name;
    std::string base_reference;
    std::string relative_path;
    std::string pitch_key;
    bool has_alias = false;
    bool has_native_alias = false;
    bool has_source = false;
    bool has_map = false;
    bool has_base = false;
    bool has_path = false;
    bool has_pitch = false;
    bool has_variant = false;
    double variant_number = 0.0;
    const bool fields_ok =
        get_optional_string(context, metadata, "alias", has_alias, identity.alias, error) &&
        get_optional_string(context, metadata, "nativeAlias", has_native_alias, native_alias, error) &&
        get_optional_string(context, metadata, "sourceReference", has_source, source_reference, error) &&
        get_optional_string(context, metadata, "mapName", has_map, map_name, error) &&
        get_optional_string(context, metadata, "baseReference", has_base, base_reference, error) &&
        get_optional_string(context, metadata, "relativePath", has_path, relative_path, error) &&
        get_optional_string(context, metadata, "pitchKey", has_pitch, pitch_key, error) &&
        get_optional_number(context, metadata, "variant", has_variant, variant_number, error);
    JS_FreeValue(context, metadata);
    if (!fields_ok) {
        return false;
    }
    if (!has_alias || !has_native_alias || !has_source || !has_map || !has_base || !has_path || !has_pitch || !has_variant ||
        variant_number < 0.0 || variant_number > static_cast<double>(std::numeric_limits<std::uint32_t>::max()) ||
        std::floor(variant_number) != variant_number) {
        error = "sample event identity is incomplete or has an invalid variant";
        return false;
    }

    const auto variant = static_cast<std::uint32_t>(variant_number);
    const SampleAssetEntry* const entry = sample_assets.resolve_variant(native_alias, variant, pitch_key);
    if (entry == nullptr) {
        error = "sample event references an asset outside the frozen local catalog";
        return false;
    }
    const std::string raw_map = entry->effective_base_reference + "strudel.json";
    const std::string github_raw_map = github_http_identity(entry->lookup_reference);
    const bool source_matches = source_reference.empty() || source_reference == entry->original_reference ||
        source_reference == entry->lookup_reference || source_reference == raw_map ||
        (!github_raw_map.empty() && source_reference == github_raw_map);
    const bool base_matches = base_reference.empty() || base_reference == entry->original_base_reference ||
        base_reference == entry->effective_base_reference;
    if (entry->map_name != map_name || entry->upstream_map != native_alias ||
        entry->relative_path != relative_path || !source_matches || !base_matches) {
        error = "sample event source path does not match the frozen local catalog";
        return false;
    }
    identity.entry = entry;
    return true;
}

bool parse_note(std::string_view note, double& frequency) {
    if (note.size() < 2) {
        return false;
    }

    int semitone = 0;
    switch (note[0] >= 'A' && note[0] <= 'G' ? note[0] : static_cast<char>(note[0] - 'a' + 'A')) {
    case 'C': semitone = 0; break;
    case 'D': semitone = 2; break;
    case 'E': semitone = 4; break;
    case 'F': semitone = 5; break;
    case 'G': semitone = 7; break;
    case 'A': semitone = 9; break;
    case 'B': semitone = 11; break;
    default: return false;
    }

    std::size_t position = 1;
    if (position < note.size() && (note[position] == '#' || note[position] == 'b')) {
        semitone += note[position] == '#' ? 1 : -1;
        ++position;
    }
    if (position >= note.size()) {
        return false;
    }

    int sign = 1;
    if (note[position] == '-') {
        sign = -1;
        ++position;
    }
    if (position >= note.size()) {
        return false;
    }
    int octave = 0;
    for (; position < note.size(); ++position) {
        const char digit = note[position];
        if (digit < '0' || digit > '9') {
            return false;
        }
        octave = octave * 10 + (digit - '0');
        if (octave > 20) {
            return false;
        }
    }
    octave *= sign;
    const int midi = (octave + 1) * 12 + semitone;
    if (midi < 0 || midi > 127) {
        return false;
    }
    frequency = 440.0 * std::pow(2.0, (static_cast<double>(midi) - 69.0) / 12.0);
    return std::isfinite(frequency) && frequency > 0.0 && frequency <= 24000.0;
}

bool parse_cycle_event(
    JSContext* context,
    JSValueConst event,
    SampleAssetStore& sample_assets,
    CycleEvent& output,
    std::string& error) {
    output.sample = nullptr;
    output.sample_entry = nullptr;
    output.sample_slot = nullptr;
    output.query_order = 0;
    output.sample_offset_frames = 0.0;
    output.sample_duration_seconds = 0.0;
    output.playback_rate = 1.0;
    output.sample_reversed = false;
    output.sample_begin = 0.0;
    output.sample_end = 1.0;
    output.sample_speed = 1.0;
    output.sample_unit = SampleUnit::Unchanged;
    output.sample_hold_duration_cycles = 0.0;
    output.sample_loop_begin = 0.0;
    output.sample_loop_end = 1.0;
    output.sample_attack_seconds = 0.001;
    output.sample_decay_seconds = 0.001;
    output.sample_sustain = 1.0;
    output.sample_release_seconds = 0.01;
    output.sample_nudge_seconds = 0.0;
    output.sample_cut_group = 0.0;
    output.sample_natural_duration = true;
    output.sample_loop = false;
    output.sample_has_cut = false;

    if (!JS_IsObject(event)) {
        error = "query returned a non-object event";
        return false;
    }
    static constexpr const char* kEventKeys[] = {
        "begin", "end", "wholeBegin", "wholeEnd", "value", "locations",
    };
    if (!validate_keys(context, event, kEventKeys, sizeof(kEventKeys) / sizeof(kEventKeys[0]), error)) {
        return false;
    }

    double whole_begin = 0.0;
    double whole_end = 0.0;
    if (!get_required_number(context, event, "begin", output.begin, error) ||
        !get_required_number(context, event, "end", output.end, error) ||
        !get_required_number(context, event, "wholeBegin", whole_begin, error) ||
        !get_required_number(context, event, "wholeEnd", whole_end, error)) {
        return false;
    }
    if (!(whole_begin <= output.begin && output.begin < output.end && output.end <= whole_end)) {
        error = "query returned an event with invalid cycle bounds";
        return false;
    }
    if (!get_optional_array(context, event, "locations", error)) {
        return false;
    }

    JSValue value = JS_GetPropertyStr(context, event, "value");
    if (JS_IsException(value)) {
        error = exception_text(context, "could not read event value");
        return false;
    }
    if (!JS_IsObject(value)) {
        JS_FreeValue(context, value);
        error = "event field 'value' must be an object";
        return false;
    }
    static constexpr const char* kValueKeys[] = {
        "note", "freq", "gain", "sound", "s", "n", "bank", "speed", "unit", "begin", "end",
        "loop", "loopBegin", "loopEnd", "duration", "clip", "attack", "decay", "sustain",
        "release", "cut", "nudge", "velocity", "_slices",
    };
    if (!validate_keys(context, value, kValueKeys, sizeof(kValueKeys) / sizeof(kValueKeys[0]), error)) {
        JS_FreeValue(context, value);
        return false;
    }

    bool has_note = false;
    bool valid_note = true;
    bool note_is_number = false;
    bool has_freq = false;
    bool has_gain = false;
    bool has_sound = false;
    bool has_alias = false;
    bool has_bank = false;
    bool has_unit = false;
    bool has_speed = false;
    bool has_region_begin = false;
    bool has_region_end = false;
    bool has_attack = false;
    bool has_decay = false;
    bool has_sustain = false;
    bool has_release = false;
    bool has_clip = false;
    bool has_duration = false;
    bool has_loop = false;
    bool loop = false;
    bool has_loop_begin = false;
    bool has_loop_end = false;
    bool has_cut = false;
    bool has_nudge = false;
    bool has_velocity = false;
    std::string note;
    std::string sound;
    std::string sound_alias;
    std::string bank;
    std::string unit;
    double note_midi = 0.0;
    double frequency = 0.0;
    double gain = 0.25;
    double selection = 0.0;
    double speed = 1.0;
    double region_begin = 0.0;
    double region_end = 1.0;
    double attack = 0.001;
    double decay = 0.001;
    double sustain = 1.0;
    double release = 0.01;
    double clip = 1.0;
    double duration = 0.0;
    double loop_begin = 0.0;
    double loop_end = 1.0;
    double cut = 0.0;
    double nudge = 0.0;
    double velocity = 1.0;

    SampleEventIdentity sample_identity;
    if (!read_sample_event_identity(context, event, sample_assets, sample_identity, error)) {
        JS_FreeValue(context, value);
        return false;
    }

    const bool fields_ok =
        get_optional_note_value(
            context, value, has_note, valid_note, note_is_number, note_midi, note, error) &&
        get_optional_number(context, value, "freq", has_freq, frequency, error) &&
        get_optional_number(context, value, "gain", has_gain, gain, error) &&
        get_optional_string(context, value, "sound", has_sound, sound, error) &&
        get_optional_string(context, value, "s", has_alias, sound_alias, error) &&
        get_optional_string(context, value, "bank", has_bank, bank, error) &&
        get_optional_string(context, value, "unit", has_unit, unit, error) &&
        get_optional_number(context, value, "speed", has_speed, speed, error) &&
        get_optional_number(context, value, "begin", has_region_begin, region_begin, error) &&
        get_optional_number(context, value, "end", has_region_end, region_end, error) &&
        get_optional_number_nullish(context, value, "attack", has_attack, attack, error) &&
        get_optional_number_nullish(context, value, "decay", has_decay, decay, error) &&
        get_optional_number_nullish(context, value, "sustain", has_sustain, sustain, error) &&
        get_optional_number_nullish(context, value, "release", has_release, release, error) &&
        get_optional_number_nullish(context, value, "clip", has_clip, clip, error) &&
        get_optional_number_nullish(context, value, "duration", has_duration, duration, error) &&
        get_optional_truthy(context, value, "loop", has_loop, loop, error) &&
        get_optional_number_nullish(context, value, "loopBegin", has_loop_begin, loop_begin, error) &&
        get_optional_number_nullish(context, value, "loopEnd", has_loop_end, loop_end, error) &&
        get_optional_number_nullish(context, value, "cut", has_cut, cut, error) &&
        get_optional_number_nullish(context, value, "nudge", has_nudge, nudge, error) &&
        get_optional_number_nullish(context, value, "velocity", has_velocity, velocity, error);
    const bool selection_ok = fields_ok &&
        (!(has_sound || has_alias) || speed == 0.0 ||
         get_optional_selection_number(context, value, selection, error));
    if (!selection_ok) {
        JS_FreeValue(context, value);
        return false;
    }
    JS_FreeValue(context, value);

    if (has_sound && has_alias && lower_ascii(sound) != lower_ascii(sound_alias)) {
        error = "event sound and s disagree";
        return false;
    }
    const bool has_name = has_sound || has_alias;
    const std::string& name = has_alias ? sound_alias : sound;
    std::string resolved_alias;
    if (has_name) {
        resolved_alias = lower_ascii(name);
        if (has_bank && !bank.empty()) {
            resolved_alias = lower_ascii(bank) + "_" + resolved_alias;
        }
    }
    const std::vector<SampleAssetEntry>* const mapped_samples =
        has_name ? sample_assets.resolve_alias(resolved_alias) : nullptr;
    if ((mapped_samples != nullptr || sample_identity.present) && speed == 0.0) {
        output.frequency = 0.0;
        output.gain = 0.0F;
    } else if (mapped_samples != nullptr || sample_identity.present) {
        if (!has_gain) {
            gain = 0.8;
        }
        double target_midi = 36.0;
        if (has_freq) {
            if (frequency <= 0.0) {
                error = "sample event field 'freq' must be positive";
                return false;
            }
            target_midi = 69.0 + 12.0 * std::log2(frequency / 440.0);
        } else if (has_note) {
            if (!valid_note) {
                error = "sample event field 'note' must be a finite MIDI number or note string";
                return false;
            }
            if (note_is_number) {
                target_midi = note_midi;
            } else if (!parse_sample_note_midi(note, target_midi)) {
                error = "unsupported sample note '" + note + "'";
                return false;
            }
        }
        if (!std::isfinite(target_midi)) {
            error = "sample pitch must resolve to a finite MIDI value";
            return false;
        }
        double transpose = 0.0;
        const SampleAssetEntry* selected_entry = sample_identity.entry;
        if (sample_identity.present) {
            if (sample_identity.alias != name) {
                error = "sample event alias does not match its registration";
                return false;
            }
            if (!selected_entry->pitch_key.empty() && selected_entry->pitch_key.front() != '_') {
                double pitch_midi = 0.0;
                if (!parse_sample_note_midi(selected_entry->pitch_key, pitch_midi)) {
                    error = "sample pitch-map key '" + selected_entry->pitch_key + "' is not a note";
                    return false;
                }
                transpose = target_midi - pitch_midi;
            } else {
                transpose = target_midi - 36.0;
            }
        } else if (!resolve_sample_entry(
                       sample_assets, resolved_alias, selection, target_midi, selected_entry, transpose, error)) {
            return false;
        }
        if (region_begin < 0.0 || region_end < region_begin) {
            error = "sample region requires begin >= 0 and end >= begin";
            return false;
        }
        double playback_rate = speed == 0.0
            ? 0.0
            : std::abs(speed) * std::pow(2.0, transpose / 12.0);
        if (!std::isfinite(playback_rate) || (speed != 0.0 && playback_rate <= 0.0)) {
            error = "sample playback rate is outside the supported finite range";
            return false;
        }
        output.sample_entry = selected_entry;
        output.sample_slot = selected_entry->slot.get();
        if (output.sample_entry == nullptr || output.sample_slot == nullptr) {
            error = "sample catalog entry has no stable PCM slot";
            return false;
        }
        output.playback_rate = playback_rate;
        output.sample_begin = region_begin;
        output.sample_end = region_end;
        output.sample_speed = speed;
        output.sample_unit = unit == "c" ? SampleUnit::Cycles : SampleUnit::Unchanged;
        output.sample_reversed = speed < 0.0;
        output.sample_offset_frames = region_begin;
        if (!std::isfinite(output.sample_offset_frames)) {
            error = "sample region offset is outside the supported range";
            return false;
        }
        if (loop && (!(loop_begin >= 0.0 && loop_begin < loop_end && loop_end <= 1.0))) {
            error = "sample loop requires 0 <= loopBegin < loopEnd <= 1";
            return false;
        }
        if ((has_clip && clip < 0.0) || (has_duration && duration < 0.0)) {
            error = "sample clip and duration must not be negative";
            return false;
        }
        if (!has_attack && !has_decay && !has_sustain && !has_release) {
            attack = 0.001;
            decay = 0.001;
            sustain = 1.0;
            release = 0.01;
        } else {
            attack = std::max(attack, 0.001);
            decay = std::max(decay, 0.001);
            if (!has_sustain) {
                sustain = (has_attack && !has_decay) || (!has_attack && !has_decay) ? 1.0 : 0.001;
            }
            sustain = std::min(sustain, 1.0);
            release = std::max(release, 0.01);
        }
        const double sample_gain = gain * velocity;
        const double hold_cycles =
            (has_duration ? duration : whole_end - whole_begin) * (has_clip ? clip : 1.0);
        if (!std::isfinite(sample_gain) ||
            std::abs(sample_gain) > static_cast<double>(std::numeric_limits<float>::max()) ||
            !std::isfinite(hold_cycles) || hold_cycles < 0.0 ||
            !std::isfinite(attack) || !std::isfinite(decay) ||
            !std::isfinite(sustain) || !std::isfinite(release)) {
            error = "sample parameters are outside the supported finite range";
            return false;
        }
        output.sample_hold_duration_cycles = hold_cycles;
        output.sample_loop_begin = loop_begin;
        output.sample_loop_end = loop_end;
        output.sample_attack_seconds = attack;
        output.sample_decay_seconds = decay;
        output.sample_sustain = sustain;
        output.sample_release_seconds = release;
        output.sample_nudge_seconds = nudge;
        output.sample_cut_group = cut;
        output.sample_natural_duration = !has_clip && !has_loop && !has_release;
        output.sample_loop = loop;
        output.sample_has_cut = has_cut;
        output.frequency = 0.0;
        output.gain = static_cast<float>(sample_gain);
        output.waveform = Waveform::Sine;
    } else {
        const bool sampler_controls =
            has_attack || has_decay || has_sustain || has_release || has_clip || has_duration ||
            has_loop || has_loop_begin || has_loop_end || has_cut || has_nudge || has_velocity;
        if (has_name && (has_bank && !bank.empty() || has_speed || has_unit ||
                         has_region_begin || has_region_end || sampler_controls)) {
            error = "unsupported sample alias '" + resolved_alias + "'";
            return false;
        }
        if (has_speed || has_unit || has_region_begin || has_region_end || sampler_controls) {
            error = "sample playback controls require a prepared sample alias";
            return false;
        }
        if (!has_note && !has_freq) {
            error = has_name
                ? "unsupported sample alias '" + resolved_alias + "'"
                : "event value needs a note, freq, or sample alias";
            return false;
        }
        if (has_note && !valid_note) {
            error = "event field 'note' must be a MIDI number or note string";
            return false;
        }
        double note_frequency = 0.0;
        if (has_note) {
            if (note_is_number) {
                if (note_midi < 0.0 || note_midi > 127.0 || std::floor(note_midi) != note_midi) {
                    error = "event field 'note' must be a MIDI integer in [0, 127] or a note string";
                    return false;
                }
                note_frequency = 440.0 * std::pow(2.0, (note_midi - 69.0) / 12.0);
            } else if (!parse_note(note, note_frequency)) {
                error = "unsupported note '" + note + "'";
                return false;
            }
        }
        if (has_freq && (frequency <= 0.0 || frequency > 24000.0)) {
            error = "event field 'freq' must be in (0, 24000] Hz";
            return false;
        }
        if (has_note && has_freq &&
            std::abs(note_frequency - frequency) > std::max(1.0, note_frequency) * 0.01) {
            error = "event note and freq disagree";
            return false;
        }
        output.frequency = has_freq ? frequency : note_frequency;
        if (has_gain && (gain < 0.0 || gain > 1.0)) {
            error = "event field 'gain' must be in [0, 1]";
            return false;
        }
        output.gain = static_cast<float>(gain);

        Waveform waveform = Waveform::Sine;
        if (has_name && !parse_waveform(name, waveform, error)) {
            return false;
        }
        output.waveform = waveform;
    }

    // Cycle bounds remain whole-event timing; sample-region positions are
    // carried separately and never replace these musical coordinates.
    output.end = whole_end;
    if (!std::isfinite(output.end) || output.end <= output.begin) {
        error = "event wholeEnd must be after begin";
        return false;
    }
    return true;
}

} // namespace

struct QuickJsContextState final {
    struct PendingSample final {
        SamplePrepareTicket ticket;
        JSValue resolve = JS_UNDEFINED;
        JSValue reject = JS_UNDEFINED;
    };

    SampleAssetStore* sample_assets = nullptr;
    SamplePrepareScope scope;
    std::unordered_map<std::uint64_t, PendingSample> pending;
};

namespace {

JSValue prepare_sample_callback(JSContext* context, JSValueConst, int argc, JSValueConst* argv) {
    auto* const state = static_cast<QuickJsContextState*>(JS_GetContextOpaque(context));
    if (state == nullptr || state->sample_assets == nullptr) {
        return JS_ThrowInternalError(context, "sample preparation service is unavailable");
    }
    if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsNumber(argv[1]) ||
        (argc > 2 && !JS_IsString(argv[2]))) {
        return JS_ThrowTypeError(context, "prepareSample expects alias, variant, and optional pitch key");
    }
    const char* alias_text = JS_ToCString(context, argv[0]);
    if (alias_text == nullptr) {
        return JS_EXCEPTION;
    }
    const std::string alias(alias_text);
    JS_FreeCString(context, alias_text);
    double variant_number = 0.0;
    if (JS_ToFloat64(context, &variant_number, argv[1]) < 0 || !std::isfinite(variant_number) ||
        variant_number < 0.0 || variant_number > static_cast<double>(std::numeric_limits<std::uint32_t>::max()) ||
        std::floor(variant_number) != variant_number) {
        return JS_ThrowTypeError(context, "sample variant must be a non-negative integer");
    }
    std::string pitch_key;
    if (argc > 2) {
        const char* pitch_text = JS_ToCString(context, argv[2]);
        if (pitch_text == nullptr) {
            return JS_EXCEPTION;
        }
        pitch_key.assign(pitch_text);
        JS_FreeCString(context, pitch_text);
    }

    JSValue resolvers[2]{JS_UNDEFINED, JS_UNDEFINED};
    JSValue promise = JS_NewPromiseCapability(context, resolvers);
    if (JS_IsException(promise)) {
        JS_FreeValue(context, resolvers[0]);
        JS_FreeValue(context, resolvers[1]);
        return JS_EXCEPTION;
    }
    SamplePrepareTicket ticket;
    std::string submit_error;
    if (!state->sample_assets->submit_prepare_variant(
            alias,
            static_cast<std::uint32_t>(variant_number),
            pitch_key,
            state->scope,
            ticket,
            submit_error)) {
        JSValue rejection = JS_NewStringLen(context, submit_error.data(), submit_error.size());
        JSValue rejected = JS_Call(context, resolvers[1], JS_UNDEFINED, 1, &rejection);
        const bool reject_failed = JS_IsException(rejected);
        JS_FreeValue(context, rejection);
        JS_FreeValue(context, rejected);
        JS_FreeValue(context, resolvers[0]);
        JS_FreeValue(context, resolvers[1]);
        if (reject_failed) {
            JS_FreeValue(context, promise);
            return JS_EXCEPTION;
        }
        return promise;
    }

    try {
        QuickJsContextState::PendingSample pending;
        pending.ticket = ticket;
        pending.resolve = resolvers[0];
        pending.reject = resolvers[1];
        state->pending.emplace(pending.ticket.job_id, std::move(pending));
    } catch (const std::bad_alloc&) {
        state->sample_assets->cancel_prepare(ticket);
        JS_FreeValue(context, resolvers[0]);
        JS_FreeValue(context, resolvers[1]);
        JS_FreeValue(context, promise);
        return JS_ThrowInternalError(context, "sample preparation resolver capacity is full");
    }
    return promise;
}

void cancel_pending_sample_jobs(JSContext* context, QuickJsContextState& state) noexcept {
    for (auto& item : state.pending) {
        state.sample_assets->cancel_prepare(item.second.ticket);
        JS_FreeValue(context, item.second.resolve);
        JS_FreeValue(context, item.second.reject);
    }
    state.pending.clear();
}

bool resolve_completed_sample_jobs(JSContext* context, QuickJsContextState& state, std::string& error) {
    for (auto item = state.pending.begin(); item != state.pending.end();) {
        SamplePrepareCompletion completion;
        if (!state.sample_assets->take_prepare(item->second.ticket, completion)) {
            ++item;
            continue;
        }
        const bool scope_matches = completion.job_id == item->second.ticket.job_id &&
            completion.scope.request_id == item->second.ticket.scope.request_id &&
            completion.scope.generation == item->second.ticket.scope.generation &&
            completion.scope.catalog_version == item->second.ticket.scope.catalog_version &&
            completion.scope.pause_epoch == item->second.ticket.scope.pause_epoch;
        JSValue argument = JS_UNDEFINED;
        JSValue resolver = item->second.resolve;
        if (!scope_matches || completion.result.sample == nullptr) {
            const std::string message = scope_matches
                ? completion.result.error
                : std::string("stale sample preparation completion was rejected");
            argument = JS_NewStringLen(context, message.data(), message.size());
            resolver = item->second.reject;
        } else {
            const double duration = static_cast<double>(completion.result.sample->frame_count) /
                static_cast<double>(kAudioSampleRate);
            argument = JS_NewFloat64(context, duration);
        }
        JSValue settled = JS_Call(context, resolver, JS_UNDEFINED, 1, &argument);
        JS_FreeValue(context, argument);
        JS_FreeValue(context, item->second.resolve);
        JS_FreeValue(context, item->second.reject);
        item = state.pending.erase(item);
        if (JS_IsException(settled)) {
            error = exception_text(context, "sample preparation Promise settlement failed");
            return false;
        }
        JS_FreeValue(context, settled);
    }
    return true;
}

bool pump_update_promise(
    JSContext* context,
    JSRuntime* runtime,
    QuickJsInterruptBudget& budget,
    QuickJsContextState& state,
    JSValueConst promise,
    const std::function<bool()>& cancelled,
    std::string& error) {
    while (JS_PromiseState(context, promise) == JS_PROMISE_PENDING) {
        for (;;) {
            JSContext* job_context = context;
            const int jobs = JS_ExecutePendingJob(runtime, &job_context);
            if (jobs < 0) {
                error = exception_text(job_context != nullptr ? job_context : context,
                                       "QuickJS Update job rejected");
                cancel_pending_sample_jobs(context, state);
                return false;
            }
            if (jobs == 0) {
                break;
            }
        }
        if (!resolve_completed_sample_jobs(context, state, error)) {
            cancel_pending_sample_jobs(context, state);
            return false;
        }
        if (JS_PromiseState(context, promise) != JS_PROMISE_PENDING) {
            break;
        }
        if (cancelled && cancelled()) {
            error = "candidate update cancelled while waiting for sample preparation";
            cancel_pending_sample_jobs(context, state);
            return false;
        }
        const auto now = std::chrono::steady_clock::now();
        if (budget.armed && now >= budget.deadline) {
            error = "sample preparation exceeded the 750 ms Update budget";
            cancel_pending_sample_jobs(context, state);
            return false;
        }
        const auto remaining = budget.armed ? budget.deadline - now : std::chrono::milliseconds(5);
        const auto wait = std::min(
            std::chrono::duration_cast<std::chrono::milliseconds>(remaining), std::chrono::milliseconds(5));
        if (!state.pending.empty()) {
            state.sample_assets->wait_prepare(state.pending.begin()->second.ticket, wait);
        } else {
            std::this_thread::sleep_for(wait);
        }
    }
    if (JS_PromiseState(context, promise) == JS_PROMISE_REJECTED) {
        JSValue rejection = JS_PromiseResult(context, promise);
        JS_Throw(context, rejection);
        error = exception_text(context, "skotel.update Promise rejected");
        return false;
    }
    return true;
}

} // namespace

struct QuickJsSession::InterruptBudget final : QuickJsInterruptBudget {};

QuickJsSession::QuickJsSession(SampleAssetStore& sample_assets)
    : budget_(std::make_unique<InterruptBudget>()),
      context_state_(std::make_unique<QuickJsContextState>()),
      sample_assets_(&sample_assets) {
    context_state_->sample_assets = &sample_assets;
    runtime_ = JS_NewRuntime();
    if (runtime_ == nullptr) {
        return;
    }
    JS_SetMemoryLimit(runtime_, kQuickJsMemoryLimit);
    JS_SetMaxStackSize(runtime_, kQuickJsStackLimit);
    JS_SetCanBlock(runtime_, false);
    JS_SetInterruptHandler(runtime_, interrupt_handler, budget_.get());
    context_ = JS_NewContext(runtime_);
    if (context_ != nullptr) {
        JS_SetContextOpaque(context_, context_state_.get());
    }
}

QuickJsSession::~QuickJsSession() {
    if (context_ != nullptr && context_state_ != nullptr) {
        cancel_pending_sample_jobs(context_, *context_state_);
        context_state_.reset();
    }
    if (context_ != nullptr) {
        JS_FreeContext(context_);
    }
    if (runtime_ != nullptr) {
        JS_FreeRuntime(runtime_);
    }
}

void QuickJsSession::handoff_to_current_thread() noexcept {
    if (runtime_ != nullptr) {
        JS_UpdateStackTop(runtime_);
    }
}

std::unique_ptr<QuickJsSession> QuickJsSession::create(SampleAssetStore& sample_assets, std::string& error) {
    auto session = std::unique_ptr<QuickJsSession>(new QuickJsSession(sample_assets));
    if (session->runtime_ == nullptr || session->context_ == nullptr) {
        error = "could not create QuickJS runtime/context";
        return nullptr;
    }
    return session;
}

bool QuickJsSession::load_bundle(const std::string& bundle, std::string& error) {
    if (context_ == nullptr || bundle.empty()) {
        error = "runtime bundle is empty or QuickJS is unavailable";
        return false;
    }
    if (bundle.size() > kMaxBundleBytes) {
        error = "runtime bundle exceeds the 32 MiB QuickJS limit";
        return false;
    }
    // The bundle is trusted application input. Keep its bootstrap bounded,
    // but separate from the tighter budget used for user source and queries.
    OperationScope budget_scope(*budget_, kTrustedBundleBudget);
    JSValue global = JS_GetGlobalObject(context_);
    const std::string catalog_json = sample_assets_->catalog_json();
    JSValue catalog = JS_ParseJSON(context_, catalog_json.data(), catalog_json.size(), "<sample-catalog>");
    if (JS_IsException(catalog)) {
        JS_FreeValue(context_, global);
        error = exception_text(context_, "local sample catalog JSON is invalid");
        return false;
    }
    if (JS_SetPropertyStr(context_, global, "__skotelSampleCatalog", catalog) < 0) {
        JS_FreeValue(context_, global);
        error = exception_text(context_, "could not expose local sample catalog");
        return false;
    }
    JSValue prepare_sample = JS_NewCFunction(context_, prepare_sample_callback, "__skotelPrepareSample", 3);
    if (JS_IsException(prepare_sample) ||
        JS_SetPropertyStr(context_, global, "__skotelPrepareSample", prepare_sample) < 0) {
        JS_FreeValue(context_, global);
        error = exception_text(context_, "could not install the sample preparation bridge");
        return false;
    }
    JSValue result = JS_Eval(context_, bundle.data(), bundle.size(), "<skotel-runtime>", JS_EVAL_TYPE_GLOBAL);
    JS_FreeValue(context_, global);
    if (JS_IsException(result)) {
        error = exception_text(context_, "runtime bundle evaluation failed");
        return false;
    }
    JS_FreeValue(context_, result);

    global = JS_GetGlobalObject(context_);
    JSValue api = JS_GetPropertyStr(context_, global, "skotel");
    const bool valid = !JS_IsException(api) && JS_IsObject(api);
    if (!valid) {
        if (JS_IsException(api)) {
            error = exception_text(context_, "runtime bundle did not expose globalThis.skotel");
        } else {
            error = "runtime bundle must expose globalThis.skotel";
        }
    }
    JS_FreeValue(context_, api);
    JS_FreeValue(context_, global);
    if (!valid) {
        return false;
    }
    bundle_loaded_ = true;
    return true;
}

bool QuickJsSession::set_state(const SchedulerState& state, std::string& error) {
    if (!bundle_loaded_) {
        error = "runtime bundle is not loaded";
        return false;
    }
    if (!std::isfinite(state.cycle) || state.cycle < 0.0) {
        error = "scheduler cycle must be a finite non-negative number";
        return false;
    }
    if (!std::isfinite(state.cps) || state.cps <= 0.0 || state.cps > kMaxCps) {
        error = "scheduler cps must be in (0, 64] cycles per second";
        return false;
    }
    if (static_cast<double>(state.generation) > kMaxSafeGeneration) {
        error = "scheduler generation exceeds the JavaScript safe integer range";
        return false;
    }

    JSValue global = JS_GetGlobalObject(context_);
    JSValue setter = JS_GetPropertyStr(context_, global, "__skotelSetState");
    if (JS_IsException(setter) || !JS_IsFunction(context_, setter)) {
        if (JS_IsException(setter)) {
            error = exception_text(context_, "runtime scheduler state lookup failed");
        } else {
            error = "runtime bundle must expose __skotelSetState(state)";
        }
        JS_FreeValue(context_, setter);
        JS_FreeValue(context_, global);
        return false;
    }

    JSValue argument = JS_NewObject(context_);
    bool properties_ok = JS_SetPropertyStr(context_, argument, "cycle", JS_NewFloat64(context_, state.cycle)) >= 0;
    properties_ok = properties_ok &&
                    JS_SetPropertyStr(context_, argument, "cps", JS_NewFloat64(context_, state.cps)) >= 0;
    properties_ok = properties_ok &&
                    JS_SetPropertyStr(context_, argument, "started", JS_NewBool(context_, state.started)) >= 0;
    properties_ok = properties_ok &&
                    JS_SetPropertyStr(
                        context_,
                        argument,
                        "generation",
                        JS_NewFloat64(context_, static_cast<double>(state.generation))) >= 0;
    if (!properties_ok) {
        error = exception_text(context_, "could not create scheduler state snapshot");
        JS_FreeValue(context_, argument);
        JS_FreeValue(context_, setter);
        JS_FreeValue(context_, global);
        return false;
    }

    JSValue result = JS_Call(context_, setter, global, 1, &argument);
    JS_FreeValue(context_, argument);
    JS_FreeValue(context_, setter);
    JS_FreeValue(context_, global);
    if (JS_IsException(result)) {
        error = exception_text(context_, "runtime scheduler state rejected");
        return false;
    }
    JS_FreeValue(context_, result);
    return true;
}

bool QuickJsSession::update(
    const SchedulerState& state,
    const std::string& source,
    double& cps,
    std::string& error,
    std::uint64_t request_id,
    std::uint64_t pause_epoch,
    const std::function<bool()>& cancelled) {
    if (!set_state(state, error)) {
        return false;
    }
    if (!bundle_loaded_ || source.size() > kMaxSourceBytes) {
        error = bundle_loaded_ ? "source exceeds the 1 MiB update limit" : "runtime bundle is not loaded";
        return false;
    }

    OperationScope budget_scope(*budget_, kUntrustedOperationBudget);
    cancel_pending_sample_jobs(context_, *context_state_);
    context_state_->scope = SamplePrepareScope{
        request_id == 0 ? state.generation : request_id,
        state.generation,
        sample_assets_->catalog_version(),
        pause_epoch,
    };
    JSValue global = JS_GetGlobalObject(context_);
    JSValue api = JS_GetPropertyStr(context_, global, "skotel");
    JSValue method = JS_IsException(api) ? JS_EXCEPTION : JS_GetPropertyStr(context_, api, "update");
    if (JS_IsException(api) || JS_IsException(method) || !JS_IsFunction(context_, method)) {
        if (JS_IsException(api) || JS_IsException(method)) {
            error = exception_text(context_, "runtime skotel.update lookup failed");
        } else {
            error = "runtime bundle must expose skotel.update(source)";
        }
        JS_FreeValue(context_, method);
        JS_FreeValue(context_, api);
        JS_FreeValue(context_, global);
        return false;
    }

    JSValue argument = JS_NewStringLen(context_, source.data(), source.size());
    JSValue result = JS_Call(context_, method, api, 1, &argument);
    JS_FreeValue(context_, argument);
    JS_FreeValue(context_, method);
    JS_FreeValue(context_, api);
    JS_FreeValue(context_, global);
    if (JS_IsException(result)) {
        error = exception_text(context_, "skotel.update threw an exception");
        return false;
    }
    if (JS_IsPromise(result)) {
        if (!pump_update_promise(
                context_, runtime_, *budget_, *context_state_, result, cancelled, error)) {
            JS_FreeValue(context_, result);
            return false;
        }
        JSValue resolved = JS_PromiseResult(context_, result);
        JS_FreeValue(context_, result);
        if (JS_IsException(resolved)) {
            error = exception_text(context_, "skotel.update Promise did not return a value");
            return false;
        }
        result = resolved;
    }
    if (!JS_IsObject(result)) {
        JS_FreeValue(context_, result);
        error = "skotel.update must return an object";
        return false;
    }

    JSValue ok_value = JS_GetPropertyStr(context_, result, "ok");
    if (JS_IsException(ok_value)) {
        JS_FreeValue(context_, result);
        error = exception_text(context_, "skotel.update result has no readable ok field");
        return false;
    }
    const int ok = JS_ToBool(context_, ok_value);
    JS_FreeValue(context_, ok_value);
    if (ok < 0) {
        JS_FreeValue(context_, result);
        error = exception_text(context_, "skotel.update result has invalid ok field");
        return false;
    }
    if (!ok) {
        bool has_error = false;
        std::string runtime_error;
        if (!get_optional_string(context_, result, "error", has_error, runtime_error, error)) {
            JS_FreeValue(context_, result);
            return false;
        }
        JS_FreeValue(context_, result);
        error = has_error && !runtime_error.empty() ? runtime_error : "runtime rejected update";
        return false;
    }

    bool has_cps = false;
    double candidate_cps = state.cps;
    if (!get_optional_number(context_, result, "cps", has_cps, candidate_cps, error)) {
        JS_FreeValue(context_, result);
        return false;
    }
    JS_FreeValue(context_, result);
    if (!has_cps) {
        candidate_cps = state.cps;
    }
    if (!std::isfinite(candidate_cps) || candidate_cps <= 0.0 || candidate_cps > kMaxCps) {
        error = "runtime cps must be in (0, 64] cycles per second";
        return false;
    }
    cps = candidate_cps;
    return true;
}

bool QuickJsSession::query(
    const SchedulerState& state,
    double begin_cycle,
    double end_cycle,
    QueryBatch& batch,
    std::string& error) {
    batch.count = 0;
    if (!set_state(state, error)) {
        return false;
    }
    if (!bundle_loaded_ || !std::isfinite(begin_cycle) || !std::isfinite(end_cycle) || end_cycle <= begin_cycle) {
        error = "invalid query bounds";
        return false;
    }

    OperationScope budget_scope(*budget_, kUntrustedOperationBudget);
    JSValue global = JS_GetGlobalObject(context_);
    JSValue api = JS_GetPropertyStr(context_, global, "skotel");
    JSValue method = JS_IsException(api) ? JS_EXCEPTION : JS_GetPropertyStr(context_, api, "query");
    if (JS_IsException(api) || JS_IsException(method) || !JS_IsFunction(context_, method)) {
        if (JS_IsException(api) || JS_IsException(method)) {
            error = exception_text(context_, "runtime skotel.query lookup failed");
        } else {
            error = "runtime bundle must expose skotel.query(begin, end)";
        }
        JS_FreeValue(context_, method);
        JS_FreeValue(context_, api);
        JS_FreeValue(context_, global);
        return false;
    }

    JSValue arguments[2] = {
        JS_NewFloat64(context_, begin_cycle),
        JS_NewFloat64(context_, end_cycle),
    };
    JSValue result = JS_Call(context_, method, api, 2, arguments);
    JS_FreeValue(context_, arguments[0]);
    JS_FreeValue(context_, arguments[1]);
    JS_FreeValue(context_, method);
    JS_FreeValue(context_, api);
    JS_FreeValue(context_, global);
    if (JS_IsException(result)) {
        error = exception_text(context_, "skotel.query threw an exception");
        return false;
    }
    if (JS_IsPromise(result)) {
        JS_FreeValue(context_, result);
        error = "async skotel.query is unsupported; query must be synchronous";
        return false;
    }
    if (!JS_IsArray(result)) {
        JS_FreeValue(context_, result);
        error = "skotel.query must return an array";
        return false;
    }
    std::int64_t length = 0;
    if (JS_GetLength(context_, result, &length) < 0) {
        JS_FreeValue(context_, result);
        error = exception_text(context_, "could not read query result length");
        return false;
    }
    if (length < 0 || static_cast<std::uint64_t>(length) > kMaxEventsPerQuery) {
        JS_FreeValue(context_, result);
        error = "query returned more than 256 events; bounded event queue rejected the batch";
        return false;
    }

    for (std::int64_t index = 0; index < length; ++index) {
        JSValue event = JS_GetPropertyUint32(context_, result, static_cast<std::uint32_t>(index));
        if (JS_IsException(event)) {
            JS_FreeValue(context_, result);
            error = exception_text(context_, "could not read query event");
            return false;
        }
        if (!parse_cycle_event(context_, event, *sample_assets_, batch.events[batch.count], error)) {
            JS_FreeValue(context_, event);
            JS_FreeValue(context_, result);
            return false;
        }
        JS_FreeValue(context_, event);
        ++batch.count;
    }
    JS_FreeValue(context_, result);
    for (std::size_t index = 0; index < batch.count; ++index) {
        std::uint64_t rank = 0;
        for (std::size_t candidate = 0; candidate < batch.count; ++candidate) {
            if (batch.events[candidate].begin < batch.events[index].begin ||
                (batch.events[candidate].begin == batch.events[index].begin && candidate < index)) {
                ++rank;
            }
        }
        batch.events[index].query_order = rank;
    }
    // Strudel's query order is also the sampler cut-group dispatch order.

    for (std::size_t i = 0; i < batch.count; ++i) {
        if (batch.events[i].begin < begin_cycle - 1e-9 || batch.events[i].begin > end_cycle + 1e-9) {
            error = "query returned an event outside its requested cycle window";
            return false;
        }
    }
    return true;
}

} // namespace skotel
