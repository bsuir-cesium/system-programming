#include <windows.h>
#include <iostream>
#include <string>

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cout << "Usage: launcher.exe <path_to_exe>\n";
        return 1;
    }

    std::string targetExe = argv[1];
    char dllPath[MAX_PATH];
    // Получаем абсолютный путь к нашей DLL, которая должна лежать рядом с launcher.exe
    GetFullPathNameA("hook.dll", MAX_PATH, dllPath, NULL);

    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    // Запускаем процесс в замороженном состоянии
    if (!CreateProcessA(targetExe.c_str(), NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi)) {
        std::cout << "Failed to start process.\n";
        return 1;
    }

    // Выделяем память в чужом процессе под строку с путем к DLL
    size_t pathLen = strlen(dllPath) + 1;
    LPVOID allocMem = VirtualAllocEx(pi.hProcess, NULL, pathLen, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    WriteProcessMemory(pi.hProcess, allocMem, dllPath, pathLen, NULL);

    // Создаем удаленный поток, который вызывает LoadLibraryA
    HANDLE hThread = CreateRemoteThread(pi.hProcess, NULL, 0, (LPTHREAD_START_ROUTINE)LoadLibraryA, allocMem, 0, NULL);
    WaitForSingleObject(hThread, INFINITE);

    // Подчищаем память и закрываем хэндл потока инжектора
    VirtualFreeEx(pi.hProcess, allocMem, 0, MEM_RELEASE);
    CloseHandle(hThread);

    // Возобновляем основной поток программы
    ResumeThread(pi.hThread);

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    std::cout << "Hook injected successfully. Application resumed.\n";
    return 0;
}
