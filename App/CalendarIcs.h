#pragma once
#include <iiCalendarIntegration>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Pure, bounded conversion at the file boundary. The caller owns all data and
// chooses the floating-time zone; neither function touches a workspace or disk.
// Unsupported or invalid information throws before a result is published.
[[nodiscard]] std::vector<iiCalendarIntegration::Event> parseCalendarIcs(std::string_view source,
                                                                         const std::string &floatingZone);
[[nodiscard]] std::string writeCalendarIcs(const std::vector<iiCalendarIntegration::Event> &events,
                                           iiCalendarIntegration::Instant exportedAt);
// Supply an explicit unique export token; generated UIDs must be committed to
// the workspace before publishing the file so later exports retain identity.
[[nodiscard]] std::vector<iiCalendarIntegration::Event>
prepareCalendarIcsUids(std::vector<iiCalendarIntegration::Event> events, std::string_view exportToken);
// Read a bounded snapshot or publish a complete new file without replacing an
// existing path. Temporary files are private and owned by the caller operation.
[[nodiscard]] std::string readCalendarIcsFile(const std::filesystem::path &path);
void writeCalendarIcsFile(const std::filesystem::path &path, std::string_view bytes);
