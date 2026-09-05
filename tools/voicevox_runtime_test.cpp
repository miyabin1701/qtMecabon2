#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>

#include <filesystem>
#include <iostream>
#include <string>

#include "voicevox_core_new.h"

namespace {

std::wstring moduleDirectory() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(),
                                            static_cast<DWORD>(path.size()));
    path.resize(length);
    return std::filesystem::path(path).parent_path().wstring();
}

std::string utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                                         static_cast<int>(value.size()),
                                         nullptr, 0, nullptr, nullptr);
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        result.data(), size, nullptr, nullptr);
    return result;
}

void printCpuFeatures() {
    int regs[4]{};
    __cpuid(regs, 1);
    const bool osxsave = (regs[2] & (1 << 27)) != 0;
    const bool avxCpu = (regs[2] & (1 << 28)) != 0;
    bool avxOs = false;
    if (osxsave) avxOs = (_xgetbv(0) & 0x6) == 0x6;

    __cpuidex(regs, 7, 0);
    const bool avx2 = (regs[1] & (1 << 5)) != 0;
    std::cout << "CPU: AVX=" << (avxCpu && avxOs ? "yes" : "no")
              << ", AVX2=" << (avx2 && avxOs ? "yes" : "no") << "\n";
}

template<class T>
T resolve(HMODULE module, const char* name) {
    auto value = reinterpret_cast<T>(GetProcAddress(module, name));
    if (!value) std::cerr << "Missing export: " << name << "\n";
    return value;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    const std::wstring directory = argc >= 2 ? argv[1] : moduleDirectory();
    const auto corePath = (std::filesystem::path(directory) / L"voicevox_core.dll").wstring();
    const auto onnxPath = (std::filesystem::path(directory) / L"voicevox_onnxruntime.dll").wstring();

    std::cout << "VOICEVOX standalone runtime test\n";
    std::cout << "Directory: " << utf8(directory) << "\n";
    std::cout << "Core:      " << utf8(corePath) << "\n";
    std::cout << "ONNX:      " << utf8(onnxPath) << "\n";
    printCpuFeatures();

    HMODULE core = LoadLibraryW(corePath.c_str());
    if (!core) {
        std::cerr << "LoadLibrary voicevox_core.dll failed, Win32="
                  << GetLastError() << "\n";
        return 10;
    }

    using MakeOptions = VoicevoxLoadOnnxruntimeOptions(*)();
    using LoadOnce = VoicevoxResultCode(*)(VoicevoxLoadOnnxruntimeOptions,
                                            const VoicevoxOnnxruntime**);
    using GetVersion = const char*(*)();
    using ErrorMessage = const char*(*)(VoicevoxResultCode);

    const auto makeOptions = resolve<MakeOptions>(
        core, "voicevox_make_default_load_onnxruntime_options");
    const auto loadOnce = resolve<LoadOnce>(core, "voicevox_onnxruntime_load_once");
    const auto getVersion = resolve<GetVersion>(core, "voicevox_get_version");
    const auto errorMessage = resolve<ErrorMessage>(core, "voicevox_error_result_to_message");
    if (!makeOptions || !loadOnce) {
        FreeLibrary(core);
        return 11;
    }

    if (getVersion) std::cout << "Core version: " << getVersion() << "\n";

    const std::string onnxPathUtf8 = utf8(onnxPath);
    auto options = makeOptions();
    options.filename = onnxPathUtf8.c_str();
    const VoicevoxOnnxruntime* runtime = nullptr;
    const VoicevoxResultCode result = loadOnce(options, &runtime);

    std::cout << "voicevox_onnxruntime_load_once result="
              << static_cast<int>(result) << "\n";
    if (errorMessage) {
        const char* message = errorMessage(result);
        if (message) std::cout << "Message: " << message << "\n";
    }
    std::cout << "Runtime pointer: " << runtime << "\n";

    const bool success = result == VOICEVOX_RESULT_OK && runtime != nullptr;
    std::cout << (success ? "RESULT: SUCCESS\n" : "RESULT: FAILED\n");
    FreeLibrary(core);
    return success ? 0 : static_cast<int>(result ? result : 12);
}
