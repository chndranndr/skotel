#pragma once

#include <string>

namespace skotel {

class NativeEngine;

#if defined(__ANDROID__)
bool start_android_audio(NativeEngine* engine, void*& output, std::string& error);
void stop_android_audio(void*& output) noexcept;
std::string android_audio_status_json(void* output);
#endif

} // namespace skotel
