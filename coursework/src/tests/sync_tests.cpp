#include "sync.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

using namespace syncapp;

namespace {

struct Fixture {
    fs::path root;
    fs::path source;
    fs::path target;

    Fixture() {
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        root = fs::temp_directory_path() / ("directory-sync-test-" + std::to_string(nonce));
        if (!fs::create_directory(root)) throw std::runtime_error("temporary directory already exists");
        source = root / "source";
        target = root / "target";
        fs::create_directory(source);
        fs::create_directory(target);
    }

    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void put(const fs::path& path, const std::string& value) {
    std::ofstream file(path, std::ios::binary);
    file << value;
    if (!file) throw std::runtime_error("could not write test data");
}

std::string read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("could not read test data");
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

Action action_for(const Plan& plan, const fs::path& relative) {
    for (const auto& entry : plan.entries) {
        if (entry.relative == relative) return entry.action;
    }
    throw std::runtime_error("expected entry not found in plan");
}

void copies_and_updates() {
    Fixture f;
    constexpr auto name = u8"пример.txt";
    const auto relative = fs::path("nested") / fs::u8path(name);
    const auto empty = fs::path("nested") / "empty";
    fs::create_directories(f.source / empty);
    put(f.source / relative, std::string(140'000, 'A'));
    put(f.source / "update", "left");
    put(f.target / "update", "xxxx");
    put(f.source / "identical", "equal");
    put(f.target / "identical", "equal");
    put(f.target / "only-target", "keep");
    fs::last_write_time(f.target / "update", fs::last_write_time(f.source / "update"));

    const auto plan = compare(f.source, f.target);
    check(action_for(plan, relative) == Action::copy, "nested file not marked for copy");
    check(action_for(plan, empty) == Action::create_directory, "empty directory not in plan");
    check(action_for(plan, "update") == Action::update, "same-size and same-time change missed");
    check(action_for(plan, "identical") == Action::unchanged, "equal file marked as changed");
    check(!fs::exists(f.target / "nested"), "preview modified the target");

    const auto result = synchronize(plan);
    check(!result.changed && result.written == 4, "wrong operation count");
    check(read(f.target / relative) == read(f.source / relative), "copied bytes differ");
    check(read(f.target / "update") == "left", "existing file was not updated");
    check(read(f.target / "only-target") == "keep", "target-only file was modified");
    check(fs::is_directory(f.target / empty), "empty folder was not copied");
    check(synchronize(compare(f.source, f.target)).written == 0, "repeat is not a no-op");
}

void skips_conflicts() {
    Fixture f;
    fs::create_directories(f.source / "type-conflict");
    put(f.source / "type-conflict" / "hidden", "unsupported");
    put(f.target / "type-conflict", "keep");
    put(f.source / "valid", "ok");
    std::error_code error;
    fs::create_directory_symlink(f.source, f.source / "cycle", error);

    const auto plan = compare(f.source, f.target);
    check(action_for(plan, "type-conflict") == Action::conflict, "type conflict was missed");
    if (!error) {
        check(action_for(plan, "cycle") == Action::conflict, "link was not skipped");
    } else {
        std::cout << "Symbolic link case skipped: " << error.message() << '\n';
    }
    check(synchronize(plan).written == 1, "conflict prevented copying unrelated file");
    check(read(f.target / "type-conflict") == "keep", "conflicting target was overwritten");
}

void rejects_stale_preview() {
    Fixture f;
    put(f.source / "file", "initial");
    const auto first = compare(f.source, f.target);
    put(f.source / "file", "edited after preview");
    const auto result = synchronize(first);
    check(result.changed && !fs::exists(f.target / "file"), "stale source was used");

    const auto second = compare(f.source, f.target);
    put(f.target / "file", "created after preview");
    check(synchronize(second).changed, "stale target plan was used");
    check(read(f.target / "file") == "created after preview", "new target file was overwritten");
}

void rejects_nested_folders() {
    Fixture f;
    const auto nested = f.source / "child";
    fs::create_directory(nested);
    for (const auto& pair : {std::pair{f.source, f.source}, std::pair{f.source, nested},
                            std::pair{nested, f.source}}) {
        bool rejected = false;
        try {
            compare(pair.first, pair.second);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        check(rejected, "overlapping folders were accepted");
    }
}

void applies_masks() {
    Fixture f;
    fs::create_directories(f.source / "nested" / "cache");
    put(f.source / "nested" / "cache" / "child.txt", "ignored");
    put(f.source / "nested" / "a.tmp", "ignored");
    put(f.target / "kept.log", "target data");
    put(f.source / "kept.log", "ignored");
    const auto unicode = fs::u8path(u8"день7.txt");
    put(f.source / unicode, "ignored");
    put(f.source / "a.TMP", "included");
    put(f.source / "abcaba.txt", "included");
    put(f.source / "abcabba.txt", "ignored");

    const auto masks = parse_masks(U" ; *.tmp ; cache; день?.txt;*.log;ab*bb?.txt; ");
    check(masks.size() == 5 && parse_masks(U" ; ; ").empty(), "mask parsing failed");
    bool rejected = false;
    try {
        parse_masks(U"nested/cache");
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    check(rejected, "path accepted as a mask");
    const auto plan = compare(f.source, f.target, masks);
    check(action_for(plan, "nested/cache") == Action::excluded, "folder was not excluded");
    check(action_for(plan, unicode) == Action::excluded, "Unicode single-character mask failed");
    check(action_for(plan, "abcabba.txt") == Action::excluded, "star retry failed");
    check(plan.entries.size() == 8, "excluded folder should contribute only one entry");
    put(f.source / "nested" / "cache" / "ignored-new", "changed");
    const auto result = synchronize(plan);
    check(!result.changed && !result.failure && result.written == 3, "masked plan was not reapplied");
    check(!fs::exists(f.target / "nested/cache") && !fs::exists(f.target / "nested/a.tmp"),
          "ignored entries were written");
    check(read(f.target / "kept.log") == "target data", "excluded file was overwritten");
    check(read(f.target / "a.TMP") == "included", "mask unexpectedly ignored case");

    const auto report = f.root / "report.txt";
    save_report(report, plan, result, {});
    const auto text = read(report);
    check(text.find("\xEF\xBB\xBF") == 0, "UTF-8 marker is missing");
    check(text.find(u8"Исключено | день7.txt") != std::string::npos, "excluded Unicode entry missing");
    check(text.find(u8"1970-01-01 00:00:00") != std::string::npos, "UTC timestamp missing");
    check(text.find(u8"Выполнено операций записи: 3") != std::string::npos, "bad report total");
}

void reports_partial_failure() {
    Fixture f;
    put(f.source / "a.txt", "first");
    put(f.source / "z.txt", "left");
    put(f.source / "zz.txt", "not attempted");
#ifdef _WIN32
    const auto locked = f.target / "z.txt";
    put(locked, "right");
    check(SetFileAttributesW(locked.c_str(), FILE_ATTRIBUTE_READONLY), "setting read-only failed");
    const auto plan = compare(f.source, f.target);
    const auto result = synchronize(plan);
    check(SetFileAttributesW(locked.c_str(), FILE_ATTRIBUTE_NORMAL), "could not restore attributes");
#else
    fs::create_directory(f.source / "z-dir");
    fs::create_directory(f.target / "z-dir");
    fs::rename(f.source / "z.txt", f.source / "z-dir/z.txt");
    const auto locked = f.target / "z-dir";
    fs::permissions(locked, fs::perms::owner_write, fs::perm_options::remove);
    const auto result_plan = compare(f.source, f.target);
    const auto result = synchronize(result_plan);
    fs::permissions(locked, fs::perms::owner_write, fs::perm_options::add);
    const auto& plan = result_plan;
#endif
    check(result.written == 1 && result.failure && result.failed_entry == 1,
          "partial result did not identify the failing action");
    check(read(f.target / "a.txt") == "first" && !fs::exists(f.target / "zz.txt"),
          "partial file state is incorrect");
    const auto report = f.root / "report.txt";
    put(report, "old report");
    save_report(report, plan, result, {});
    const auto text = read(report);
    check(text.find(u8"Выполнено | a.txt") != std::string::npos, "completed operation missing");
    check(text.find(u8"Ошибка | z") != std::string::npos, "failed operation missing");
    check(text.find(u8"Не выполнено | zz.txt") != std::string::npos, "pending operation missing");
    check(text.find(u8"Код ошибки:") != std::string::npos, "file error code missing");
}

}  // namespace

int main() {
    try {
        copies_and_updates();
        std::cout << "PASS: compare, copy, update, Unicode, empty folders, repeat\n";
        skips_conflicts();
        std::cout << "PASS: conflicts and unrelated files\n";
        rejects_stale_preview();
        std::cout << "PASS: stale plans\n";
        rejects_nested_folders();
        std::cout << "PASS: overlapping folders\n";
        applies_masks();
        std::cout << "PASS: masks, excluded tree, UTF-8 report\n";
        reports_partial_failure();
        std::cout << "PASS: partial failure report\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
