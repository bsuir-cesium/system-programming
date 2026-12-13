#include "sync.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace syncapp {
namespace {

enum class Kind { absent, directory, file, other };

bool matches(std::u32string_view name, std::u32string_view mask) {
    std::size_t i = 0, j = 0, retry = 0;
    auto star = std::u32string_view::npos;
    while (i < name.size()) {
        if (j < mask.size() && mask[j] == U'*') {
            star = j++;
            retry = i;
        } else if (j < mask.size() && (mask[j] == U'?' || mask[j] == name[i])) {
            ++i;
            ++j;
        } else if (star != std::u32string_view::npos) {
            j = star + 1;
            i = ++retry;
        } else {
            return false;
        }
    }
    return mask.find_first_not_of(U'*', j) == std::u32string_view::npos;
}

Kind kind(const fs::path& path) {
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        return Kind::other;
    }
#endif
    const auto status = fs::symlink_status(path);
    if (fs::is_directory(status)) return Kind::directory;
    if (fs::is_regular_file(status)) return Kind::file;
    if (!fs::exists(status)) return Kind::absent;
    return Kind::other;
}

bool contains(const fs::path& parent, fs::path child) {
    for (;;) {
        if (fs::equivalent(parent, child)) return true;
        const auto next = child.parent_path();
        if (next == child || next.empty()) return false;
        child = next;
    }
}

FileStamp stamp(const fs::path& path) {
    return {fs::file_size(path), fs::last_write_time(path)};
}

bool same_stamp(const FileStamp& a, const FileStamp& b) {
    return a.size == b.size && a.modified == b.modified;
}

bool equal_bytes(const fs::path& source, const fs::path& target,
                 std::uintmax_t remaining) {
    std::ifstream a(source, std::ios::binary), b(target, std::ios::binary);
    if (!a) throw fs::filesystem_error("read", source, std::make_error_code(std::errc::io_error));
    if (!b) throw fs::filesystem_error("read", target, std::make_error_code(std::errc::io_error));

    std::array<char, 64 * 1024> left, right;
    while (remaining > 0) {
        const auto count = static_cast<std::streamsize>(
            std::min<std::uintmax_t>(remaining, left.size()));
        if (!a.read(left.data(), count) || !b.read(right.data(), count)) {
            throw fs::filesystem_error("read", source, target,
                                       std::make_error_code(std::errc::io_error));
        }
        if (!std::equal(left.begin(), left.begin() + count, right.begin())) return false;
        remaining -= static_cast<std::uintmax_t>(count);
    }
    return a.peek() == std::char_traits<char>::eof() &&
           b.peek() == std::char_traits<char>::eof();
}

void scan(Plan& plan, const fs::path& relative, bool target_exists) {
    for (const auto& item : fs::directory_iterator(plan.source / relative)) {
        const auto filename = item.path().filename();
        const auto name = relative / filename;
        if (!plan.masks.empty()) {
            const auto characters = filename.u32string();
            if (std::any_of(plan.masks.begin(), plan.masks.end(), [&](const auto& mask) {
                return matches(characters, mask);
            })) {
                plan.entries.push_back({Action::excluded, name, {}, {}});
                continue;
            }
        }
        const auto destination = plan.target / name;
        const auto from = kind(item.path());
        const auto to = target_exists ? kind(destination) : Kind::absent;
        Entry entry{Action::conflict, name, {}, {}};
        if (from == Kind::directory && (to == Kind::absent || to == Kind::directory)) {
            if (to == Kind::absent) {
                entry.action = Action::create_directory;
                plan.entries.push_back(entry);
            }
            scan(plan, name, to == Kind::directory);
            continue;
        }
        if (from == Kind::file && (to == Kind::absent || to == Kind::file)) {
            entry.source = stamp(item.path());
            entry.action = Action::copy;
            if (to == Kind::file) {
                entry.target = stamp(destination);
                const bool equal = entry.source.size == entry.target.size &&
                                   equal_bytes(item.path(), destination, entry.source.size);
                entry.action = equal ? Action::unchanged : Action::update;
            }
        }
        plan.entries.push_back(entry);
    }
}

bool same_entry(const Entry& a, const Entry& b) {
    return a.action == b.action && a.relative == b.relative &&
           same_stamp(a.source, b.source) && same_stamp(a.target, b.target);
}

void require_kind(const fs::path& path, Kind expected) {
    if (kind(path) != expected) {
        throw fs::filesystem_error("changed", path,
                                   std::make_error_code(std::errc::state_not_recoverable));
    }
}

void require_tree(const fs::path& root, const fs::path& relative) {
    require_kind(root, Kind::directory);
    auto current = root;
    for (const auto& part : relative) {
        if (!part.empty()) {
            current /= part;
            require_kind(current, Kind::directory);
        }
    }
}

class StagingDirectory {
public:
    explicit StagingDirectory(const fs::path& parent) {
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int attempt = 0; attempt != 100; ++attempt) {
            path = parent / (".dirsync-" + std::to_string(nonce) + "-" + std::to_string(attempt));
            std::error_code error;
            if (fs::create_directory(path, error)) return;
            if (error && error != std::errc::file_exists) {
                throw fs::filesystem_error("stage", path, error);
            }
        }
        throw fs::filesystem_error("stage", parent, std::make_error_code(std::errc::file_exists));
    }

    ~StagingDirectory() {
        std::error_code ignored;
        fs::remove(path / "copy", ignored);
        fs::remove(path, ignored);
    }

    fs::path path;
};

void require_stamp(const fs::path& path, const FileStamp& expected) {
    if (!same_stamp(stamp(path), expected)) {
        throw fs::filesystem_error("changed", path,
                                   std::make_error_code(std::errc::state_not_recoverable));
    }
}

void publish(const fs::path& temporary, const fs::path& target, Kind target_kind) {
#ifdef _WIN32
    const DWORD flags = target_kind == Kind::file ? MOVEFILE_REPLACE_EXISTING : 0;
    if (!MoveFileExW(temporary.c_str(), target.c_str(), flags)) {
        throw fs::filesystem_error("publish", target,
                                   {static_cast<int>(GetLastError()), std::system_category()});
    }
#else
    require_kind(target, target_kind);
    fs::rename(temporary, target);
#endif
}

void copy_file(const Plan& plan, const Entry& entry) {
    const auto relative_parent = entry.relative.parent_path();
    require_tree(plan.source, relative_parent);
    require_tree(plan.target, relative_parent);
    const auto source = plan.source / entry.relative;
    const auto target = plan.target / entry.relative;
    require_kind(source, Kind::file);
    require_stamp(source, entry.source);
    StagingDirectory stage(target.parent_path());
    const auto temporary = stage.path / "copy";
    fs::copy_file(source, temporary);
    fs::last_write_time(temporary, entry.source.modified);
    require_kind(source, Kind::file);
    require_stamp(source, entry.source);

    const auto target_kind = entry.action == Action::copy ? Kind::absent : Kind::file;
    require_kind(target, target_kind);
    if (target_kind == Kind::file) require_stamp(target, entry.target);
    publish(temporary, target, target_kind);
}

}  // namespace

std::vector<std::u32string> parse_masks(std::u32string_view input) {
    std::vector<std::u32string> masks;
    while (!input.empty()) {
        const auto separator = input.find(U';');
        auto part = input.substr(0, separator);
        const auto first = part.find_first_not_of(U" \t\r\n");
        if (first != std::u32string_view::npos) {
            part = part.substr(first, part.find_last_not_of(U" \t\r\n") - first + 1);
            if (part.find_first_of(U"/\\:") != std::u32string_view::npos) {
                throw std::invalid_argument("mask must be a name");
            }
            masks.emplace_back(part);
        }
        if (separator == std::u32string_view::npos) break;
        input.remove_prefix(separator + 1);
    }
    return masks;
}

Plan compare(const fs::path& source, const fs::path& target,
             std::vector<std::u32string> masks) {
    require_kind(source, Kind::directory);
    require_kind(target, Kind::directory);
    Plan plan{fs::canonical(source), fs::canonical(target), {}, std::move(masks)};
    if (contains(plan.source, plan.target) || contains(plan.target, plan.source)) {
        throw std::invalid_argument("overlapping directories");
    }
    scan(plan, {}, true);
    std::sort(plan.entries.begin(), plan.entries.end(), [](const Entry& a, const Entry& b) {
        return a.relative.compare(b.relative) < 0;
    });
    return plan;
}

Result synchronize(const Plan& plan) {
    Result result;
    try {
        const auto current = compare(plan.source, plan.target, plan.masks);
        if (!std::equal(plan.entries.begin(), plan.entries.end(),
                        current.entries.begin(), current.entries.end(), same_entry)) {
            result.changed = true;
            return result;
        }
        for (const auto& entry : plan.entries) {
            result.failed_entry = result.processed;
            switch (entry.action) {
                case Action::create_directory:
                    require_tree(plan.target, entry.relative.parent_path());
                    if (!fs::create_directory(plan.target / entry.relative)) {
                        throw fs::filesystem_error("changed", plan.target / entry.relative,
                                                   std::make_error_code(std::errc::file_exists));
                    }
                    ++result.written;
                    break;
                case Action::copy:
                case Action::update:
                    copy_file(plan, entry);
                    ++result.written;
                    break;
                case Action::unchanged:
                case Action::conflict:
                case Action::excluded:
                    break;
            }
            ++result.processed;
            result.failed_entry.reset();
        }
    } catch (const fs::filesystem_error& error) {
        result.failure = error;
    } catch (const std::invalid_argument&) {
        // The roots became overlapping after comparison.
        result.changed = true;
    }
    return result;
}

void save_report(const fs::path& destination, const Plan& plan, const Result& result,
                 std::chrono::system_clock::time_point started) {
    const auto path = fs::absolute(destination);
    const auto target_kind = kind(path);
    if (target_kind != Kind::absent && target_kind != Kind::file) {
        throw fs::filesystem_error("report destination", path,
                                   std::make_error_code(std::errc::invalid_argument));
    }
    StagingDirectory stage(path.parent_path());
    const auto temporary = stage.path / "copy";
    std::ofstream out(temporary, std::ios::binary);
    out << "\xEF\xBB\xBF" << u8"Отчёт о синхронизации\r\n";
    const auto time = std::chrono::system_clock::to_time_t(started);
    if (const auto* utc = std::gmtime(&time)) {
        out << u8"Начало (UTC): " << std::put_time(utc, "%Y-%m-%d %H:%M:%S") << "\r\n";
    }
    out << u8"Источник: " << plan.source.u8string() << "\r\n"
        << u8"Назначение: " << plan.target.u8string() << "\r\n"
        << u8"Маски исключения: ";
    if (plan.masks.empty()) out << u8"нет";
    for (std::size_t i = 0; i < plan.masks.size(); ++i) {
        if (i != 0) out << "; ";
        out << fs::path(plan.masks[i]).u8string();
    }
    const auto* outcome = result.changed ? u8"План устарел" :
                          result.failure ? u8"Остановлено из-за ошибки" : u8"Завершено";
    out << "\r\n" << u8"Результат: " << outcome << "\r\n"
        << u8"Выполнено операций записи: " << result.written << "\r\n";
    if (result.failure) {
        const auto& error = *result.failure;
        out << u8"Код ошибки: " << error.code().value() << " (" << error.code().category().name()
            << ")\r\n" << u8"Путь: " << error.path1().u8string() << "\r\n";
        if (!error.path2().empty()) out << u8"Второй путь: " << error.path2().u8string() << "\r\n";
    }
    out << "\r\n";
    constexpr std::array<const char*, 6> actions{
        u8"Создание папки", u8"Копирование", u8"Обновление", u8"Совпадает", u8"Конфликт", u8"Исключено"
    };
    for (std::size_t i = 0; i < plan.entries.size(); ++i) {
        const auto& entry = plan.entries[i];
        const auto action = static_cast<std::size_t>(entry.action);
        out << actions[action] << " | ";
        if (entry.action == Action::create_directory || entry.action == Action::copy ||
            entry.action == Action::update) {
            const auto* state = i < result.processed ? u8"Выполнено" :
                                result.failed_entry == i ? u8"Ошибка" : u8"Не выполнено";
            out << state << " | ";
        }
        out << entry.relative.u8string() << "\r\n";
    }
    out.close();
    if (!out) throw fs::filesystem_error("report write", path, std::make_error_code(std::errc::io_error));
    publish(temporary, path, target_kind);
}

}  // namespace syncapp
