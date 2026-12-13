#include <windows.h>
#include <iostream>

int main() {
    std::cout << "Target app started. Press Enter to open a file..." << std::endl;
    std::cin.get();

    // Провоцируем вызов NtCreateFile
    HANDLE hFile = CreateFileA("dummy_test.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        CloseHandle(hFile);
    }

    std::cout << "File created. Press Enter to read registry..." << std::endl;
    std::cin.get();

    // Провоцируем вызов RegOpenKeyEx
    HKEY hKey;
    RegOpenKeyExA(HKEY_CURRENT_USER, "Console", 0, KEY_READ, &hKey);
    RegCloseKey(hKey);

    std::cout << "Done. Press Enter to exit." << std::endl;
    std::cin.get();
    return 0;
}
