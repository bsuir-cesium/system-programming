#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "PhoneDb.h"

typedef int (WINAPI *PhoneDbOpenFunc)(const char *, DWORD);
typedef void (WINAPI *PhoneDbCloseFunc)(void);
typedef int (WINAPI *PhoneDbLoadTextFileFunc)(const char *);
typedef DWORD (WINAPI *PhoneDbGetCountFunc)(void);
typedef DWORD (WINAPI *PhoneDbGetCapacityFunc)(void);
typedef int (WINAPI *PhoneDbGetRecordFunc)(DWORD, PhoneRecord *);
typedef int (WINAPI *PhoneDbSearchFunc)(
    const PhoneSearchCriteria *,
    PhoneRecordCallback,
    void *,
    DWORD *
);
typedef const char *(WINAPI *PhoneDbGetLastErrorTextFunc)(void);

typedef struct PhoneDbApi {
    HMODULE dll;
    PhoneDbOpenFunc open;
    PhoneDbCloseFunc close;
    PhoneDbLoadTextFileFunc loadTextFile;
    PhoneDbGetCountFunc getCount;
    PhoneDbGetCapacityFunc getCapacity;
    PhoneDbGetRecordFunc getRecord;
    PhoneDbSearchFunc search;
    PhoneDbGetLastErrorTextFunc getLastErrorText;
} PhoneDbApi;

static int readLine(const char *prompt, char *buffer, size_t size)
{
    printf("%s", prompt);

    if (fgets(buffer, (int)size, stdin) == NULL) {
        buffer[0] = '\0';
        return 0;
    }

    buffer[strcspn(buffer, "\r\n")] = '\0';
    return 1;
}

static void printRecord(const PhoneRecord *record, DWORD index)
{
    printf(
        "%3lu | %15s | %-16s | %-16s | %14s | %18s | %4s | %6s | %4s\n",
        index,
        record->phone,
        record->surname,
        record->name,
        record->patronymic,
        record->street,
        record->house,
        record->building,
        record->apartment
    );
}

static void printHeader(void)
{
    printf(
        "----+-----------------+----------------+------------+----------------+--------------------+------+--------+------\n"
    );
    printf(
        " #  | Телефон         | Фамилия        | Имя        | Отчество       | Улица              | Дом  | Корпус | Кв. \n"
    );
    printf(
        "----+-----------------+----------------+------------+----------------+--------------------+------+--------+------\n"
    );
}

static BOOL CALLBACK printSearchResult(const PhoneRecord *record, DWORD index, void *userData)
{
    DWORD *printed = (DWORD *)userData;

    if (*printed == 0) {
        printHeader();
    }

    printRecord(record, index);
    ++(*printed);
    return TRUE;
}

static FARPROC loadRequiredProc(HMODULE dll, const char *name)
{
    FARPROC proc = GetProcAddress(dll, name);

    if (proc == NULL) {
        printf("Не найдена функция %s в PhoneDb.dll\n", name);
    }

    return proc;
}

static int loadApi(PhoneDbApi *api)
{
    ZeroMemory(api, sizeof(*api));
    api->dll = LoadLibraryA("PhoneDb.dll");

    if (api->dll == NULL) {
        printf("Не удалось загрузить PhoneDb.dll. Код ошибки WinAPI: %lu\n", GetLastError());
        return 0;
    }

    api->open = (PhoneDbOpenFunc)loadRequiredProc(api->dll, "PhoneDbOpen");
    api->close = (PhoneDbCloseFunc)loadRequiredProc(api->dll, "PhoneDbClose");
    api->loadTextFile = (PhoneDbLoadTextFileFunc)loadRequiredProc(api->dll, "PhoneDbLoadTextFile");
    api->getCount = (PhoneDbGetCountFunc)loadRequiredProc(api->dll, "PhoneDbGetCount");
    api->getCapacity = (PhoneDbGetCapacityFunc)loadRequiredProc(api->dll, "PhoneDbGetCapacity");
    api->getRecord = (PhoneDbGetRecordFunc)loadRequiredProc(api->dll, "PhoneDbGetRecord");
    api->search = (PhoneDbSearchFunc)loadRequiredProc(api->dll, "PhoneDbSearch");
    api->getLastErrorText = (PhoneDbGetLastErrorTextFunc)loadRequiredProc(api->dll, "PhoneDbGetLastErrorText");

    if (api->open == NULL ||
        api->close == NULL ||
        api->loadTextFile == NULL ||
        api->getCount == NULL ||
        api->getCapacity == NULL ||
        api->getRecord == NULL ||
        api->search == NULL ||
        api->getLastErrorText == NULL) {
        FreeLibrary(api->dll);
        ZeroMemory(api, sizeof(*api));
        return 0;
    }

    return 1;
}

static void unloadApi(PhoneDbApi *api)
{
    if (api->close != NULL) {
        api->close();
    }

    if (api->dll != NULL) {
        FreeLibrary(api->dll);
    }

    ZeroMemory(api, sizeof(*api));
}

static void showAllRecords(const PhoneDbApi *api)
{
    DWORD count = api->getCount();
    DWORD i;

    if (count == 0) {
        printf("База данных пуста.\n");
        return;
    }

    printHeader();
    for (i = 0; i < count; ++i) {
        PhoneRecord record;

        if (api->getRecord(i, &record)) {
            printRecord(&record, i);
        }
    }
}

static void searchRecords(const PhoneDbApi *api)
{
    PhoneSearchCriteria criteria;
    DWORD printed = 0;
    DWORD found = 0;

    ZeroMemory(&criteria, sizeof(criteria));

    printf("Введите только нужные поля. Пустые поля не участвуют в поиске.\n");
    if (!readLine("Телефон: ", criteria.phone, sizeof(criteria.phone)) ||
        !readLine("Фамилия: ", criteria.surname, sizeof(criteria.surname)) ||
        !readLine("Имя: ", criteria.name, sizeof(criteria.name)) ||
        !readLine("Отчество: ", criteria.patronymic, sizeof(criteria.patronymic)) ||
        !readLine("Улица: ", criteria.street, sizeof(criteria.street)) ||
        !readLine("Дом: ", criteria.house, sizeof(criteria.house)) ||
        !readLine("Корпус: ", criteria.building, sizeof(criteria.building)) ||
        !readLine("Квартира: ", criteria.apartment, sizeof(criteria.apartment))) {
        printf("Ввод завершен.\n");
        return;
    }

    if (!api->search(&criteria, printSearchResult, &printed, &found)) {
        printf("Ошибка поиска: %s\n", api->getLastErrorText());
        return;
    }

    if (printed == 0) {
        printf("Записи не найдены.\n");
    } else {
        printf("Найдено записей: %lu\n", found);
    }
}

static void loadTextFile(const PhoneDbApi *api)
{
    char path[MAX_PATH];

    if (!readLine("Путь к текстовому справочнику: ", path, sizeof(path))) {
        printf("Ввод завершен.\n");
        return;
    }

    if (!api->loadTextFile(path)) {
        printf("Ошибка загрузки: %s\n", api->getLastErrorText());
        return;
    }

    printf("%s\n", api->getLastErrorText());
}

static void printMenu(void)
{
    printf("\n");
    printf("1 - загрузить справочник из текстового файла\n");
    printf("2 - показать все записи\n");
    printf("3 - гибкий поиск\n");
    printf("4 - сведения о базе\n");
    printf("0 - выход\n");
}

int main(void)
{
    PhoneDbApi api;
    char command[16];

    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);

    if (!loadApi(&api)) {
        return 1;
    }

    if (!api.open("phonebook.db", 1000)) {
        printf("Ошибка открытия базы: %s\n", api.getLastErrorText());
        unloadApi(&api);
        return 1;
    }

    printf("Телефонный справочник Минска. База: phonebook.db\n");

    for (;;) {
        printMenu();
        if (!readLine("Команда: ", command, sizeof(command))) {
            break;
        }

        if (strcmp(command, "0") == 0) {
            break;
        } else if (strcmp(command, "1") == 0) {
            loadTextFile(&api);
        } else if (strcmp(command, "2") == 0) {
            showAllRecords(&api);
        } else if (strcmp(command, "3") == 0) {
            searchRecords(&api);
        } else if (strcmp(command, "4") == 0) {
            printf(
                "Записей: %lu, вместимость: %lu\n",
                api.getCount(),
                api.getCapacity()
            );
        } else {
            printf("Неизвестная команда.\n");
        }
    }

    unloadApi(&api);
    return 0;
}
