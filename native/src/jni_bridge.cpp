#include "skotel/native_engine.h"
#include "skotel/sample_assets.h"

#include <jni.h>
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>

#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <vector>
#include <algorithm>
#include <limits>

namespace {

class AndroidSampleAssetSource final : public skotel::SampleAssetSource {
public:
    explicit AndroidSampleAssetSource(AAssetManager* assets) : assets_(assets) {}

    bool read(
        const std::string& logical_path,
        std::size_t maximum_bytes,
        std::vector<std::uint8_t>& bytes,
        std::string& error) const override {
        if (assets_ == nullptr || !skotel::is_safe_sample_asset_path(logical_path)) {
            error = "invalid Android sample asset path";
            return false;
        }
        AAsset* const raw_asset = AAssetManager_open(assets_, logical_path.c_str(), AASSET_MODE_STREAMING);
        if (raw_asset == nullptr) {
            error = "sample asset is missing or unreadable: " + logical_path;
            return false;
        }
        const std::unique_ptr<AAsset, decltype(&AAsset_close)> asset(raw_asset, &AAsset_close);
        const off64_t asset_bytes = AAsset_getLength64(asset.get());
        if (asset_bytes <= 0) {
            error = asset_bytes == 0
                        ? "sample asset is empty: " + logical_path
                        : "sample asset length is unavailable: " + logical_path;
            return false;
        }
        if (static_cast<std::uint64_t>(asset_bytes) > maximum_bytes ||
            static_cast<std::uint64_t>(asset_bytes) > std::numeric_limits<std::size_t>::max()) {
            error = "sample asset exceeds compressed-size limit: " + logical_path;
            return false;
        }
        bytes.resize(static_cast<std::size_t>(asset_bytes));
        std::size_t offset = 0;
        while (offset < bytes.size()) {
            const std::size_t request = std::min<std::size_t>(bytes.size() - offset, 64U * 1024U);
            const int count = AAsset_read(asset.get(), bytes.data() + offset, request);
            if (count <= 0) {
                bytes.clear();
                error = "sample asset changed or was truncated while reading: " + logical_path;
                return false;
            }
            offset += static_cast<std::size_t>(count);
        }
        return true;
    }

private:
    AAssetManager* const assets_;
};

void append_utf8(std::string& output, std::uint32_t codepoint) {
    if (codepoint <= 0x7fU) {
        output.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7ffU) {
        output.push_back(static_cast<char>(0xc0U | (codepoint >> 6U)));
        output.push_back(static_cast<char>(0x80U | (codepoint & 0x3fU)));
    } else if (codepoint <= 0xffffU) {
        output.push_back(static_cast<char>(0xe0U | (codepoint >> 12U)));
        output.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3fU)));
        output.push_back(static_cast<char>(0x80U | (codepoint & 0x3fU)));
    } else {
        output.push_back(static_cast<char>(0xf0U | (codepoint >> 18U)));
        output.push_back(static_cast<char>(0x80U | ((codepoint >> 12U) & 0x3fU)));
        output.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3fU)));
        output.push_back(static_cast<char>(0x80U | (codepoint & 0x3fU)));
    }
}

std::string from_java_string(JNIEnv* environment, jstring value) {
    if (value == nullptr) {
        return {};
    }
    const jsize length = environment->GetStringLength(value);
    const jchar* text = environment->GetStringChars(value, nullptr);
    if (text == nullptr) {
        return {};
    }
    std::string result;
    result.reserve(static_cast<std::size_t>(length));
    for (jsize i = 0; i < length; ++i) {
        std::uint32_t codepoint = text[i];
        if (codepoint >= 0xd800U && codepoint <= 0xdbffU && i + 1 < length &&
            text[i + 1] >= 0xdc00U && text[i + 1] <= 0xdfffU) {
            codepoint = 0x10000U + ((codepoint - 0xd800U) << 10U) + (text[++i] - 0xdc00U);
        } else if (codepoint >= 0xd800U && codepoint <= 0xdfffU) {
            codepoint = 0xfffdU;
        }
        append_utf8(result, codepoint);
    }
    environment->ReleaseStringChars(value, text);
    return result;
}

std::uint32_t next_utf8_codepoint(const std::string& value, std::size_t& index) {
    const auto byte = [&value](std::size_t position) {
        return static_cast<std::uint8_t>(value[position]);
    };
    const std::size_t start = index;
    const std::uint8_t first = byte(index++);
    std::uint32_t codepoint = 0xfffdU;
    std::size_t continuation_count = 0;
    std::uint32_t minimum = 0;
    if (first <= 0x7fU) {
        return first;
    }
    if (first >= 0xc2U && first <= 0xdfU) {
        codepoint = first & 0x1fU;
        continuation_count = 1;
        minimum = 0x80U;
    } else if (first >= 0xe0U && first <= 0xefU) {
        codepoint = first & 0x0fU;
        continuation_count = 2;
        minimum = 0x800U;
    } else if (first >= 0xf0U && first <= 0xf4U) {
        codepoint = first & 0x07U;
        continuation_count = 3;
        minimum = 0x10000U;
    } else {
        return codepoint;
    }
    if (index + continuation_count > value.size()) {
        index = start + 1;
        return 0xfffdU;
    }
    for (std::size_t i = 0; i < continuation_count; ++i) {
        const std::uint8_t continuation = byte(index);
        if ((continuation & 0xc0U) != 0x80U) {
            index = start + 1;
            return 0xfffdU;
        }
        codepoint = (codepoint << 6U) | (continuation & 0x3fU);
        ++index;
    }
    if (codepoint < minimum || codepoint > 0x10ffffU || (codepoint >= 0xd800U && codepoint <= 0xdfffU)) {
        index = start + 1;
        return 0xfffdU;
    }
    return codepoint;
}

jstring to_java_string(JNIEnv* environment, const std::string& value) {
    std::vector<jchar> utf16;
    utf16.reserve(value.size());
    std::size_t index = 0;
    while (index < value.size()) {
        const std::uint32_t codepoint = next_utf8_codepoint(value, index);
        if (codepoint <= 0xffffU) {
            utf16.push_back(static_cast<jchar>(codepoint));
        } else {
            const std::uint32_t adjusted = codepoint - 0x10000U;
            utf16.push_back(static_cast<jchar>(0xd800U | (adjusted >> 10U)));
            utf16.push_back(static_cast<jchar>(0xdc00U | (adjusted & 0x3ffU)));
        }
    }
    return environment->NewString(utf16.empty() ? nullptr : utf16.data(), static_cast<jsize>(utf16.size()));
}

std::string json_string(const std::string& value) {
    std::string result;
    result.reserve(value.size() + 2U);
    result.push_back('"');
    for (const unsigned char character : value) {
        switch (character) {
        case '"': result += "\\\""; break;
        case '\\': result += "\\\\"; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\t': result += "\\t"; break;
        default:
            if (character < 0x20U) {
                result.push_back('?');
            } else {
                result.push_back(static_cast<char>(character));
            }
            break;
        }
    }
    result.push_back('"');
    return result;
}

jlong engine_handle(skotel::NativeEngine* engine) {
    return static_cast<jlong>(reinterpret_cast<std::intptr_t>(engine));
}

skotel::NativeEngine* from_handle(jlong handle) {
    return reinterpret_cast<skotel::NativeEngine*>(static_cast<std::intptr_t>(handle));
}

void throw_runtime(JNIEnv* environment, const std::string& message) {
    jclass runtime_exception = environment->FindClass("java/lang/RuntimeException");
    if (runtime_exception == nullptr) {
        return;
    }
    jmethodID constructor = environment->GetMethodID(runtime_exception, "<init>", "(Ljava/lang/String;)V");
    jstring text = constructor == nullptr ? nullptr : to_java_string(environment, message);
    jobject exception = constructor == nullptr || text == nullptr
                            ? nullptr
                            : environment->NewObject(runtime_exception, constructor, text);
    if (exception != nullptr) {
        environment->Throw(static_cast<jthrowable>(exception));
    } else {
        environment->ThrowNew(runtime_exception, "Skotel native error");
    }
    if (text != nullptr) {
        environment->DeleteLocalRef(text);
    }
    environment->DeleteLocalRef(runtime_exception);
}

skotel::NativeEngine* require_engine(JNIEnv* environment, jlong handle) {
    skotel::NativeEngine* engine = from_handle(handle);
    if (engine == nullptr) {
        throw_runtime(environment, "Skotel native handle is null or destroyed");
    }
    return engine;
}

} // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_cc_skotel_NativeBridge_create(JNIEnv* environment, jclass, jstring bundle, jobject java_assets) {
    try {
        if (java_assets == nullptr) {
            throw_runtime(environment, "Android sample asset manager is unavailable");
            return 0;
        }
        AAssetManager* const assets = AAssetManager_fromJava(environment, java_assets);
        if (assets == nullptr) {
            throw_runtime(environment, "Android sample asset manager could not be accessed");
            return 0;
        }
        std::string error;
        std::unique_ptr<skotel::NativeEngine> engine = skotel::NativeEngine::create(
            from_java_string(environment, bundle),
            std::make_unique<AndroidSampleAssetSource>(assets),
            error);
        if (engine == nullptr) {
            throw_runtime(environment, error.empty() ? "Skotel native engine creation failed" : error);
            return 0;
        }
        skotel::NativeEngine* raw_engine = engine.release();
        return engine_handle(raw_engine);
    } catch (const std::exception& exception) {
        throw_runtime(environment, exception.what());
        return 0;
    } catch (...) {
        throw_runtime(environment, "Skotel native engine creation failed");
        return 0;
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_cc_skotel_NativeBridge_update(JNIEnv* environment, jclass, jlong handle, jstring source) {
    try {
        skotel::NativeEngine* engine = require_engine(environment, handle);
        if (engine == nullptr) {
            return nullptr;
        }
        return to_java_string(environment, engine->update(from_java_string(environment, source)));
    } catch (const std::exception& exception) {
        throw_runtime(environment, exception.what());
    } catch (...) {
        throw_runtime(environment, "Skotel native update failed");
    }
    return nullptr;
}

extern "C" JNIEXPORT jstring JNICALL
Java_cc_skotel_NativeBridge_validateSampleCatalog(
    JNIEnv* environment,
    jclass,
    jstring root,
    jstring manifest_path) {
    try {
        const std::string catalog_root = from_java_string(environment, root);
        const std::string catalog_manifest = from_java_string(environment, manifest_path);
        std::string error;
        auto validation_store = std::make_unique<skotel::SampleAssetStore>(
            skotel::make_directory_sample_asset_source(catalog_root, catalog_manifest));
        const bool valid = validation_store->initialize(error) && validation_store->prepare_all(error);
        const std::string response = std::string("{\"ok\":") + (valid ? "true" : "false") +
            ",\"error\":" + json_string(error) + '}';
        return to_java_string(environment, response);
    } catch (const std::exception& exception) {
        throw_runtime(environment, exception.what());
    } catch (...) {
        throw_runtime(environment, "sample catalog validation failed");
    }
    return nullptr;
}

extern "C" JNIEXPORT jstring JNICALL
Java_cc_skotel_NativeBridge_installSampleCatalog(
    JNIEnv* environment,
    jclass,
    jlong handle,
    jstring root,
    jstring manifest_path) {
    try {
        skotel::NativeEngine* engine = require_engine(environment, handle);
        if (engine == nullptr) {
            return nullptr;
        }
        const std::string catalog_root = from_java_string(environment, root);
        const std::string catalog_manifest = from_java_string(environment, manifest_path);
        std::string catalog_version;
        std::string error;
        // The frozen engine install seam validates the catalog structure and
        // payload digests, while decode is normally lazy at Update time. An
        // Android import must reject malformed/unsupported audio before its
        // durable pointer or native catalog changes, so exercise every entry
        // through the same miniaudio-backed SampleAssetStore here. This runs
        // on the service's serialized native worker, never the audio callback.
        {
            auto validation_store = std::make_unique<skotel::SampleAssetStore>(
                skotel::make_directory_sample_asset_source(catalog_root, catalog_manifest));
            if (!validation_store->initialize(error) || !validation_store->prepare_all(error)) {
                const std::string response = std::string("{\"ok\":false,\"catalogVersion\":\"\",\"error\":")
                    + json_string(error.empty() ? "sample catalog audio validation failed" : error) + '}';
                return to_java_string(environment, response);
            }
        }
        const bool installed = engine->install_sample_catalog(
            skotel::make_directory_sample_asset_source(catalog_root, catalog_manifest),
            catalog_version,
            error);
        const std::string response = std::string("{\"ok\":") + (installed ? "true" : "false") +
            ",\"catalogVersion\":" + json_string(catalog_version) +
            ",\"error\":" + json_string(error) + '}';
        return to_java_string(environment, response);
    } catch (const std::exception& exception) {
        throw_runtime(environment, exception.what());
    } catch (...) {
        throw_runtime(environment, "Skotel native sample catalog installation failed");
    }
    return nullptr;
}

extern "C" JNIEXPORT jstring JNICALL
Java_cc_skotel_NativeBridge_play(JNIEnv* environment, jclass, jlong handle) {
    try {
        skotel::NativeEngine* engine = require_engine(environment, handle);
        if (engine == nullptr) {
            return nullptr;
        }
        return to_java_string(environment, engine->play());
    } catch (const std::exception& exception) {
        throw_runtime(environment, exception.what());
    } catch (...) {
        throw_runtime(environment, "Skotel native play failed");
    }
    return nullptr;
}

extern "C" JNIEXPORT void JNICALL
Java_cc_skotel_NativeBridge_signalPause(JNIEnv* environment, jclass, jlong handle) {
    try {
        skotel::NativeEngine* engine = require_engine(environment, handle);
        if (engine != nullptr) {
            engine->signal_pause();
        }
    } catch (const std::exception& exception) {
        throw_runtime(environment, exception.what());
    } catch (...) {
        throw_runtime(environment, "Skotel native pause signal failed");
    }
}

extern "C" JNIEXPORT void JNICALL
Java_cc_skotel_NativeBridge_pause(JNIEnv* environment, jclass, jlong handle) {
    try {
        skotel::NativeEngine* engine = require_engine(environment, handle);
        if (engine != nullptr) {
            engine->pause();
        }
    } catch (const std::exception& exception) {
        throw_runtime(environment, exception.what());
    } catch (...) {
        throw_runtime(environment, "Skotel native pause failed");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_cc_skotel_NativeBridge_status(JNIEnv* environment, jclass, jlong handle) {
    try {
        skotel::NativeEngine* engine = require_engine(environment, handle);
        if (engine == nullptr) {
            return nullptr;
        }
        return to_java_string(environment, engine->status());
    } catch (const std::exception& exception) {
        throw_runtime(environment, exception.what());
    } catch (...) {
        throw_runtime(environment, "Skotel native status failed");
    }
    return nullptr;
}

extern "C" JNIEXPORT void JNICALL
Java_cc_skotel_NativeBridge_destroy(JNIEnv* environment, jclass, jlong handle) {
    try {
        delete from_handle(handle);
    } catch (const std::exception& exception) {
        throw_runtime(environment, exception.what());
    } catch (...) {
        throw_runtime(environment, "Skotel native destroy failed");
    }
}
