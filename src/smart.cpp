#include "smart.hpp"

#include <string_view>

#ifdef _WIN32
#include <windows.h>
#endif

std::filesystem::path findSmartctl() {
#ifdef _WIN32
    const auto executableIn = [](const std::filesystem::path& directory) {
        if (!directory.is_absolute()) {
            return std::filesystem::path{};
        }
        const auto candidate = directory / L"smartctl.exe";
        std::error_code error;
        return std::filesystem::is_regular_file(candidate, error) ? candidate : std::filesystem::path{};
    };

    std::wstring module(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (length && length < module.size()) {
        module.resize(length);
        const auto adjacent = executableIn(std::filesystem::path(module).parent_path());
        if (!adjacent.empty()) {
            return adjacent;
        }
    }

    for (const auto* variable : {L"ProgramW6432", L"ProgramFiles", L"ProgramFiles(x86)"}) {
        std::wstring base(32768, L'\0');
        const auto size = GetEnvironmentVariableW(variable, base.data(), static_cast<DWORD>(base.size()));
        if (size && size < base.size()) {
            base.resize(size);
            const auto installed = executableIn(std::filesystem::path(base) / L"smartmontools" / L"bin");
            if (!installed.empty()) {
                return installed;
            }
        }
    }

    const auto size = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (size == 0) {
        return {};
    }
    std::wstring path(size, L'\0');
    const auto used = GetEnvironmentVariableW(L"PATH", path.data(), size);
    if (!used || used >= size) {
        return {};
    }
    std::wstring_view directories(path.data(), used);
    while (!directories.empty()) {
        const auto separator = directories.find(L';');
        auto directory = directories.substr(0, separator);
        if (directory.size() > 1 && directory.front() == L'"' && directory.back() == L'"') {
            directory.remove_prefix(1);
            directory.remove_suffix(1);
        }
        const auto candidate = executableIn(std::filesystem::path(directory));
        if (!candidate.empty()) {
            return candidate;
        }
        if (separator == std::wstring_view::npos) {
            break;
        }
        directories.remove_prefix(separator + 1);
    }
    return {};
#else
    return "smartctl";
#endif
}
