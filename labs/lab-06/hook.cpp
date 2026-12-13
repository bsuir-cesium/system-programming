#include <windows.h>
#include <winternl.h>
#include <fstream>
#include <string>
#include <mutex>

// Глобальные переменные для логгера
std::wofstream logFile;
std::mutex logMutex;

// Сигнатуры перехватываемых функций
typedef NTSTATUS(WINAPI* NtCreateFile_t)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
typedef LSTATUS(WINAPI* RegOpenKeyExW_t)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY);

// Структура для хранения данных о хуке
struct HookData {
    void* targetAddress;
    BYTE originalBytes[12];
    // Шаблон для 64-битного прыжка (mov rax, ADDR; jmp rax)
    BYTE hookBytes[12] = { 0x48, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xE0 };
};

HookData hookNtCreateFile;
HookData hookRegOpenKeyEx;

// --- ВСПОМОГАТЕЛЬНЫЕ ФУНКЦИИ ---

// Получение пути к директории, где лежит DLL
std::wstring GetDllDirectory(HMODULE hModule) {
    WCHAR path[MAX_PATH];
    GetModuleFileNameW(hModule, path, MAX_PATH);

    std::wstring wsPath(path);
    size_t pos = wsPath.find_last_of(L"\\/");
    if (pos != std::wstring::npos) {
        return wsPath.substr(0, pos + 1);
    }
    return L"";
}

// Установка хука (сплайсинг)
void InstallHook(HookData& hook, const char* moduleName, const char* funcName, void* hookFunction) {
    hook.targetAddress = (void*)GetProcAddress(GetModuleHandleA(moduleName), funcName);
    if (!hook.targetAddress) return;

    // Вписываем адрес нашей функции в шаблон машинного кода
    uint64_t addr = (uint64_t)hookFunction;
    memcpy(&hook.hookBytes[2], &addr, sizeof(addr));

    DWORD oldProtect;
    VirtualProtect(hook.targetAddress, 12, PAGE_EXECUTE_READWRITE, &oldProtect);

    memcpy(hook.originalBytes, hook.targetAddress, 12);
    memcpy(hook.targetAddress, hook.hookBytes, 12);

    VirtualProtect(hook.targetAddress, 12, oldProtect, &oldProtect);
}

// Временное снятие хука для вызова оригинала
void SuspendHook(HookData& hook) {
    DWORD oldProtect;
    VirtualProtect(hook.targetAddress, 12, PAGE_EXECUTE_READWRITE, &oldProtect);
    memcpy(hook.targetAddress, hook.originalBytes, 12);
    VirtualProtect(hook.targetAddress, 12, oldProtect, &oldProtect);
}

// Возврат хука на место
void RestoreHook(HookData& hook) {
    DWORD oldProtect;
    VirtualProtect(hook.targetAddress, 12, PAGE_EXECUTE_READWRITE, &oldProtect);
    memcpy(hook.targetAddress, hook.hookBytes, 12);
    VirtualProtect(hook.targetAddress, 12, oldProtect, &oldProtect);
}

// ФУНКЦИИ-ПЕРЕХВАТЧИКИ

NTSTATUS WINAPI HookedNtCreateFile(PHANDLE FileHandle, ACCESS_MASK DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, PIO_STATUS_BLOCK IoStatusBlock, PLARGE_INTEGER AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength) {
    SuspendHook(hookNtCreateFile);

    if (ObjectAttributes && ObjectAttributes->ObjectName && ObjectAttributes->ObjectName->Buffer) {
        std::wstring name(ObjectAttributes->ObjectName->Buffer, ObjectAttributes->ObjectName->Length / sizeof(WCHAR));

        std::lock_guard<std::mutex> lock(logMutex);
        if (logFile.is_open()) {
            logFile << L"[FILE] NtCreateFile: " << name << std::endl;
        }
    }

    NtCreateFile_t originalFunc = (NtCreateFile_t)hookNtCreateFile.targetAddress;
    NTSTATUS status = originalFunc(FileHandle, DesiredAccess, ObjectAttributes, IoStatusBlock, AllocationSize, FileAttributes, ShareAccess, CreateDisposition, CreateOptions, EaBuffer, EaLength);

    RestoreHook(hookNtCreateFile);
    return status;
}

LSTATUS WINAPI HookedRegOpenKeyExW(HKEY hKey, LPCWSTR lpSubKey, DWORD ulOptions, REGSAM samDesired, PHKEY phkResult) {
    SuspendHook(hookRegOpenKeyEx);

    if (lpSubKey) {
        std::lock_guard<std::mutex> lock(logMutex);
        if (logFile.is_open()) {
            logFile << L"[REG] RegOpenKeyExW: " << lpSubKey << std::endl;
        }
    }

    RegOpenKeyExW_t originalFunc = (RegOpenKeyExW_t)hookRegOpenKeyEx.targetAddress;
    LSTATUS status = originalFunc(hKey, lpSubKey, ulOptions, samDesired, phkResult);

    RestoreHook(hookRegOpenKeyEx);
    return status;
}

// --- ТОЧКА ВХОДА БИБЛИОТЕКИ ---

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
    case DLL_PROCESS_ATTACH:
    {
        DisableThreadLibraryCalls(hModule);

        // Формируем путь для лог-файла рядом с hook.dll
        std::wstring logPath = GetDllDirectory(hModule) + L"hook_log.txt";
        logFile.open(logPath.c_str(), std::ios::out | std::ios::app);

        // Подгружаем advapi32.dll для работы с реестром
        LoadLibraryA("advapi32.dll");

        // Устанавливаем хуки
        InstallHook(hookNtCreateFile, "ntdll.dll", "NtCreateFile", (void*)HookedNtCreateFile);
        InstallHook(hookRegOpenKeyEx, "advapi32.dll", "RegOpenKeyExW", (void*)HookedRegOpenKeyExW);
        break;
    }
    case DLL_PROCESS_DETACH:
        SuspendHook(hookNtCreateFile);
        SuspendHook(hookRegOpenKeyEx);

        if (logFile.is_open()) {
            logFile.close();
        }
        break;
    }
    return TRUE;
}
