#include "sync.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <future>
#include <optional>
#include <string>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>

namespace {

using namespace syncapp;
using namespace std::chrono_literals;

constexpr wchar_t title[] = L"Синхронизация двух каталогов";
constexpr UINT_PTR worker_timer = 1;
enum Control {
    source_path = 101, target_path, source_pick, target_pick, mask_field,
    compare_button, sync_button, save_button
};

struct Report {
    Plan plan;
    Result result;
    std::chrono::system_clock::time_point started;
};

struct Job {
    std::optional<Plan> plan;
    std::optional<Report> report;
};

struct Window {
    HWND handle{};
    HWND source_label{}, target_label{}, source{}, target{}, from{}, to{};
    HWND mask_label{}, masks{}, compare{}, sync{}, save{}, preview{}, status{};
    std::future<Job> worker;
    std::optional<Plan> plan;
    std::optional<Report> report;
};

HWND add(HWND parent, const wchar_t* type, const wchar_t* text,
         DWORD style = 0, int id = 0, DWORD extended = 0) {
    HWND child = CreateWindowExW(extended, type, text, WS_CHILD | WS_VISIBLE | style,
                                 0, 0, 0, 0, parent,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 GetModuleHandleW(nullptr), nullptr);
    if (child) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), 0);
    return child;
}

bool initialize(Window& w) {
    w.source_label = add(w.handle, L"STATIC", L"Исходный каталог");
    w.source = add(w.handle, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, source_path, WS_EX_CLIENTEDGE);
    w.from = add(w.handle, L"BUTTON", L"Обзор…", WS_TABSTOP, source_pick);
    w.target_label = add(w.handle, L"STATIC", L"Целевой каталог");
    w.target = add(w.handle, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, target_path, WS_EX_CLIENTEDGE);
    w.to = add(w.handle, L"BUTTON", L"Обзор…", WS_TABSTOP, target_pick);
    w.mask_label = add(w.handle, L"STATIC", L"Исключения по имени (например *.tmp; *.log; cache)");
    w.masks = add(w.handle, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, mask_field, WS_EX_CLIENTEDGE);
    w.compare = add(w.handle, L"BUTTON", L"Сравнить", WS_TABSTOP, compare_button);
    w.sync = add(w.handle, L"BUTTON", L"Синхронизировать", WS_TABSTOP | WS_DISABLED, sync_button);
    w.save = add(w.handle, L"BUTTON", L"Сохранить отчёт…", WS_TABSTOP | WS_DISABLED, save_button);
    w.preview = add(w.handle, L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | WS_HSCROLL |
                    ES_MULTILINE | ES_READONLY | ES_AUTOHSCROLL, 0, WS_EX_CLIENTEDGE);
    w.status = add(w.handle, L"STATIC", L"Выберите два существующих каталога.");
    return w.source_label && w.source && w.from && w.target_label && w.target &&
           w.to && w.mask_label && w.masks && w.compare && w.sync && w.save && w.preview && w.status;
}

void layout(Window& w, int width, int height) {
    constexpr int margin = 16, browse = 90;
    MoveWindow(w.source_label, margin, 14, 145, 20, TRUE);
    MoveWindow(w.source, margin, 36, width - 3 * margin - browse, 24, TRUE);
    MoveWindow(w.from, width - margin - browse, 36, browse, 24, TRUE);
    MoveWindow(w.target_label, margin, 68, 145, 20, TRUE);
    MoveWindow(w.target, margin, 90, width - 3 * margin - browse, 24, TRUE);
    MoveWindow(w.to, width - margin - browse, 90, browse, 24, TRUE);
    MoveWindow(w.mask_label, margin, 122, width - 2 * margin, 20, TRUE);
    MoveWindow(w.masks, margin, 144, width - 2 * margin, 24, TRUE);
    MoveWindow(w.compare, margin, 182, 116, 28, TRUE);
    MoveWindow(w.sync, margin + 126, 182, 160, 28, TRUE);
    MoveWindow(w.save, margin + 296, 182, 145, 28, TRUE);
    MoveWindow(w.preview, margin, 222, width - 2 * margin, std::max(20, height - 262), TRUE);
    MoveWindow(w.status, margin, height - 33, width - 2 * margin, 30, TRUE);
}

std::wstring field(HWND edit) {
    const int length = GetWindowTextLengthW(edit);
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(edit, text.data(), length + 1);
    text.resize(static_cast<std::size_t>(length));
    return text;
}

void choose_directory(Window& w, HWND edit) {
    BROWSEINFOW dialog{};
    dialog.hwndOwner = w.handle;
    dialog.lpszTitle = L"Выберите каталог";
    dialog.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    const auto selected = SHBrowseForFolderW(&dialog);
    if (selected) {
        std::array<wchar_t, MAX_PATH> path{};
        if (SHGetPathFromIDListW(selected, path.data())) {
            SetWindowTextW(edit, path.data());
        } else {
            MessageBoxW(w.handle, L"Не удалось получить путь к каталогу.", title, MB_ICONERROR);
        }
        CoTaskMemFree(selected);
    }
}

void set_busy(Window& w, bool busy) {
    for (HWND control : {w.source, w.target, w.from, w.to, w.masks, w.compare}) {
        EnableWindow(control, !busy);
    }
    EnableWindow(w.sync, FALSE);
    EnableWindow(w.save, !busy && w.report.has_value());
}

void show_plan(Window& w) {
    std::array<std::size_t, 6> counts{};
    const std::array<const wchar_t*, 6> labels{
        L"Создать папку", L"Копировать", L"Обновить", L"Без изменений",
        L"Пропустить конфликт", L"Исключено"
    };
    std::wstring preview;
    for (const auto& entry : w.plan->entries) {
        const auto index = static_cast<std::size_t>(entry.action);
        ++counts[index];
        if (entry.action == Action::unchanged) continue;
        preview += labels[index];
        preview += L"    ";
        preview += entry.relative.native();
        preview += L"\r\n";
    }
    const auto writes = counts[0] + counts[1] + counts[2];
    if (preview.empty()) preview = L"Нет различий, требующих копирования.";
    SetWindowTextW(w.preview, preview.c_str());

    const auto summary =
        L"Папки: " + std::to_wstring(counts[0]) +
        L"   Новые: " + std::to_wstring(counts[1]) +
        L"   Изменённые: " + std::to_wstring(counts[2]) +
        L"   Совпадают: " + std::to_wstring(counts[3]) +
        L"   Конфликты: " + std::to_wstring(counts[4]) +
        L"   Исключено: " + std::to_wstring(counts[5]);
    SetWindowTextW(w.status, summary.c_str());
    EnableWindow(w.sync, writes != 0);
}

void report_error(Window& w, const wchar_t* message) {
    w.plan.reset();
    SetWindowTextW(w.status, message);
    EnableWindow(w.sync, FALSE);
    MessageBoxW(w.handle, message, title, MB_OK | MB_ICONERROR);
}

std::wstring error_details(const fs::filesystem_error& error) {
    std::wstring details;
    if (!error.path1().empty()) details += L"\r\n" + error.path1().native();
    if (!error.path2().empty()) details += L"\r\n" + error.path2().native();
    return details + L"\r\nКод ошибки: " + std::to_wstring(error.code().value());
}

void export_report(Window& w) {
    std::array<wchar_t, MAX_PATH> filename{L'о', L'т', L'ч', L'ё', L'т'};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = w.handle;
    dialog.lpstrFilter = L"Текстовый отчёт (*.txt)\0*.txt\0";
    dialog.lpstrFile = filename.data();
    dialog.nMaxFile = static_cast<DWORD>(filename.size());
    dialog.lpstrDefExt = L"txt";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&dialog)) {
        if (CommDlgExtendedError()) {
            MessageBoxW(w.handle, L"Не удалось открыть диалог сохранения.", title, MB_ICONERROR);
        }
        return;
    }
    try {
        const auto& report = *w.report;
        save_report(filename.data(), report.plan, report.result, report.started);
        SetWindowTextW(w.status, L"Отчёт сохранён.");
    } catch (const fs::filesystem_error& error) {
        const auto message = L"Не удалось сохранить отчёт." + error_details(error);
        MessageBoxW(w.handle, message.c_str(), title, MB_ICONERROR);
    } catch (const std::exception&) {
        MessageBoxW(w.handle, L"Не удалось сохранить отчёт.", title, MB_ICONERROR);
    }
}

void finish(Window& w) {
    if (!w.worker.valid() || w.worker.wait_for(0ms) != std::future_status::ready) return;
    KillTimer(w.handle, worker_timer);
    set_busy(w, false);
    try {
        auto job = w.worker.get();
        if (job.plan) {
            w.plan = std::move(job.plan);
            show_plan(w);
        } else if (job.report) {
            w.report = std::move(job.report);
            EnableWindow(w.save, TRUE);
            const auto& result = w.report->result;
            if (result.changed) {
                SetWindowTextW(w.preview, L"");
                SetWindowTextW(w.status, L"Данные изменились. Нажмите «Сравнить» ещё раз.");
            } else {
                const auto count = L" Выполнено операций: " + std::to_wstring(result.written) + L".";
                const auto message = (result.failure ? L"Операция остановлена." :
                                      L"Синхронизация завершена.") + count;
                SetWindowTextW(w.status, message.c_str());
                if (result.failure) {
                    const auto details = message + error_details(*result.failure);
                    MessageBoxW(w.handle, details.c_str(), title, MB_ICONERROR);
                }
            }
        }
    } catch (const std::invalid_argument&) {
        report_error(w, L"Выберите разные каталоги, которые не вложены друг в друга.");
    } catch (const fs::filesystem_error& error) {
        const auto message = L"Ошибка файловой операции. Повторите сравнение." + error_details(error);
        report_error(w, message.c_str());
        SetWindowTextW(w.status, L"Операция остановлена. Повторите сравнение.");
    } catch (const std::exception&) {
        report_error(w, L"Операция остановлена. Повторите сравнение.");
    }
}

template<class Work>
void start(Window& w, const wchar_t* status, Work work) {
    if (!SetTimer(w.handle, worker_timer, 80, nullptr)) {
        report_error(w, L"Не удалось запустить операцию.");
        return;
    }
    try {
        w.worker = std::async(std::launch::async, std::move(work));
        set_busy(w, true);
        SetWindowTextW(w.status, status);
    } catch (const std::exception&) {
        KillTimer(w.handle, worker_timer);
        report_error(w, L"Не удалось запустить операцию.");
    }
}

void command(Window& w, int id, int notification) {
    if (w.worker.valid()) return;

    if ((id == source_path || id == target_path || id == mask_field) && notification == EN_CHANGE) {
        w.plan.reset();
        EnableWindow(w.sync, FALSE);
        SetWindowTextW(w.preview, L"");
        SetWindowTextW(w.status, L"Нажмите «Сравнить», чтобы построить план.");
    } else if (id == source_pick || id == target_pick) {
        choose_directory(w, id == source_pick ? w.source : w.target);
    } else if (id == compare_button) {
        const auto source = field(w.source);
        const auto target = field(w.target);
        if (source.empty() || target.empty()) {
            report_error(w, L"Укажите исходный и целевой каталоги.");
            return;
        }
        std::vector<std::u32string> masks;
        try {
            masks = parse_masks(fs::path(field(w.masks)).u32string());
        } catch (const std::exception&) {
            report_error(w, L"Укажите маски имён через точку с запятой, без путей.");
            return;
        }
        w.plan.reset();
        SetWindowTextW(w.preview, L"");
        start(w, L"Сравнение каталогов…", [source, target, masks = std::move(masks)]() mutable {
            return Job{syncapp::compare(source, target, std::move(masks)), std::nullopt};
        });
    } else if (id == sync_button && w.plan) {
        const auto answer = MessageBoxW(w.handle,
            L"Скопировать новые файлы и заменить изменённые файлы в целевом каталоге?",
            title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
        if (answer == IDYES) {
            auto plan = std::move(*w.plan);
            w.plan.reset();
            start(w, L"Проверка плана и синхронизация…", [plan = std::move(plan)]() mutable {
                const auto started = std::chrono::system_clock::now();
                auto result = synchronize(plan);
                return Job{std::nullopt, Report{std::move(plan), std::move(result), started}};
            });
        }
    } else if (id == save_button && w.report) {
        export_report(w);
    }
}

LRESULT CALLBACK procedure(HWND handle, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_NCCREATE) {
        auto* state = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        state->handle = handle;
        SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }
    auto* state = reinterpret_cast<Window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (!state) return DefWindowProcW(handle, message, wp, lp);
    switch (message) {
        case WM_CREATE:
            return initialize(*state) ? 0 : -1;
        case WM_GETMINMAXINFO: {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lp);
            limits->ptMinTrackSize = {640, 400};
            return 0;
        }
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) layout(*state, LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_COMMAND:
            command(*state, LOWORD(wp), HIWORD(wp));
            return 0;
        case WM_TIMER:
            if (wp == worker_timer) finish(*state);
            return 0;
        case WM_CLOSE:
            if (state->worker.valid()) {
                MessageBoxW(handle, L"Дождитесь завершения текущей операции.", title, MB_ICONINFORMATION);
                return 0;
            }
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(handle, message, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    const wchar_t class_name[] = L"DirectorySyncWindow";
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = procedure;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    window_class.lpszClassName = class_name;

    Window window;
    HWND handle = nullptr;
    if (RegisterClassW(&window_class)) {
        handle = CreateWindowExW(WS_EX_CONTROLPARENT, class_name, title, WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT, CW_USEDEFAULT, 800, 557, nullptr, nullptr,
                                instance, &window);
    }
    int result = 1;
    if (handle) {
        ShowWindow(handle, show);
        SetFocus(window.source);
        MSG message{};
        BOOL status;
        while ((status = GetMessageW(&message, nullptr, 0, 0)) > 0) {
            if (!IsDialogMessageW(handle, &message)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        if (status == 0) result = static_cast<int>(message.wParam);
    }
    CoUninitialize();
    return result;
}
