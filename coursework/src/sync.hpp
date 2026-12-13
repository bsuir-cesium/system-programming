#ifndef DIRECTORY_SYNC_HPP
#define DIRECTORY_SYNC_HPP

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace syncapp {

namespace fs = std::filesystem;

enum class Action { create_directory, copy, update, unchanged, conflict, excluded };

struct FileStamp {
    std::uintmax_t size = 0;
    fs::file_time_type modified{};
};

struct Entry {
    Action action;
    fs::path relative;
    FileStamp source;
    FileStamp target;
};

struct Plan {
    fs::path source;
    fs::path target;
    std::vector<Entry> entries;
    std::vector<std::u32string> masks;
};

struct Result {
    std::size_t written = 0;
    bool changed = false;
    std::size_t processed = 0;
    std::optional<std::size_t> failed_entry;
    std::optional<fs::filesystem_error> failure;
};

std::vector<std::u32string> parse_masks(std::u32string_view input);
Plan compare(const fs::path& source, const fs::path& target,
             std::vector<std::u32string> masks = {});
Result synchronize(const Plan& plan);
void save_report(const fs::path& destination, const Plan& plan, const Result& result,
                 std::chrono::system_clock::time_point started);

}  // namespace syncapp

#endif
