#include "skotel/sample_assets.h"

#ifndef MA_NO_DEVICE_IO
#define MA_NO_DEVICE_IO
#endif
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <mutex>
#include <sstream>
#include <string_view>
#include <system_error>
#include <thread>
#include <condition_variable>
#include <deque>
#include <unordered_set>
#include <unordered_map>
#include <utility>

namespace skotel {
namespace {

constexpr char kGardenRoot[] = "samples/garden/";
constexpr char kGardenRepository[] = "mot4i/garden";
constexpr std::uint32_t kOutputChannels = 2;
constexpr std::uint32_t kOutputSampleRate = 48000;
constexpr std::uint32_t kMinimumSourceSampleRate = 8000;
constexpr std::uint32_t kMaximumSourceSampleRate = 384000;
bool safe_token(std::string_view value) {
    if (value.empty()) {
        return false;
    }
    for (const char character : value) {
        if (!((character >= 'a' && character <= 'z') ||
              (character >= 'A' && character <= 'Z') ||
              (character >= '0' && character <= '9') || character == '-' || character == '_' || character == '.')) {
            return false;
        }
    }
    return true;
}

std::string normalized_token(std::string_view value) {
    std::string result(value);
    for (char& character : result) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return result;
}

std::string json_string(std::string_view value) {
    std::string result;
    result.reserve(value.size() + 2U);
    result.push_back('"');
    for (const char character : value) {
        switch (character) {
        case '"': result += "\\\""; break;
        case '\\': result += "\\\\"; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\t': result += "\\t"; break;
        default:
            if (static_cast<unsigned char>(character) < 0x20U) {
                result.push_back('?');
            } else {
                result.push_back(character);
            }
            break;
        }
    }
    result.push_back('"');
    return result;
}

std::string github_http_identity_impl(std::string_view identity) {
    if (identity.size() < 7U || identity.substr(0, 7U) != "github:") {
        return {};
    }
    std::vector<std::string_view> parts;
    std::string_view rest = identity.substr(7U);
    std::size_t begin = 0;
    while (begin <= rest.size()) {
        const std::size_t slash = rest.find('/', begin);
        parts.push_back(rest.substr(begin, slash == std::string_view::npos ? rest.size() - begin : slash - begin));
        if (slash == std::string_view::npos) break;
        begin = slash + 1U;
    }
    if (parts.empty() || parts[0].empty()) return {};
    const std::string_view repository = parts.size() > 1U ? parts[1] : std::string_view("samples");
    const std::string_view branch = parts.size() > 2U ? parts[2] : std::string_view("main");
    if (repository.empty() || branch.empty()) return {};
    std::string url = "https://raw.githubusercontent.com/";
    url.append(parts[0]);
    url.push_back('/');
    url.append(repository);
    url.push_back('/');
    url.append(branch);
    for (std::size_t index = 3; index < parts.size(); ++index) {
        url.push_back('/');
        url.append(parts[index]);
    }
    return url;
}

bool safe_pitch_key(std::string_view value) noexcept {
    if (!value.empty() && value.front() == '_') {
        return safe_token(value);
    }
    if (value.empty() || !((value[0] >= 'a' && value[0] <= 'g') ||
                           (value[0] >= 'A' && value[0] <= 'G'))) {
        return false;
    }
    std::size_t position = 1;
    while (position < value.size() &&
           (value[position] == '#' || value[position] == 'b' ||
            value[position] == 's' || value[position] == 'f')) {
        ++position;
    }
    if (position == value.size()) {
        return true;
    }
    if (value[position] == '-') {
        ++position;
    }
    if (position == value.size()) {
        return false;
    }
    for (; position < value.size(); ++position) {
        if (value[position] < '0' || value[position] > '9') {
            return false;
        }
    }
    return true;
}

bool safe_relative_path(std::string_view path) noexcept {
    if (path.empty() || path.front() == '/' || path.back() == '/' || path.find('\\') != std::string_view::npos) {
        return false;
    }
    std::size_t component_begin = 0;
    while (component_begin < path.size()) {
        const std::size_t slash = path.find('/', component_begin);
        const std::size_t component_end = slash == std::string_view::npos ? path.size() : slash;
        const std::string_view component = path.substr(component_begin, component_end - component_begin);
        if (component.empty() || component == "." || component == "..") {
            return false;
        }
        for (const char character : component) {
            if (!((character >= 'a' && character <= 'z') ||
                  (character >= 'A' && character <= 'Z') ||
                  (character >= '0' && character <= '9') || character == '-' || character == '_' || character == '.')) {
                return false;
            }
        }
        if (slash == std::string_view::npos) {
            break;
        }
        component_begin = slash + 1;
    }
    return true;
}

bool safe_sample_reference(std::string_view value) noexcept {
    const bool https = value.size() >= 8U && value.substr(0, 8U) == "https://";
    const bool github = value.size() >= 7U && value.substr(0, 7U) == "github:";
    if ((!https && !github) || value.size() > 4096U || value.size() <= (https ? 8U : 7U)) {
        return false;
    }
    const std::size_t authority_begin = https ? 8U : 7U;
    if (https) {
        const std::size_t authority_end = value.find('/', authority_begin);
        const std::string_view authority = value.substr(
            authority_begin,
            authority_end == std::string_view::npos ? value.size() - authority_begin
                                                      : authority_end - authority_begin);
        if (authority.empty()) {
            return false;
        }
    }
    for (const char character : value) {
        const unsigned char byte = static_cast<unsigned char>(character);
        if (byte <= 0x20U || byte == 0x7fU || character == '\\' || character == '\t' ||
            character == '\r' || character == '\n') {
            return false;
        }
    }
    return true;
}

struct SampleAliasValue final {
    std::string key;
    std::vector<std::string> values;
    bool array_value = false;
};

struct SampleAliasMap final {
    std::string original_reference;
    std::string lookup_reference;
    std::vector<SampleAliasValue> values;
};

struct SampleCatalogNotice final {
    std::string id;
    std::string text;
};

std::vector<std::string_view> split_tabs(std::string_view line) {
    std::vector<std::string_view> fields;
    std::size_t begin = 0;
    for (;;) {
        const std::size_t tab = line.find('\t', begin);
        fields.push_back(line.substr(begin, tab == std::string_view::npos ? line.size() - begin : tab - begin));
        if (tab == std::string_view::npos) {
            return fields;
        }
        begin = tab + 1;
    }
}

bool parse_u64(std::string_view value, std::uint64_t& result) {
    if (value.empty()) {
        return false;
    }
    const char* const begin = value.data();
    const char* const end = begin + value.size();
    const auto parsed = std::from_chars(begin, end, result);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

constexpr std::array<std::uint32_t, 64> kSha256RoundConstants{
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U,
    0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU,
    0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU,
    0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU, 0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU,
    0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
    0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U, 0x19a4c116U,
    0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U,
    0xc67178f2U,
};

std::uint32_t rotate_right(std::uint32_t value, unsigned int amount) noexcept {
    return (value >> amount) | (value << (32U - amount));
}

std::array<std::uint8_t, 32> sha256(const std::vector<std::uint8_t>& bytes) noexcept {
    std::array<std::uint32_t, 8> state{
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
    };
    const std::uint64_t bit_length = static_cast<std::uint64_t>(bytes.size()) * 8U;
    const std::size_t block_count = (bytes.size() + 9U + 63U) / 64U;
    for (std::size_t block_index = 0; block_index < block_count; ++block_index) {
        std::array<std::uint8_t, 64> block{};
        const std::size_t block_start = block_index * 64U;
        for (std::size_t byte_index = 0; byte_index < block.size(); ++byte_index) {
            const std::size_t input_offset = block_start + byte_index;
            if (input_offset < bytes.size()) {
                block[byte_index] = bytes[input_offset];
            } else if (input_offset == bytes.size()) {
                block[byte_index] = 0x80U;
            } else if (input_offset >= block_count * 64U - 8U) {
                const std::size_t length_offset = input_offset - (block_count * 64U - 8U);
                block[byte_index] = static_cast<std::uint8_t>(bit_length >> ((7U - length_offset) * 8U));
            }
        }

        std::array<std::uint32_t, 64> words{};
        for (std::size_t word_index = 0; word_index < 16; ++word_index) {
            const std::size_t byte_offset = word_index * 4U;
            words[word_index] =
                (static_cast<std::uint32_t>(block[byte_offset]) << 24U) |
                (static_cast<std::uint32_t>(block[byte_offset + 1U]) << 16U) |
                (static_cast<std::uint32_t>(block[byte_offset + 2U]) << 8U) |
                static_cast<std::uint32_t>(block[byte_offset + 3U]);
        }
        for (std::size_t word_index = 16; word_index < words.size(); ++word_index) {
            const std::uint32_t sigma0 =
                rotate_right(words[word_index - 15U], 7U) ^
                rotate_right(words[word_index - 15U], 18U) ^
                (words[word_index - 15U] >> 3U);
            const std::uint32_t sigma1 =
                rotate_right(words[word_index - 2U], 17U) ^
                rotate_right(words[word_index - 2U], 19U) ^
                (words[word_index - 2U] >> 10U);
            words[word_index] = words[word_index - 16U] + sigma0 +
                words[word_index - 7U] + sigma1;
        }

        std::uint32_t a = state[0];
        std::uint32_t b = state[1];
        std::uint32_t c = state[2];
        std::uint32_t d = state[3];
        std::uint32_t e = state[4];
        std::uint32_t f = state[5];
        std::uint32_t g = state[6];
        std::uint32_t h = state[7];
        for (std::size_t round = 0; round < words.size(); ++round) {
            const std::uint32_t sum1 =
                rotate_right(e, 6U) ^ rotate_right(e, 11U) ^ rotate_right(e, 25U);
            const std::uint32_t choice = (e & f) ^ (~e & g);
            const std::uint32_t temp1 =
                h + sum1 + choice + kSha256RoundConstants[round] + words[round];
            const std::uint32_t sum0 =
                rotate_right(a, 2U) ^ rotate_right(a, 13U) ^ rotate_right(a, 22U);
            const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = sum0 + majority;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
        state[5] += f;
        state[6] += g;
        state[7] += h;
    }

    std::array<std::uint8_t, 32> digest{};
    for (std::size_t word_index = 0; word_index < state.size(); ++word_index) {
        digest[word_index * 4U] = static_cast<std::uint8_t>(state[word_index] >> 24U);
        digest[word_index * 4U + 1U] = static_cast<std::uint8_t>(state[word_index] >> 16U);
        digest[word_index * 4U + 2U] = static_cast<std::uint8_t>(state[word_index] >> 8U);
        digest[word_index * 4U + 3U] = static_cast<std::uint8_t>(state[word_index]);
    }
    return digest;
}

bool parse_sha256(std::string_view value, std::array<std::uint8_t, 32>& result) noexcept {
    if (value.size() != 64U) {
        return false;
    }
    const auto nibble = [](char character) noexcept -> int {
        if (character >= '0' && character <= '9') {
            return character - '0';
        }
        if (character >= 'a' && character <= 'f') {
            return character - 'a' + 10;
        }
        if (character >= 'A' && character <= 'F') {
            return character - 'A' + 10;
        }
        return -1;
    };
    for (std::size_t index = 0; index < result.size(); ++index) {
        const int high = nibble(value[index * 2U]);
        const int low = nibble(value[index * 2U + 1U]);
        if (high < 0 || low < 0) {
            return false;
        }
        result[index] = static_cast<std::uint8_t>((high << 4U) | low);
    }
    return true;
}

const char* format_name(ma_format format) {
    switch (format) {
    case ma_format_u8: return "u8";
    case ma_format_s16: return "s16";
    case ma_format_s24: return "s24";
    case ma_format_s32: return "s32";
    case ma_format_f32: return "f32";
    default: return nullptr;
    }
}

class DirectorySampleAssetSource final : public SampleAssetSource {
public:
    DirectorySampleAssetSource(std::string root, std::string manifest_path)
        : root_(std::move(root)), manifest_path_(std::move(manifest_path)) {}

    std::string manifest_path() const override { return manifest_path_; }

    bool read(
        const std::string& logical_path,
        std::size_t maximum_bytes,
        std::vector<std::uint8_t>& bytes,
        std::string& error) const override {
        if (!safe_relative_path(logical_path)) {
            error = "invalid sample asset path";
            return false;
        }
        std::error_code filesystem_error;
        const std::filesystem::path canonical_root =
            std::filesystem::canonical(std::filesystem::path(root_), filesystem_error);
        if (filesystem_error) {
            error = "sample asset root is missing or unreadable";
            return false;
        }
        const std::filesystem::path canonical_path =
            std::filesystem::canonical(canonical_root / logical_path, filesystem_error);
        if (filesystem_error) {
            error = "sample asset is missing or unreadable: " + logical_path;
            return false;
        }
        auto root_component = canonical_root.begin();
        auto file_component = canonical_path.begin();
        for (; root_component != canonical_root.end(); ++root_component, ++file_component) {
            if (file_component == canonical_path.end() || *file_component != *root_component) {
                error = "sample asset resolves outside its configured root: " + logical_path;
                return false;
            }
        }
        const std::uintmax_t file_bytes = std::filesystem::file_size(canonical_path, filesystem_error);
        if (filesystem_error) {
            error = "sample asset is missing or unreadable: " + logical_path;
            return false;
        }
        if (file_bytes == 0) {
            error = "sample asset is empty: " + logical_path;
            return false;
        }
        if (file_bytes > maximum_bytes ||
            file_bytes > (std::numeric_limits<std::size_t>::max)()) {
            error = "sample asset exceeds compressed-size limit: " + logical_path;
            return false;
        }
        std::ifstream input(canonical_path, std::ios::binary);
        if (!input) {
            error = "sample asset is missing or unreadable: " + logical_path;
            return false;
        }
        bytes.resize(static_cast<std::size_t>(file_bytes));
        input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (input.gcount() != static_cast<std::streamsize>(bytes.size())) {
            bytes.clear();
            error = "sample asset changed or was truncated while reading: " + logical_path;
            return false;
        }
        return true;
    }

private:
    const std::string root_;
    const std::string manifest_path_;
};

bool parse_manifest(
    const std::vector<std::uint8_t>& bytes,
    const SampleAssetLimits& limits,
    std::string& source_id,
    std::string& source_version,
    std::unordered_map<std::string, std::vector<SampleAssetEntry>>& aliases,
    std::unordered_map<std::string, std::string>& upstream_maps,
    std::vector<SampleAssetEntry>& source_order,
    std::vector<SampleAliasMap>& catalog_alias_maps,
    std::vector<SampleCatalogNotice>& notices,
    std::string& error) {
    const std::string manifest(bytes.begin(), bytes.end());
    std::unordered_map<std::string, std::pair<std::uint64_t, std::array<std::uint8_t, 32>>> path_metadata;
    std::unordered_map<std::string, std::string> alias_to_upstream;
    std::unordered_map<std::string, std::string> sample_identity_pairs;
    std::unordered_map<std::string, std::string> alias_identity_pairs;
    std::unordered_map<std::string, std::uint32_t> next_variants;
    std::unordered_map<std::string, bool> alias_is_pitch_map;
    const auto register_identity_pair = [&error](
        const std::string& original,
        const std::string& lookup,
        std::unordered_map<std::string, std::string>& identity_to_pair,
        const char* identity_kind) {
        std::string pair_identity = original;
        pair_identity.push_back('\x1f');
        pair_identity.append(lookup);
        const auto register_identity = [&identity_to_pair, &pair_identity, &error, identity_kind](
                                           const std::string& identity) {
            const auto existing = identity_to_pair.find(identity);
            if (existing != identity_to_pair.end() && existing->second != pair_identity) {
                error = std::string("sample manifest has conflicting ") + identity_kind + " identity mappings";
                return false;
            }
            identity_to_pair.emplace(identity, pair_identity);
            return true;
        };
        if (!register_identity(original) || !register_identity(lookup)) {
            return false;
        }
        const std::string derived_lookup = github_http_identity_impl(lookup);
        return derived_lookup.empty() || register_identity(derived_lookup);
    };
    std::string manifest_version;
    std::size_t line_number = 0;
    std::size_t entries = 0;
    std::size_t begin = 0;
    while (begin < manifest.size()) {
        const std::size_t newline = manifest.find('\n', begin);
        std::string_view line(manifest.data() + begin,
                              (newline == std::string::npos ? manifest.size() : newline) - begin);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const std::vector<std::string_view> fields = split_tabs(line);
        if (line_number == 0) {
            if (fields.size() != 2 || fields[0] != "SKOTEL-SAMPLE-MANIFEST" ||
                (fields[1] != "1" && fields[1] != "2" && fields[1] != "3")) {
                error = "unsupported sample manifest header";
                return false;
            }
            manifest_version.assign(fields[1]);
        } else if (line_number == 1) {
            if (fields.size() != 2 || fields[0] != "source" || !safe_token(fields[1])) {
                error = "invalid sample manifest source identity";
                return false;
            }
            source_id.assign(fields[1]);
        } else if (line_number == 2) {
            if (fields.size() != 2 || fields[0] != "version" || !safe_token(fields[1])) {
                error = "invalid sample manifest version identity";
                return false;
            }
            source_version.assign(fields[1]);
        } else {
            if (manifest_version == "3" && fields[0] == "notice") {
                if (fields.size() != 3 || !safe_token(fields[1]) || fields[2].empty() ||
                    fields[2].size() > 8192U) {
                    error = "invalid sample manifest notice at line " + std::to_string(line_number + 1);
                    return false;
                }
                for (const unsigned char character : fields[2]) {
                    if (character < 0x20U && character != '\t') {
                        error = "invalid control character in sample manifest notice";
                        return false;
                    }
                }
                notices.push_back(SampleCatalogNotice{std::string(fields[1]), std::string(fields[2])});
                ++line_number;
                if (newline == std::string::npos) {
                    break;
                }
                begin = newline + 1;
                continue;
            }
            if (manifest_version == "3" && fields[0] == "alias") {
                if (fields.size() < 6 || !safe_sample_reference(fields[1]) ||
                    !safe_sample_reference(fields[2]) || !safe_token(fields[3]) ||
                    (fields[4] != "string" && fields[4] != "array") ||
                    (fields[4] == "string" && fields.size() != 6)) {
                    error = "invalid sample manifest alias map at line " + std::to_string(line_number + 1);
                    return false;
                }
                if (!register_identity_pair(
                        std::string(fields[1]), std::string(fields[2]),
                        alias_identity_pairs, "alias-map source")) {
                    return false;
                }
                SampleAliasMap* alias_map = nullptr;
                for (SampleAliasMap& candidate : catalog_alias_maps) {
                    if (candidate.original_reference == fields[1] && candidate.lookup_reference == fields[2]) {
                        alias_map = &candidate;
                        break;
                    }
                }
                if (alias_map == nullptr) {
                    catalog_alias_maps.push_back(SampleAliasMap{
                        std::string(fields[1]), std::string(fields[2]), {}});
                    alias_map = &catalog_alias_maps.back();
                }
                const auto previous = std::find_if(
                    alias_map->values.begin(), alias_map->values.end(), [&fields](const SampleAliasValue& value) {
                        return normalized_token(value.key) == normalized_token(fields[3]);
                    });
                if (previous != alias_map->values.end()) {
                    error = "sample manifest repeats an alias map key";
                    return false;
                }
                SampleAliasValue value;
                value.key.assign(fields[3]);
                value.array_value = fields[4] == "array";
                for (std::size_t index = 5; index < fields.size(); ++index) {
                    if (!safe_token(fields[index])) {
                        error = "invalid alias bank value at line " + std::to_string(line_number + 1);
                        return false;
                    }
                    value.values.emplace_back(fields[index]);
                }
                alias_map->values.push_back(std::move(value));
                ++line_number;
                if (newline == std::string::npos) {
                    break;
                }
                begin = newline + 1;
                continue;
            }

            std::uint64_t variant = 0;
            std::uint64_t compressed_bytes = 0;
            std::array<std::uint8_t, 32> digest{};
            const bool v3 = manifest_version == "3";
            const bool pitch_field = manifest_version == "2" || v3;
            std::string pitch_key;
            std::string map_name;
            std::string upstream_map;
            std::string alias_name;
            std::string relative_path;
            std::string logical_path;
            std::string original_reference;
            std::string lookup_reference;
            std::string original_base_reference;
            std::string effective_base_reference;
            std::uint64_t path_offset = 0;
            std::uint64_t size_offset = 0;
            std::uint64_t digest_offset = 0;
            std::uint64_t pitch_offset = 0;
            if (v3) {
                if (fields.size() != 14 || fields[0] != "entry" ||
                    !safe_token(fields[1]) || !safe_token(fields[2]) || !safe_token(fields[3]) ||
                    !parse_u64(fields[4], variant) || variant > (std::numeric_limits<std::uint32_t>::max)() ||
                    !safe_relative_path(fields[5]) || !safe_relative_path(fields[6]) ||
                    fields[6].substr(0, 8U) != "samples/" || !parse_u64(fields[7], compressed_bytes) ||
                    compressed_bytes == 0 || compressed_bytes > limits.max_asset_bytes ||
                    !parse_sha256(fields[8], digest) || (fields[9] != "-" && !safe_pitch_key(fields[9])) ||
                    !safe_sample_reference(fields[10]) || !safe_sample_reference(fields[11]) ||
                    !safe_sample_reference(fields[12]) || !safe_sample_reference(fields[13])) {
                    error = "invalid sample manifest entry at line " + std::to_string(line_number + 1);
                    return false;
                }
                map_name.assign(fields[1]);
                upstream_map.assign(fields[2]);
                alias_name.assign(fields[3]);
                relative_path.assign(fields[5]);
                logical_path.assign(fields[6]);
                original_reference.assign(fields[10]);
                lookup_reference.assign(fields[11]);
                original_base_reference.assign(fields[12]);
                effective_base_reference.assign(fields[13]);
                path_offset = 5;
                size_offset = 7;
                digest_offset = 8;
                pitch_offset = 9;
            } else {
                const bool valid_pitch_field = !pitch_field ||
                    (fields.size() == 8 && (fields[7] == "-" || safe_pitch_key(fields[7])));
                if (fields.size() != (pitch_field ? 8U : 7U) || fields[0] != "entry" ||
                    !safe_token(fields[1]) || !safe_token(fields[2]) || !parse_u64(fields[3], variant) ||
                    variant > (std::numeric_limits<std::uint32_t>::max)() ||
                    !safe_relative_path(fields[4]) || !parse_u64(fields[5], compressed_bytes) ||
                    compressed_bytes == 0 || compressed_bytes > limits.max_asset_bytes ||
                    !parse_sha256(fields[6], digest) || !valid_pitch_field) {
                    error = "invalid sample manifest entry at line " + std::to_string(line_number + 1);
                    return false;
                }
                map_name = normalized_token(fields[1]);
                upstream_map = normalized_token(fields[1]);
                alias_name = normalized_token(fields[2]);
                relative_path.assign(fields[4]);
                logical_path = std::string(kGardenRoot) + relative_path;
                path_offset = 4;
                size_offset = 5;
                digest_offset = 6;
                pitch_offset = 7;
                if (pitch_field && fields[pitch_offset] != "-") {
                    pitch_key.assign(fields[pitch_offset]);
                }
            }
            if (v3 && fields[pitch_offset] != "-") {
                pitch_key.assign(fields[pitch_offset]);
            }
            if ((!v3 && manifest_version == "1" && fields.size() != 7) ||
                path_offset >= fields.size() || size_offset >= fields.size() || digest_offset >= fields.size()) {
                error = "invalid sample manifest entry at line " + std::to_string(line_number + 1);
                return false;
            }
            SampleAssetEntry entry;
            entry.upstream_map = std::move(upstream_map);
            entry.map_name = std::move(map_name);
            entry.alias = normalized_token(alias_name);
            entry.source_alias = std::move(alias_name);
            entry.variant = static_cast<std::uint32_t>(variant);
            entry.relative_path = std::move(relative_path);
            entry.logical_path = std::move(logical_path);
            if (v3) {
                entry.original_reference = std::move(original_reference);
                entry.lookup_reference = std::move(lookup_reference);
                entry.original_base_reference = std::move(original_base_reference);
                entry.effective_base_reference = std::move(effective_base_reference);
            } else if (source_id == "mot4i-garden") {
                entry.original_reference =
                    std::string("github:") + kGardenRepository + "/" + source_version + "/strudel.json";
                entry.lookup_reference = entry.original_reference;
                entry.original_base_reference =
                    std::string("github:") + kGardenRepository + "/" + source_version + "/";
                entry.effective_base_reference =
                    std::string("https://raw.githubusercontent.com/") + kGardenRepository + "/" + source_version + "/";
            }
            if (!entry.original_reference.empty() && !register_identity_pair(
                    entry.original_reference, entry.lookup_reference,
                    sample_identity_pairs, "sample-map source")) {
                return false;
            }
            entry.sha256 = digest;
            entry.pitch_key = std::move(pitch_key);
            const std::string normalized_upstream = normalized_token(entry.upstream_map);
            const auto map = alias_to_upstream.emplace(entry.alias, normalized_upstream);
            if (!map.second && map.first->second != normalized_upstream) {
                error = "sample manifest alias maps to conflicting upstream names";
                return false;
            }
            const auto upstream = upstream_maps.emplace(normalized_upstream, entry.alias);
            if (!upstream.second && upstream.first->second != entry.alias) {
                error = "sample manifest upstream map resolves to conflicting aliases";
                return false;
            }
            const bool is_pitch_map = !entry.pitch_key.empty();
            const auto mode = alias_is_pitch_map.emplace(entry.alias, is_pitch_map);
            if (!mode.second && mode.first->second != is_pitch_map) {
                error = "sample manifest cannot mix array and pitch-keyed variants";
                return false;
            }
            entry.compressed_bytes = compressed_bytes;
            std::string variant_group = entry.alias;
            variant_group.push_back('\x1f');
            variant_group.append(entry.pitch_key);
            std::uint32_t& next_variant = next_variants[variant_group];
            if (next_variant != entry.variant) {
                error = "sample manifest variants must be unique and contiguous from zero";
                return false;
            }
            ++next_variant;
            const auto previous_path = path_metadata.find(entry.logical_path);
            if (previous_path != path_metadata.end() &&
                (previous_path->second.first != entry.compressed_bytes ||
                 previous_path->second.second != entry.sha256)) {
                error = "sample manifest gives one path conflicting size or SHA-256";
                return false;
            }
            path_metadata.emplace(
                entry.logical_path, std::make_pair(entry.compressed_bytes, entry.sha256));
            source_order.push_back(entry);
            aliases[entry.alias].push_back(std::move(entry));
            if (++entries > limits.max_manifest_entries) {
                error = "sample manifest exceeds entry limit";
                return false;
            }
        }
        ++line_number;
        if (newline == std::string::npos) {
            break;
        }
        begin = newline + 1;
    }
    if (line_number < 4 || entries == 0 || source_id.empty() || source_version.empty()) {
        error = "sample manifest is empty or incomplete";
        return false;
    }
    return true;
}

struct DecodeResult final {
    PreparedSamplePtr sample;
    std::size_t pcm_bytes = 0;
    std::string error;
};

struct DecoderGuard final {
    ma_decoder value{};
    bool initialized = false;

    ~DecoderGuard() {
        reset();
    }

    void reset() noexcept {
        if (initialized) {
            ma_decoder_uninit(&value);
            initialized = false;
        }
    }
};

DecodeResult decode_sample(
    const std::vector<std::uint8_t>& input,
    const std::string& identity,
    const SampleAssetLimits& limits,
    std::size_t remaining_cache_bytes) {
    DecodeResult result;
    DecoderGuard raw_decoder;
    const ma_decoder_config raw_config = ma_decoder_config_init(ma_format_unknown, 0, 0);
    ma_result status = ma_decoder_init_memory(input.data(), input.size(), &raw_config, &raw_decoder.value);
    if (status != MA_SUCCESS) {
        result.error = "sample decoder rejected malformed asset: " + identity;
        return result;
    }
    raw_decoder.initialized = true;

    ma_format source_format = ma_format_unknown;
    ma_uint32 source_channels = 0;
    ma_uint32 source_sample_rate = 0;
    status = ma_decoder_get_data_format(
        &raw_decoder.value, &source_format, &source_channels, &source_sample_rate, nullptr, 0);
    raw_decoder.reset();
    const char* const source_format_name = format_name(source_format);
    if (status != MA_SUCCESS || source_format_name == nullptr || source_channels == 0 ||
        source_channels > MA_MAX_CHANNELS || source_sample_rate < kMinimumSourceSampleRate ||
        source_sample_rate > kMaximumSourceSampleRate) {
        result.error = "sample asset has unsupported or invalid source format: " + identity;
        return result;
    }

    DecoderGuard decoder;
    const ma_decoder_config output_config =
        ma_decoder_config_init(ma_format_f32, kOutputChannels, kOutputSampleRate);
    status = ma_decoder_init_memory(input.data(), input.size(), &output_config, &decoder.value);
    if (status != MA_SUCCESS) {
        result.error = "sample decoder rejected malformed asset: " + identity;
        return result;
    }
    decoder.initialized = true;

    ma_format output_format = ma_format_unknown;
    ma_uint32 output_channels = 0;
    ma_uint32 output_sample_rate = 0;
    status = ma_decoder_get_data_format(
        &decoder.value, &output_format, &output_channels, &output_sample_rate, nullptr, 0);
    if (status != MA_SUCCESS || output_format != ma_format_f32 || output_channels != kOutputChannels ||
        output_sample_rate != kOutputSampleRate) {
        result.error = "sample decoder did not apply the required F32 stereo 48 kHz conversion: " + identity;
        return result;
    }

    ma_uint64 frame_count = 0;
    status = ma_decoder_get_length_in_pcm_frames(&decoder.value, &frame_count);
    if (status != MA_SUCCESS || frame_count == 0) {
        result.error = "sample asset contains no decodable PCM frames: " + identity;
        return result;
    }
    constexpr std::uint64_t bytes_per_frame = kOutputChannels * sizeof(float);
    if (frame_count > (std::numeric_limits<std::size_t>::max)() / bytes_per_frame) {
        result.error = "sample PCM size overflows addressable memory: " + identity;
        return result;
    }
    const std::size_t pcm_bytes = static_cast<std::size_t>(frame_count * bytes_per_frame);
    if (pcm_bytes > limits.max_sample_pcm_bytes || pcm_bytes > remaining_cache_bytes) {
        result.error = "sample PCM exceeds the bounded cache capacity: " + identity;
        return result;
    }

    try {
        std::vector<float> pcm(static_cast<std::size_t>(frame_count) * kOutputChannels);
        ma_uint64 frames_read = 0;
        status = ma_decoder_read_pcm_frames(&decoder.value, pcm.data(), frame_count, &frames_read);
        decoder.reset();
        if (status != MA_SUCCESS || frames_read != frame_count) {
            result.error = "sample decode ended before the declared PCM length: " + identity;
            return result;
        }
        for (const float value : pcm) {
            if (!std::isfinite(value)) {
                result.error = "sample decode produced non-finite PCM: " + identity;
                return result;
            }
        }
        SampleConversionMetadata conversion;
        conversion.source_format = source_format_name;
        conversion.source_channels = source_channels;
        conversion.source_sample_rate = source_sample_rate;
        conversion.output_channels = output_channels;
        conversion.output_sample_rate = output_sample_rate;
        result.sample = std::make_shared<const PreparedSample>(
            identity, std::move(conversion), frame_count, std::move(pcm));
        result.pcm_bytes = pcm_bytes;
    } catch (const std::bad_alloc&) {
        result.error = "sample PCM allocation failed within configured limits: " + identity;
    }
    return result;
}

} // namespace

std::string github_http_identity(std::string_view identity) {
    return github_http_identity_impl(identity);
}

bool is_safe_sample_asset_path(std::string_view path) noexcept {
    return safe_relative_path(path);
}

struct SampleAssetStore::Impl final {
    Impl(std::unique_ptr<SampleAssetSource> source_value, SampleAssetLimits limits_value)
        : source(std::move(source_value)), limits(limits_value) {}

    std::unique_ptr<SampleAssetSource> source;
    const SampleAssetLimits limits;
    std::mutex initialization_mutex;
    std::mutex source_mutex;
    mutable std::mutex mutex;
    bool initialized = false;
    std::string source_id;
    std::string source_version;
    std::string manifest_fingerprint;
    std::unordered_map<std::string, std::vector<SampleAssetEntry>> aliases;
    std::unordered_map<std::string, std::string> upstream_maps;
    std::vector<SampleAssetEntry> source_order;
    std::vector<std::shared_ptr<SampleSlot>> slots;
    std::vector<SampleAliasMap> catalog_alias_maps;
    std::vector<SampleCatalogNotice> notices;
    struct CachedSample final {
        PreparedSamplePtr owner;
        std::vector<std::weak_ptr<SampleSlot>> slots;
        std::size_t bytes = 0;
        std::uint64_t last_used = 0;
    };
    struct PrepareRequest final {
        std::uint64_t job_id = 0;
        SamplePrepareScope scope;
        SampleAssetEntry entry;
    };
    std::unordered_map<std::string, CachedSample> cache;
    std::size_t cached_bytes = 0;
    std::uint64_t next_cache_use = 1;

    std::mutex jobs_mutex;
    std::condition_variable jobs_condition;
    std::deque<PrepareRequest> queued_jobs;
    std::unordered_map<std::uint64_t, SamplePrepareCompletion> completed_jobs;
    std::unordered_set<std::uint64_t> cancelled_jobs;
    std::unordered_set<std::uint64_t> outstanding_jobs;
    std::uint64_t next_job_id = 1;
    std::uint64_t active_job_id = 0;
    bool stopping_jobs = false;
    std::thread job_worker;
};

std::unique_ptr<SampleAssetSource> make_directory_sample_asset_source(
    const std::string& root,
    std::string manifest_path) {
    return std::make_unique<DirectorySampleAssetSource>(root, std::move(manifest_path));
}

PreparedSample::PreparedSample(
    std::string identity_value,
    SampleConversionMetadata conversion_value,
    std::uint64_t frame_count_value,
    std::vector<float> interleaved_pcm_value)
    : identity(std::move(identity_value)),
      conversion(std::move(conversion_value)),
      frame_count(frame_count_value),
      interleaved_pcm(std::move(interleaved_pcm_value)) {}

SampleAssetStore::SampleAssetStore(std::unique_ptr<SampleAssetSource> source, SampleAssetLimits limits)
    : impl_(std::make_unique<Impl>(std::move(source), limits)) {
    impl_->job_worker = std::thread([this] {
        for (;;) {
            Impl::PrepareRequest request;
            {
                std::unique_lock<std::mutex> lock(impl_->jobs_mutex);
                impl_->jobs_condition.wait(lock, [this] {
                    return impl_->stopping_jobs || !impl_->queued_jobs.empty();
                });
                if (impl_->stopping_jobs && impl_->queued_jobs.empty()) {
                    return;
                }
                request = std::move(impl_->queued_jobs.front());
                impl_->queued_jobs.pop_front();
                if (impl_->cancelled_jobs.erase(request.job_id) != 0) {
                    impl_->outstanding_jobs.erase(request.job_id);
                    continue;
                }
                impl_->active_job_id = request.job_id;
            }

            SamplePrepareCompletion completion;
            completion.job_id = request.job_id;
            completion.scope = std::move(request.scope);
            completion.result = prepare(request.entry);

            {
                std::lock_guard<std::mutex> lock(impl_->jobs_mutex);
                impl_->active_job_id = 0;
                if (impl_->cancelled_jobs.erase(request.job_id) != 0 || impl_->stopping_jobs) {
                    impl_->outstanding_jobs.erase(request.job_id);
                } else {
                    impl_->completed_jobs.emplace(request.job_id, std::move(completion));
                }
            }
            impl_->jobs_condition.notify_all();
        }
    });
}

SampleAssetStore::~SampleAssetStore() {
    {
        std::lock_guard<std::mutex> lock(impl_->jobs_mutex);
        impl_->stopping_jobs = true;
        impl_->queued_jobs.clear();
        impl_->cancelled_jobs.clear();
        impl_->outstanding_jobs.clear();
    }
    impl_->jobs_condition.notify_all();
    if (impl_->job_worker.joinable()) {
        impl_->job_worker.join();
    }
    clear();
}

bool SampleAssetStore::initialize(std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> initialize_lock(impl_->initialization_mutex);
    // initialize() is called before a store is published to engine workers.
    // Manifest reads and validation must not hold the shared cache mutex.
    if (impl_->initialized) {
        return true;
    }
    if (impl_->source == nullptr || impl_->limits.max_manifest_bytes == 0 || impl_->limits.max_asset_bytes == 0 ||
        impl_->limits.max_sample_pcm_bytes == 0 || impl_->limits.max_cached_pcm_bytes == 0 ||
        impl_->limits.max_manifest_entries == 0 || impl_->limits.max_pending_prepare_jobs == 0) {
        error = "sample asset source or resource limits are invalid";
        return false;
    }
    std::vector<std::uint8_t> manifest_bytes;
    const std::string manifest_path = impl_->source->manifest_path();
    if (!is_safe_sample_asset_path(manifest_path)) {
        error = "invalid sample manifest path";
        return false;
    }
    if (!impl_->source->read(manifest_path, impl_->limits.max_manifest_bytes, manifest_bytes, error)) {
        return false;
    }
    std::string source_id;
    std::string source_version;
    std::unordered_map<std::string, std::vector<SampleAssetEntry>> aliases;
    std::unordered_map<std::string, std::string> upstream_maps;
    std::vector<SampleAssetEntry> source_order;
    std::vector<std::shared_ptr<SampleSlot>> catalog_slots;
    std::vector<SampleAliasMap> catalog_alias_maps;
    std::vector<SampleCatalogNotice> notices;
    if (!parse_manifest(
            manifest_bytes,
            impl_->limits,
            source_id,
            source_version,
            aliases,
            upstream_maps,
            source_order,
            catalog_alias_maps,
            notices,
            error)) {
        return false;
    }

    for (auto& alias : aliases) {
        for (SampleAssetEntry& entry : alias.second) {
            entry.slot = std::make_shared<SampleSlot>();
            catalog_slots.push_back(entry.slot);
        }
    }
    for (SampleAssetEntry& ordered : source_order) {
        const auto found = aliases.find(ordered.alias);
        if (found != aliases.end()) {
            const auto entry = std::find_if(found->second.begin(), found->second.end(), [&ordered](const SampleAssetEntry& candidate) {
                return candidate.variant == ordered.variant && candidate.pitch_key == ordered.pitch_key;
            });
            if (entry != found->second.end()) {
                ordered.slot = entry->slot;
            }
        }
    }
    constexpr char manifest_hex[] = "0123456789ABCDEF";
    const std::array<std::uint8_t, 32> manifest_digest = sha256(manifest_bytes);
    std::string manifest_fingerprint;
    manifest_fingerprint.reserve(manifest_digest.size() * 2U);
    for (const std::uint8_t byte : manifest_digest) {
        manifest_fingerprint.push_back(manifest_hex[byte >> 4U]);
        manifest_fingerprint.push_back(manifest_hex[byte & 0x0fU]);
    }
    std::lock_guard<std::mutex> catalog_lock(impl_->mutex);
    impl_->source_id = std::move(source_id);
    impl_->source_version = std::move(source_version);
    impl_->manifest_fingerprint = std::move(manifest_fingerprint);
    impl_->aliases = std::move(aliases);
    impl_->upstream_maps = std::move(upstream_maps);
    impl_->source_order = std::move(source_order);
    impl_->slots = std::move(catalog_slots);
    impl_->catalog_alias_maps = std::move(catalog_alias_maps);
    impl_->notices = std::move(notices);
    impl_->initialized = true;
    return true;
}

const std::vector<SampleAssetEntry>* SampleAssetStore::resolve_alias(const std::string& alias) const noexcept {
    const auto found = impl_->aliases.find(alias);
    if (found != impl_->aliases.end()) {
        return &found->second;
    }
    const auto upstream = impl_->upstream_maps.find(alias);
    if (upstream == impl_->upstream_maps.end()) {
        return nullptr;
    }
    const auto mapped = impl_->aliases.find(upstream->second);
    return mapped == impl_->aliases.end() ? nullptr : &mapped->second;
}

const SampleAssetEntry* SampleAssetStore::resolve_variant(
    const std::string& alias,
    std::uint32_t variant,
    const std::string& pitch_key) const noexcept {
    const std::vector<SampleAssetEntry>* const entries = resolve_alias(normalized_token(alias));
    if (entries == nullptr) {
        return nullptr;
    }
    const auto selected = std::find_if(
        entries->begin(), entries->end(), [variant, &pitch_key](const SampleAssetEntry& entry) {
            return entry.variant == variant && entry.pitch_key == pitch_key;
        });
    return selected == entries->end() ? nullptr : &*selected;
}

SamplePrepareResult SampleAssetStore::prepare_variant(
    const std::string& alias,
    std::uint32_t variant,
    const std::string& pitch_key) {
    SamplePrepareResult result;
    const SampleAssetEntry* const selected = resolve_variant(alias, variant, pitch_key);
    if (selected == nullptr) {
        result.error = "sample alias has no requested variant: " + alias;
        return result;
    }
    return prepare(*selected);
}

std::string SampleAssetStore::catalog_json() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->initialized) {
        return R"({"maps":{},"aliasMaps":{},"assetByUrl":{},"assetBySourceAndUrl":{},"pins":[],"notices":[]})";
    }

    struct MapSource final {
        std::string original_reference;
        std::string lookup_reference;
        std::vector<const SampleAssetEntry*> entries;
    };
    std::vector<MapSource> sources;
    for (const SampleAssetEntry& entry : impl_->source_order) {
        if (entry.original_reference.empty() || entry.lookup_reference.empty()) continue;
        auto source = std::find_if(sources.begin(), sources.end(), [&entry](const MapSource& candidate) {
            return candidate.original_reference == entry.original_reference &&
                candidate.lookup_reference == entry.lookup_reference;
        });
        if (source == sources.end()) {
            sources.push_back(MapSource{entry.original_reference, entry.lookup_reference, {}});
            source = sources.end() - 1;
        }
        source->entries.push_back(&entry);
    }

    const auto serialize_map = [](const MapSource& source) {
        std::ostringstream output;
        const SampleAssetEntry& first = *source.entries.front();
        output << "{\"_base\":" << json_string(first.original_base_reference)
               << ",\"_effectiveBase\":" << json_string(first.effective_base_reference);
        std::vector<std::string> map_names;
        std::unordered_map<std::string, std::vector<const SampleAssetEntry*>> entries_by_map;
        for (const SampleAssetEntry* entry : source.entries) {
            auto inserted = entries_by_map.emplace(entry->map_name, std::vector<const SampleAssetEntry*>{});
            if (inserted.second) map_names.push_back(entry->map_name);
            inserted.first->second.push_back(entry);
        }
        for (const std::string& map_name : map_names) {
            const std::vector<const SampleAssetEntry*>& entries = entries_by_map[map_name];
            const SampleAssetEntry& map_first = *entries.front();
            std::vector<std::string> pitch_keys;
            std::unordered_map<std::string, std::vector<const SampleAssetEntry*>> entries_by_pitch;
            bool has_pitch_keys = false;
            for (const SampleAssetEntry* entry : entries) {
                auto inserted = entries_by_pitch.emplace(entry->pitch_key, std::vector<const SampleAssetEntry*>{});
                if (inserted.second) pitch_keys.push_back(entry->pitch_key);
                inserted.first->second.push_back(entry);
                has_pitch_keys = has_pitch_keys || !entry->pitch_key.empty();
            }
            output << ',' << json_string(map_name) << ":{\"_base\":"
                   << json_string(map_first.original_base_reference)
                   << ",\"_effectiveBase\":" << json_string(map_first.effective_base_reference);
            if (!has_pitch_keys) {
                output << ",\"__variants\":[";
                const std::vector<const SampleAssetEntry*>& variants = entries_by_pitch[""];
                for (std::size_t index = 0; index < variants.size(); ++index) {
                    if (index != 0) output << ',';
                    output << json_string(variants[index]->relative_path);
                }
                output << ']';
            } else {
                for (const std::string& pitch_key : pitch_keys) {
                    if (pitch_key.empty()) continue;
                    const std::vector<const SampleAssetEntry*>& variants = entries_by_pitch[pitch_key];
                    output << ',' << json_string(pitch_key) << ":[";
                    for (std::size_t index = 0; index < variants.size(); ++index) {
                        if (index != 0) output << ',';
                        output << json_string(variants[index]->relative_path);
                    }
                    output << ']';
                }
            }
            output << '}';
        }
        output << '}';
        return output.str();
    };

    std::ostringstream maps_json;
    maps_json << '{';
    std::vector<std::string> emitted_map_keys;
    const auto emit_map = [&maps_json, &emitted_map_keys](const std::string& key, const std::string& map_object) {
        if (key.empty() || std::find(emitted_map_keys.begin(), emitted_map_keys.end(), key) != emitted_map_keys.end()) {
            return;
        }
        if (!emitted_map_keys.empty()) maps_json << ',';
        emitted_map_keys.push_back(key);
        maps_json << json_string(key) << ':' << map_object;
    };
    for (const MapSource& source : sources) {
        const std::string map_object = serialize_map(source);
        emit_map(source.original_reference, map_object);
        emit_map(source.lookup_reference, map_object);
        emit_map(github_http_identity_impl(source.lookup_reference), map_object);
    }
    maps_json << '}';

    std::ostringstream alias_maps_json;
    alias_maps_json << '{';
    std::vector<std::string> emitted_alias_keys;
    const auto emit_alias_map = [&alias_maps_json, &emitted_alias_keys](
                                   const std::string& key, const std::string& map_object) {
        if (key.empty() || std::find(emitted_alias_keys.begin(), emitted_alias_keys.end(), key) != emitted_alias_keys.end()) {
            return;
        }
        if (!emitted_alias_keys.empty()) alias_maps_json << ',';
        emitted_alias_keys.push_back(key);
        alias_maps_json << json_string(key) << ':' << map_object;
    };
    for (const SampleAliasMap& alias_map : impl_->catalog_alias_maps) {
        std::ostringstream object;
        object << '{';
        for (std::size_t index = 0; index < alias_map.values.size(); ++index) {
            const SampleAliasValue& value = alias_map.values[index];
            if (index != 0) object << ',';
            object << json_string(value.key) << ':';
            if (value.array_value) {
                object << '[';
                for (std::size_t alias = 0; alias < value.values.size(); ++alias) {
                    if (alias != 0) object << ',';
                    object << json_string(value.values[alias]);
                }
                object << ']';
            } else {
                object << json_string(value.values.front());
            }
        }
        object << '}';
        const std::string map_object = object.str();
        emit_alias_map(alias_map.original_reference, map_object);
        emit_alias_map(alias_map.lookup_reference, map_object);
        emit_alias_map(github_http_identity_impl(alias_map.lookup_reference), map_object);
    }
    alias_maps_json << '}';

    std::ostringstream assets_json;
    assets_json << '{';
    std::vector<std::string> emitted_asset_urls;
    const auto serialize_asset = [](const SampleAssetEntry& entry) {
        constexpr char hex[] = "0123456789ABCDEF";
        std::string digest;
        digest.reserve(entry.sha256.size() * 2U);
        for (const std::uint8_t byte : entry.sha256) {
            digest.push_back(hex[byte >> 4U]);
            digest.push_back(hex[byte & 0x0fU]);
        }
        std::ostringstream asset;
        asset << "{\"nativeAlias\":" << json_string(entry.upstream_map)
              << ",\"alias\":" << json_string(entry.source_alias)
              << ",\"mapName\":" << json_string(entry.map_name)
              << ",\"sourceReference\":" << json_string(entry.original_reference)
              << ",\"lookupReference\":" << json_string(entry.lookup_reference)
              << ",\"originalBase\":" << json_string(entry.original_base_reference)
              << ",\"effectiveBase\":" << json_string(entry.effective_base_reference)
              << ",\"relativePath\":" << json_string(entry.relative_path)
              << ",\"logicalPath\":" << json_string(entry.logical_path)
              << ",\"compressedBytes\":" << entry.compressed_bytes
              << ",\"sha256\":" << json_string(digest)
              << ",\"variant\":" << entry.variant
              << ",\"pitchKey\":" << json_string(entry.pitch_key) << '}';
        return asset.str();
    };
    for (const SampleAssetEntry& entry : impl_->source_order) {
        if (entry.effective_base_reference.empty()) continue;
        const std::string full_url = entry.effective_base_reference + entry.relative_path;
        if (std::find(emitted_asset_urls.begin(), emitted_asset_urls.end(), full_url) != emitted_asset_urls.end()) {
            continue;
        }
        if (!emitted_asset_urls.empty()) assets_json << ',';
        emitted_asset_urls.push_back(full_url);
        assets_json << json_string(full_url) << ':' << serialize_asset(entry);
    }
    assets_json << '}';

    struct AssetMapGroup final {
        std::string map_name;
        std::vector<const SampleAssetEntry*> entries;
    };
    struct AssetUrlGroup final {
        std::string url;
        std::vector<AssetMapGroup> maps;
        std::unordered_map<std::string, std::size_t> map_indices;
    };
    struct AssetSourceGroup final {
        std::string reference;
        std::vector<AssetUrlGroup> urls;
        std::unordered_map<std::string, std::size_t> url_indices;
    };
    std::vector<AssetSourceGroup> assets_by_source;
    std::unordered_map<std::string, std::size_t> source_indices;
    for (const SampleAssetEntry& entry : impl_->source_order) {
        if (entry.effective_base_reference.empty()) continue;
        const std::string full_url = entry.effective_base_reference + entry.relative_path;
        const std::array<std::string, 3> references{
            entry.original_reference,
            entry.lookup_reference,
            github_http_identity_impl(entry.lookup_reference),
        };
        for (std::size_t reference_index = 0; reference_index < references.size(); ++reference_index) {
            const std::string& reference = references[reference_index];
            if (reference.empty() || std::find(
                    references.begin(), references.begin() + static_cast<std::ptrdiff_t>(reference_index),
                    reference) != references.begin() + static_cast<std::ptrdiff_t>(reference_index)) {
                continue;
            }
            auto source_position = source_indices.emplace(reference, assets_by_source.size());
            if (source_position.second) {
                assets_by_source.push_back(AssetSourceGroup{reference, {}, {}});
            }
            AssetSourceGroup& source = assets_by_source[source_position.first->second];
            auto url_position = source.url_indices.emplace(full_url, source.urls.size());
            if (url_position.second) {
                source.urls.push_back(AssetUrlGroup{full_url, {}, {}});
            }
            AssetUrlGroup& url = source.urls[url_position.first->second];
            auto map_position = url.map_indices.emplace(entry.map_name, url.maps.size());
            if (map_position.second) {
                url.maps.push_back(AssetMapGroup{entry.map_name, {}});
            }
            url.maps[map_position.first->second].entries.push_back(&entry);
        }
    }
    std::ostringstream assets_by_url_and_source_json;
    assets_by_url_and_source_json << '{';
    for (std::size_t source_index = 0; source_index < assets_by_source.size(); ++source_index) {
        const AssetSourceGroup& source = assets_by_source[source_index];
        if (source_index != 0) assets_by_url_and_source_json << ',';
        assets_by_url_and_source_json << json_string(source.reference) << ":{";
        for (std::size_t url_index = 0; url_index < source.urls.size(); ++url_index) {
            const AssetUrlGroup& url = source.urls[url_index];
            if (url_index != 0) assets_by_url_and_source_json << ',';
            assets_by_url_and_source_json << json_string(url.url) << ":{";
            for (std::size_t map_index = 0; map_index < url.maps.size(); ++map_index) {
                const AssetMapGroup& map = url.maps[map_index];
                if (map_index != 0) assets_by_url_and_source_json << ',';
                assets_by_url_and_source_json << json_string(map.map_name) << ":[";
                for (std::size_t entry_index = 0; entry_index < map.entries.size(); ++entry_index) {
                    if (entry_index != 0) assets_by_url_and_source_json << ',';
                    assets_by_url_and_source_json << serialize_asset(*map.entries[entry_index]);
                }
                assets_by_url_and_source_json << ']';
            }
            assets_by_url_and_source_json << '}';
        }
        assets_by_url_and_source_json << '}';
    }
    assets_by_url_and_source_json << '}';

    std::ostringstream pins_json;
    pins_json << '[';
    for (std::size_t index = 0; index < sources.size(); ++index) {
        if (index != 0) pins_json << ',';
        pins_json << "{\"sourceId\":" << json_string(impl_->source_id)
                  << ",\"version\":" << json_string(impl_->source_version)
                  << ",\"originalReference\":" << json_string(sources[index].original_reference)
                  << ",\"lookupReference\":" << json_string(sources[index].lookup_reference) << '}';
    }
    pins_json << ']';
    std::ostringstream notices_json;
    notices_json << '[';
    for (std::size_t index = 0; index < impl_->notices.size(); ++index) {
        if (index != 0) notices_json << ',';
        notices_json << "{\"sourceId\":" << json_string(impl_->source_id)
                     << ",\"version\":" << json_string(impl_->source_version)
                     << ",\"id\":" << json_string(impl_->notices[index].id)
                     << ",\"text\":" << json_string(impl_->notices[index].text) << '}';
    }
    notices_json << ']';
    return std::string("{\"maps\":") + maps_json.str() +
        ",\"aliasMaps\":" + alias_maps_json.str() +
        ",\"assetByUrl\":" + assets_json.str() +
        ",\"assetBySourceAndUrl\":" + assets_by_url_and_source_json.str() +
        ",\"pins\":" + pins_json.str() +
        ",\"notices\":" + notices_json.str() + '}';
}
bool SampleAssetStore::prepare_all(std::string& error) {
    error.clear();
    std::vector<SampleAssetEntry> entries;
    try {
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            if (!impl_->initialized) {
                error = "sample asset manifest is not initialized";
                return false;
            }
            for (const auto& alias : impl_->aliases) {
                entries.insert(entries.end(), alias.second.begin(), alias.second.end());
            }
        }
        for (const SampleAssetEntry& entry : entries) {
            SamplePrepareResult result = prepare(entry);
            if (result.sample == nullptr) {
                error = std::move(result.error);
                clear();
                return false;
            }
        }
    } catch (const std::bad_alloc&) {
        error = "sample bank preparation exceeded available memory";
        clear();
        return false;
    }
    return true;
}


SamplePrepareResult SampleAssetStore::prepare(const SampleAssetEntry& entry) {
    SamplePrepareResult result;
    std::unique_lock<std::mutex> lock(impl_->mutex);
    if (!impl_->initialized) {
        result.error = "sample asset manifest is not initialized";
        return result;
    }
    const auto alias = impl_->aliases.find(entry.alias);
    if (alias == impl_->aliases.end()) {
        result.error = "sample asset variant is unavailable: " + entry.alias;
        return result;
    }
    const SampleAssetEntry* registered = nullptr;
    for (const SampleAssetEntry& candidate : alias->second) {
        if (candidate.variant == entry.variant && candidate.pitch_key == entry.pitch_key) {
            registered = &candidate;
            break;
        }
    }
    if (registered == nullptr || registered->upstream_map != entry.upstream_map ||
        registered->logical_path != entry.logical_path ||
        registered->compressed_bytes != entry.compressed_bytes || registered->sha256 != entry.sha256) {
        result.error = "sample asset entry does not match the pinned manifest";
        return result;
    }

    const SampleAssetEntry registered_entry = *registered;
    const std::string identity =
        impl_->source_id + "@" + impl_->source_version + "#" + impl_->manifest_fingerprint +
        ":" + registered_entry.logical_path;
    const auto cached = impl_->cache.find(identity);
    if (cached != impl_->cache.end()) {
        cached->second.last_used = impl_->next_cache_use++;
        result.sample = cached->second.owner;
        result.slot = registered_entry.slot;
        if (result.slot != nullptr) {
            result.slot->sample_.store(result.sample.get(), std::memory_order_release);
            const bool already_registered = std::any_of(
                cached->second.slots.begin(), cached->second.slots.end(), [&result](const auto& weak_slot) {
                    const std::shared_ptr<SampleSlot> slot = weak_slot.lock();
                    return slot != nullptr && slot == result.slot;
                });
            if (!already_registered) {
                cached->second.slots.emplace_back(result.slot);
            }
        }
        return result;
    }

    lock.unlock();
    std::vector<std::uint8_t> compressed;
    {
        std::lock_guard<std::mutex> source_lock(impl_->source_mutex);
        if (!impl_->source->read(
                registered_entry.logical_path, impl_->limits.max_asset_bytes, compressed, result.error)) {
            return result;
        }
    }
    if (compressed.size() != registered_entry.compressed_bytes) {
        result.error = "sample asset size differs from its manifest: " + registered_entry.logical_path;
        return result;
    }
    if (sha256(compressed) != registered_entry.sha256) {
        result.error = "sample asset SHA-256 differs from its manifest: " + registered_entry.logical_path;
        return result;
    }

    DecodeResult decoded = decode_sample(
        compressed, identity, impl_->limits, (std::numeric_limits<std::size_t>::max)());
    if (decoded.sample == nullptr) {
        result.error = std::move(decoded.error);
        return result;
    }
    if (decoded.pcm_bytes > impl_->limits.max_cached_pcm_bytes) {
        result.error = "one prepared sample exceeds the bounded PCM cache capacity: " + identity;
        return result;
    }

    lock.lock();
    const auto raced_cache = impl_->cache.find(identity);
    if (raced_cache != impl_->cache.end()) {
        raced_cache->second.last_used = impl_->next_cache_use++;
        result.sample = raced_cache->second.owner;
        result.slot = registered_entry.slot;
        if (result.slot != nullptr) {
            result.slot->sample_.store(result.sample.get(), std::memory_order_release);
            const bool already_registered = std::any_of(
                raced_cache->second.slots.begin(), raced_cache->second.slots.end(), [&result](const auto& weak_slot) {
                    const std::shared_ptr<SampleSlot> slot = weak_slot.lock();
                    return slot != nullptr && slot == result.slot;
                });
            if (!already_registered) {
                raced_cache->second.slots.emplace_back(result.slot);
            }
        }
        return result;
    }

    while (impl_->cached_bytes > impl_->limits.max_cached_pcm_bytes - decoded.pcm_bytes) {
        auto victim = impl_->cache.end();
        for (auto candidate = impl_->cache.begin(); candidate != impl_->cache.end(); ++candidate) {
            if (candidate->second.owner.use_count() != 1) {
                continue;
            }
            bool pinned = false;
            for (const auto& weak_slot : candidate->second.slots) {
                const std::shared_ptr<SampleSlot> slot = weak_slot.lock();
                pinned = pinned || (slot != nullptr && slot->live_uses() != 0);
            }
            if (!pinned && (victim == impl_->cache.end() ||
                            candidate->second.last_used < victim->second.last_used)) {
                victim = candidate;
            }
        }
        if (victim == impl_->cache.end()) {
            result.error = "bounded PCM cache is full of live sample leases: " + identity;
            return result;
        }
        for (const auto& weak_slot : victim->second.slots) {
            if (const std::shared_ptr<SampleSlot> slot = weak_slot.lock()) {
                slot->sample_.store(nullptr, std::memory_order_release);
            }
        }
        impl_->cached_bytes -= victim->second.bytes;
        impl_->cache.erase(victim);
    }
    try {
        Impl::CachedSample cached_sample;
        cached_sample.owner = std::move(decoded.sample);
        cached_sample.bytes = decoded.pcm_bytes;
        cached_sample.last_used = impl_->next_cache_use++;
        cached_sample.slots.emplace_back(registered_entry.slot);
        const auto inserted = impl_->cache.emplace(identity, std::move(cached_sample));
        result.sample = inserted.first->second.owner;
        result.slot = registered_entry.slot;
        if (result.slot != nullptr) {
            result.slot->sample_.store(result.sample.get(), std::memory_order_release);
        }
        impl_->cached_bytes += decoded.pcm_bytes;
    } catch (const std::bad_alloc&) {
        result.error = "sample cache allocation failed within configured limits: " + identity;
    }
    return result;
}

std::size_t SampleAssetStore::cached_asset_count() const noexcept {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->cache.size();
}

std::size_t SampleAssetStore::cached_pcm_bytes() const noexcept {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->cached_bytes;
}

void SampleAssetStore::clear() noexcept {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::size_t retained_bytes = 0;
    for (auto& cached : impl_->cache) {
        bool retained = false;
        for (const auto& weak_slot : cached.second.slots) {
            if (const std::shared_ptr<SampleSlot> slot = weak_slot.lock()) {
                if (slot->live_uses() != 0) {
                    slot->retired_owner_ = cached.second.owner;
                    retained = true;
                } else {
                    slot->sample_.store(nullptr, std::memory_order_release);
                }
            }
        }
        if (retained) {
            retained_bytes += cached.second.bytes;
        }
    }
    impl_->cache.clear();
    impl_->cached_bytes = retained_bytes;
}

bool SampleAssetStore::submit_prepare(
    const SampleAssetEntry& entry,
    SamplePrepareScope scope,
    SamplePrepareTicket& ticket,
    std::string& error) {
    ticket = {};
    error.clear();
    const SampleAssetEntry* const registered = resolve_variant(entry.alias, entry.variant, entry.pitch_key);
    if (registered == nullptr || registered->logical_path != entry.logical_path ||
        registered->sha256 != entry.sha256 || registered->compressed_bytes != entry.compressed_bytes) {
        error = "sample prepare request does not match the frozen catalog entry";
        return false;
    }
    if (scope.catalog_version.empty()) {
        scope.catalog_version = catalog_version();
    }

    std::lock_guard<std::mutex> lock(impl_->jobs_mutex);
    if (impl_->stopping_jobs) {
        error = "sample preparation service is stopping";
        return false;
    }
    if (impl_->outstanding_jobs.size() >= impl_->limits.max_pending_prepare_jobs) {
        error = "sample preparation capacity is full (" +
            std::to_string(impl_->limits.max_pending_prepare_jobs) + " jobs)";
        return false;
    }
    if (impl_->next_job_id == 0 || impl_->next_job_id == (std::numeric_limits<std::uint64_t>::max)()) {
        error = "sample preparation job id space is exhausted";
        return false;
    }
    Impl::PrepareRequest request;
    request.job_id = impl_->next_job_id++;
    request.scope = scope;
    request.entry = *registered;
    impl_->queued_jobs.push_back(std::move(request));
    impl_->outstanding_jobs.insert(impl_->next_job_id - 1U);
    ticket.job_id = impl_->next_job_id - 1U;
    ticket.scope = std::move(scope);
    impl_->jobs_condition.notify_one();
    return true;
}

bool SampleAssetStore::submit_prepare_variant(
    const std::string& alias,
    std::uint32_t variant,
    const std::string& pitch_key,
    SamplePrepareScope scope,
    SamplePrepareTicket& ticket,
    std::string& error) {
    const SampleAssetEntry* const entry = resolve_variant(alias, variant, pitch_key);
    if (entry == nullptr) {
        ticket = {};
        error = "sample alias has no requested local variant: " + alias;
        return false;
    }
    return submit_prepare(*entry, std::move(scope), ticket, error);
}

bool SampleAssetStore::wait_prepare(const SamplePrepareTicket& ticket, std::chrono::milliseconds timeout) {
    if (ticket.job_id == 0) {
        return false;
    }
    std::unique_lock<std::mutex> lock(impl_->jobs_mutex);
    return impl_->jobs_condition.wait_for(lock, timeout, [this, &ticket] {
        return impl_->completed_jobs.find(ticket.job_id) != impl_->completed_jobs.end() ||
               impl_->outstanding_jobs.find(ticket.job_id) == impl_->outstanding_jobs.end();
    });
}

bool SampleAssetStore::take_prepare(
    const SamplePrepareTicket& ticket,
    SamplePrepareCompletion& completion) {
    if (ticket.job_id == 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(impl_->jobs_mutex);
    const auto found = impl_->completed_jobs.find(ticket.job_id);
    if (found == impl_->completed_jobs.end()) {
        return false;
    }
    completion = std::move(found->second);
    impl_->completed_jobs.erase(found);
    impl_->outstanding_jobs.erase(ticket.job_id);
    return true;
}

void SampleAssetStore::cancel_prepare(const SamplePrepareTicket& ticket) noexcept {
    if (ticket.job_id == 0) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->jobs_mutex);
        if (impl_->active_job_id == ticket.job_id) {
            impl_->cancelled_jobs.insert(ticket.job_id);
        } else {
            impl_->queued_jobs.erase(
                std::remove_if(
                    impl_->queued_jobs.begin(), impl_->queued_jobs.end(), [&ticket](const Impl::PrepareRequest& request) {
                        return request.job_id == ticket.job_id;
                    }),
                impl_->queued_jobs.end());
            impl_->completed_jobs.erase(ticket.job_id);
            impl_->outstanding_jobs.erase(ticket.job_id);
        }
    }
    impl_->jobs_condition.notify_all();
}

bool SampleAssetStore::pin(SampleSlot* slot, const PreparedSample* sample) noexcept {
    if (sample == nullptr || slot == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto cached = impl_->cache.find(sample->identity);
    if (cached == impl_->cache.end() || cached->second.owner.get() != sample) {
        return false;
    }
    slot->sample_.store(sample, std::memory_order_release);
    const bool registered = std::any_of(
        cached->second.slots.begin(), cached->second.slots.end(), [slot](const auto& weak_slot) {
            const std::shared_ptr<SampleSlot> shared_slot = weak_slot.lock();
            return shared_slot != nullptr && shared_slot.get() == slot;
        });
    if (!registered) {
        // Locate the stable catalog owner for this slot before retaining it.
        const auto catalog_slot = std::find_if(
            impl_->source_order.begin(), impl_->source_order.end(), [slot](const SampleAssetEntry& entry) {
                return entry.slot.get() == slot;
            });
        if (catalog_slot == impl_->source_order.end()) {
            return false;
        }
        cached->second.slots.emplace_back(catalog_slot->slot);
    }
    return slot->retain();
}

void SampleAssetStore::release_pin(SampleSlot* slot) noexcept {
    if (slot != nullptr) {
        slot->release();
    }
}

bool SampleSlot::retain() noexcept {
    std::uint32_t current = live_uses_.load(std::memory_order_relaxed);
    while (current != (std::numeric_limits<std::uint32_t>::max)()) {
        if (live_uses_.compare_exchange_weak(
                current, current + 1U, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

void SampleSlot::release() noexcept {
    std::uint32_t current = live_uses_.load(std::memory_order_relaxed);
    while (current != 0U && !live_uses_.compare_exchange_weak(
               current, current - 1U, std::memory_order_release, std::memory_order_relaxed)) {
    }
}

void SampleAssetStore::reclaim_idle() noexcept {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::vector<std::pair<const PreparedSample*, std::size_t>> retired_owner_bytes;
    try {
        retired_owner_bytes.reserve(impl_->source_order.size());
    } catch (...) {
        return;
    }
    for (const SampleAssetEntry& entry : impl_->source_order) {
        if (entry.slot != nullptr && entry.slot->retired_owner_ != nullptr) {
            const PreparedSample* const owner = entry.slot->retired_owner_.get();
            const auto known_owner = std::find_if(
                retired_owner_bytes.begin(), retired_owner_bytes.end(), [owner](const auto& candidate) {
                    return candidate.first == owner;
                });
            if (known_owner == retired_owner_bytes.end()) {
                retired_owner_bytes.emplace_back(owner, owner->interleaved_pcm.size() * sizeof(float));
            }
        }
    }
    std::size_t retained_bytes = 0;
    for (const auto& cached : impl_->cache) {
        retained_bytes += cached.second.bytes;
    }
    for (const auto& retired : retired_owner_bytes) {
        retained_bytes += retired.second;
    }
    impl_->cached_bytes = retained_bytes;
    for (const SampleAssetEntry& entry : impl_->source_order) {
        if (entry.slot != nullptr && entry.slot->retired_owner_ != nullptr && entry.slot->live_uses() == 0) {
            entry.slot->retired_owner_.reset();
            // A stable slot may be rebound to a newly cached sample while its old
            // owner waits here for its last callback pin. Do not clear that new
            // pointer while reclaiming the retired generation.
        }
    }
}

std::size_t SampleAssetStore::live_slot_pin_count() const noexcept {
    std::size_t live_uses = 0;
    for (const std::shared_ptr<SampleSlot>& slot : impl_->slots) {
        if (slot != nullptr) {
            live_uses += slot->live_uses();
        }
    }
    return live_uses;
}

std::size_t SampleAssetStore::outstanding_prepare_job_count() const noexcept {
    std::lock_guard<std::mutex> lock(impl_->jobs_mutex);
    return impl_->outstanding_jobs.size();
}

std::string SampleAssetStore::catalog_version() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->initialized
        ? impl_->source_id + "@" + impl_->source_version + "#" + impl_->manifest_fingerprint
        : std::string{};
}

} // namespace skotel
