#include <windows.h>
#include <cstdio>
#include <cstring>

int main() {
    // GetTempFileName создает пустой файл с уникальным именем в папке TEMP.
    wchar_t temp[MAX_PATH], path[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, temp) || !GetTempFileNameW(temp, L"lab", 0, path)) return 1;
    // Повторно открываем уже созданный файл для чтения и записи.
    HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 1;
    const char text[] = "Lab6 test";
    char buffer[sizeof(text)]{};
    DWORD count = 0;
    // Проверяем и успешность WinAPI, и фактическое количество записанных байтов.
    bool ok = WriteFile(file, text, sizeof(text), &count, nullptr) && count == sizeof(text);
    // После записи указатель стоит в конце файла; перед чтением возвращаемся в начало.
    ok = SetFilePointer(file, 0, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER && ok;
    ok = ReadFile(file, buffer, sizeof(buffer), &count, nullptr) && count == sizeof(text) && ok;
    // Сравнение проверяет данные, а не только факт выполнения ReadFile.
    ok = std::memcmp(buffer, text, sizeof(text)) == 0 && ok;
    // Сначала закрываем файл, затем удаляем его по имени.
    CloseHandle(file);
    ok = DeleteFileW(path) && ok;

    // Уникальный ключ в HKCU не затрагивает другую копию демо и не требует администратора.
    wchar_t keyPath[128];
    swprintf(keyPath, 128, L"Software\\Lab6Demo-%lu", GetCurrentProcessId());
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, keyPath, 0, nullptr, 0,
                         KEY_READ | KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS) return 1;
    // Значение Answer имеет тип REG_DWORD; записываем число 42 и читаем его обратно.
    DWORD value = 42, read = 0, bytes = sizeof(read), type = 0;
    ok = RegSetValueExW(key, L"Answer", 0, REG_DWORD,
                       reinterpret_cast<const BYTE*>(&value), sizeof(value)) == ERROR_SUCCESS && ok;
    ok = RegQueryValueExW(key, L"Answer", nullptr, &type,
                         reinterpret_cast<BYTE*>(&read), &bytes) == ERROR_SUCCESS && ok;
    // Проверяем, что и число, и тип прочитались правильно.
    ok = read == value && type == REG_DWORD && ok;
    // Убираем созданное значение, закрываем ключ, затем удаляем сам ключ.
    ok = RegDeleteValueW(key, L"Answer") == ERROR_SUCCESS && ok;
    RegCloseKey(key);
    ok = RegDeleteKeyW(HKEY_CURRENT_USER, keyPath) == ERROR_SUCCESS && ok;
    // Вывод в консоль тоже может попасть в журнал как NtWriteFile.
    puts(ok ? "File and registry operations: OK" : "Demo failed");
    return ok ? 0 : 1;
}
