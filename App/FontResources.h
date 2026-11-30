#pragma once
#include <filesystem>
#include <system_error>

namespace calendar {
// Prefer the installed bundle's native fonts when present, otherwise retain the
// caller-provided development resource directory without changing the process.
[[nodiscard]] inline std::filesystem::path fontResourceDirectory(
        const std::filesystem::path& bundleResources,
        const std::filesystem::path& developmentResources) {
    if (!bundleResources.empty()) {
        const auto bundled = bundleResources / "native";
        std::error_code error;
        if (std::filesystem::is_regular_file(bundled / "Pretendard-Regular.ttf", error))
            return bundled;
    }
    return developmentResources;
}
} // namespace calendar
