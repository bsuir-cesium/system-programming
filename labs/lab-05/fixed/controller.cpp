#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <cstdio>
#include <string>
#include "protocol.h"

// Ctrl+C requests normal exit from the main loop.
static volatile LONG g_stop = 0;

static BOOL WINAPI ConsoleHandler(DWORD event)
{
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) {
        InterlockedExchange(&g_stop, 1);
        return TRUE;
    }
    return FALSE;
}

static void Error(const char* operation)
{
    std::fprintf(stderr, "%s failed. Win32 error: %lu\n", operation, GetLastError());
}

static HANDLE StartY(const std::wstring& path)
{
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};

    if (!CreateProcessW(path.c_str(), nullptr, nullptr, nullptr, FALSE,
                        0, nullptr, nullptr, &startup, &process)) {
        Error("CreateProcessW");
        return nullptr;
    }

    // We need the process handle, but do not use the primary thread handle.
    CloseHandle(process.hThread);
    std::printf("Y started, PID=%lu\n", process.dwProcessId);
    return process.hProcess;
}

static bool StopY(HANDLE& process)
{
    if (!process) return true;

    DWORD state = WaitForSingleObject(process, 0);
    if (state == WAIT_FAILED) {
        Error("WaitForSingleObject");
        return false;
    }
    if (state == WAIT_TIMEOUT) {
        // If Y has already exited, there is nothing left to terminate.
        if (!TerminateProcess(process, 0) &&
            WaitForSingleObject(process, 0) != WAIT_OBJECT_0) {
            Error("TerminateProcess");
            return false;
        }
        state = WaitForSingleObject(process, 5000);
        if (state != WAIT_OBJECT_0) {
            std::fprintf(stderr, "Failed to wait for Y to stop.\n");
            return false;
        }
    }

    CloseHandle(process);
    process = nullptr;
    std::puts("Y stopped.");
    return true;
}

int wmain()
{
    // Y is located next to controller.exe.
    wchar_t exe[32768];
    const DWORD length = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    if (length == 0 || length >= ARRAYSIZE(exe)) {
        std::fprintf(stderr, "Cannot get controller path.\n");
        return 1;
    }
    std::wstring yPath(exe, length);
    yPath = yPath.substr(0, yPath.find_last_of(L"\\/") + 1) + L"Lab5Y.exe";

    HANDLE device = CreateFileW(LAB5_USER_PATH, GENERIC_READ, 0, nullptr,
                                OPEN_EXISTING, 0, nullptr);
    if (device == INVALID_HANDLE_VALUE) {
        Error("Open driver");
        return 1;
    }
    if (!SetConsoleCtrlHandler(ConsoleHandler, TRUE)) {
        Error("SetConsoleCtrlHandler");
        CloseHandle(device);
        return 1;
    }

    std::puts("Monitoring Lab5X.exe. Start X after this message.");
    std::puts("Only the first X is tracked. Press Ctrl+C to stop.");
    HANDLE y = nullptr;
    int result = 0;

    while (InterlockedCompareExchange(&g_stop, 0, 0) == 0) {
        Lab5Event event = {};
        DWORD bytes = 0;
        if (!DeviceIoControl(device, IOCTL_LAB5_NEXT_EVENT, nullptr, 0,
                             &event, sizeof(event), &bytes, nullptr)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) {
                Sleep(50);
                continue;
            }
            Error("DeviceIoControl");
            result = 1;
            break;
        }
        if (bytes != sizeof(event)) {
            std::fprintf(stderr, "Invalid event size.\n");
            result = 1;
            break;
        }

        std::printf("X %s, PID=%lu\n",
                    event.type == Lab5Started ? "started" : "stopped",
                    event.processId);
        if (event.type == Lab5Started && !y) {
            y = StartY(yPath);
            if (!y) { result = 1; break; }
        } else if (event.type == Lab5Stopped) {
            if (!StopY(y)) { result = 1; break; }
        } else {
            std::fprintf(stderr, "Unexpected event.\n");
            result = 1;
            break;
        }
    }

    if (!StopY(y)) result = 1;
    if (y) CloseHandle(y);
    CloseHandle(device);
    SetConsoleCtrlHandler(ConsoleHandler, FALSE);
    return result;
}
