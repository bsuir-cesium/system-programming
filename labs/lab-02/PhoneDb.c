#define PHONE_DB_EXPORTS
#include "PhoneDb.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define PHONE_DB_MAGIC "MSKPBK1"
#define PHONE_DB_VERSION 1
#define PHONE_DB_DEFAULT_MAPPING_PREFIX "Local\\MinskPhoneBookDb_"

typedef struct PhoneDbHeader {
    char magic[8];
    DWORD version;
    DWORD recordSize;
    DWORD capacity;
    DWORD count;
    DWORD reserved[12];
} PhoneDbHeader;

static HANDLE g_dbFile = NULL;
static HANDLE g_dbMapping = NULL;
static HANDLE g_mutex = NULL;
static PhoneDbHeader *g_header = NULL;
static PhoneRecord *g_records = NULL;
static char g_lastError[PHONE_DB_ERROR_SIZE] = "No error";

static void setLastErrorText(const char *format, ...)
{
    va_list args;

    va_start(args, format);
    vsnprintf(g_lastError, sizeof(g_lastError), format, args);
    g_lastError[sizeof(g_lastError) - 1] = '\0';
    va_end(args);
}

static ULONGLONG databaseSize(DWORD capacity)
{
    return sizeof(PhoneDbHeader) + ((ULONGLONG)capacity * sizeof(PhoneRecord));
}

static void copyField(char *destination, const char *source)
{
    if (source == NULL) {
        destination[0] = '\0';
        return;
    }

    strncpy(destination, source, PHONE_DB_FIELD_SIZE - 1);
    destination[PHONE_DB_FIELD_SIZE - 1] = '\0';
}

static void trim(char *text)
{
    char *start = text;
    char *end;

    while (*start != '\0' && isspace((unsigned char)*start)) {
        ++start;
    }

    if (start != text) {
        memmove(text, start, strlen(start) + 1);
    }

    end = text + strlen(text);
    while (end > text && isspace((unsigned char)*(end - 1))) {
        --end;
    }

    *end = '\0';
}

static DWORD hashPath(const char *path)
{
    DWORD hash = 2166136261u;

    while (*path != '\0') {
        hash ^= (unsigned char)tolower((unsigned char)*path);
        hash *= 16777619u;
        ++path;
    }

    return hash;
}

static void buildObjectNames(const char *dbPath, char *mappingName, char *mutexName)
{
    char fullPath[MAX_PATH];
    DWORD hash;

    if (GetFullPathNameA(dbPath, MAX_PATH, fullPath, NULL) == 0) {
        lstrcpynA(fullPath, dbPath, MAX_PATH);
    }

    hash = hashPath(fullPath);
    wsprintfA(mappingName, "%s%08lX", PHONE_DB_DEFAULT_MAPPING_PREFIX, hash);
    wsprintfA(mutexName, "Local\\MinskPhoneBookDbMutex_%08lX", hash);
}

static BOOL lockDatabase(void)
{
    DWORD waitResult;

    if (g_mutex == NULL) {
        setLastErrorText("Database is not open");
        return FALSE;
    }

    waitResult = WaitForSingleObject(g_mutex, INFINITE);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) {
        setLastErrorText("Cannot lock database, WinAPI error %lu", GetLastError());
        return FALSE;
    }

    return TRUE;
}

static void unlockDatabase(void)
{
    if (g_mutex != NULL) {
        ReleaseMutex(g_mutex);
    }
}

static BOOL isHeaderValid(const PhoneDbHeader *header)
{
    return memcmp(header->magic, PHONE_DB_MAGIC, strlen(PHONE_DB_MAGIC)) == 0 &&
           header->version == PHONE_DB_VERSION &&
           header->recordSize == sizeof(PhoneRecord) &&
           header->capacity > 0 &&
           header->count <= header->capacity;
}

static void initializeHeader(PhoneDbHeader *header, DWORD capacity)
{
    ZeroMemory(header, sizeof(*header));
    memcpy(header->magic, PHONE_DB_MAGIC, strlen(PHONE_DB_MAGIC));
    header->version = PHONE_DB_VERSION;
    header->recordSize = sizeof(PhoneRecord);
    header->capacity = capacity;
    header->count = 0;
}

static int readExistingCapacity(HANDLE file, DWORD fallbackCapacity, DWORD *capacity)
{
    PhoneDbHeader header;
    LARGE_INTEGER fileSize;
    DWORD bytesRead;

    *capacity = fallbackCapacity;

    if (!GetFileSizeEx(file, &fileSize)) {
        setLastErrorText("Cannot read database size, WinAPI error %lu", GetLastError());
        return 0;
    }

    if (fileSize.QuadPart < (LONGLONG)sizeof(PhoneDbHeader)) {
        return 1;
    }

    SetFilePointer(file, 0, NULL, FILE_BEGIN);
    if (!ReadFile(file, &header, sizeof(header), &bytesRead, NULL) ||
        bytesRead != sizeof(header)) {
        setLastErrorText("Cannot read database header, WinAPI error %lu", GetLastError());
        return 0;
    }

    if (isHeaderValid(&header)) {
        *capacity = header.capacity;
    }

    return 1;
}

static int ensureFileSize(HANDLE file, DWORD capacity)
{
    ULONGLONG requiredSize = databaseSize(capacity);
    LARGE_INTEGER size;

    size.QuadPart = (LONGLONG)requiredSize;
    if (!SetFilePointerEx(file, size, NULL, FILE_BEGIN) || !SetEndOfFile(file)) {
        setLastErrorText("Cannot resize database file, WinAPI error %lu", GetLastError());
        return 0;
    }

    SetFilePointer(file, 0, NULL, FILE_BEGIN);
    return 1;
}

static int openTextMapping(
    const char *path,
    HANDLE *file,
    HANDLE *mapping,
    const char **view,
    DWORD *size
)
{
    LARGE_INTEGER fileSize;

    *file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL);

    if (*file == INVALID_HANDLE_VALUE) {
        setLastErrorText("Cannot open text file '%s', WinAPI error %lu", path, GetLastError());
        return 0;
    }

    if (!GetFileSizeEx(*file, &fileSize) || fileSize.QuadPart > 0xFFFFFFFF) {
        setLastErrorText("Unsupported text file size");
        CloseHandle(*file);
        *file = NULL;
        return 0;
    }

    *size = (DWORD)fileSize.QuadPart;
    if (*size == 0) {
        setLastErrorText("Text file is empty");
        CloseHandle(*file);
        *file = NULL;
        return 0;
    }

    *mapping = CreateFileMappingA(*file, NULL, PAGE_READONLY, 0, 0, NULL);
    if (*mapping == NULL) {
        setLastErrorText("Cannot create text file mapping, WinAPI error %lu", GetLastError());
        CloseHandle(*file);
        *file = NULL;
        return 0;
    }

    *view = (const char *)MapViewOfFile(*mapping, FILE_MAP_READ, 0, 0, 0);
    if (*view == NULL) {
        setLastErrorText("Cannot map text file, WinAPI error %lu", GetLastError());
        CloseHandle(*mapping);
        CloseHandle(*file);
        *mapping = NULL;
        *file = NULL;
        return 0;
    }

    return 1;
}

static int parseLine(const char *line, PhoneRecord *record)
{
    char buffer[1024];
    char *fields[8];
    char *current;
    int fieldCount = 0;

    strncpy(buffer, line, sizeof(buffer) - 1);
    buffer[sizeof(buffer) - 1] = '\0';
    current = buffer;

    while (fieldCount < 8) {
        fields[fieldCount++] = current;
        current = strchr(current, ',');
        if (current == NULL) {
            break;
        }
        *current = '\0';
        ++current;
    }

    if (fieldCount == 1) {
        fieldCount = 0;
        strncpy(buffer, line, sizeof(buffer) - 1);
        buffer[sizeof(buffer) - 1] = '\0';
        current = buffer;

        while (fieldCount < 8) {
            fields[fieldCount++] = current;
            current = strchr(current, ';');
            if (current == NULL) {
                break;
            }
            *current = '\0';
            ++current;
        }
    }

    if (fieldCount < 8) {
        return 0;
    }

    for (fieldCount = 0; fieldCount < 8; ++fieldCount) {
        trim(fields[fieldCount]);
    }

    copyField(record->phone, fields[0]);
    copyField(record->surname, fields[1]);
    copyField(record->name, fields[2]);
    copyField(record->patronymic, fields[3]);
    copyField(record->street, fields[4]);
    copyField(record->house, fields[5]);
    copyField(record->building, fields[6]);
    copyField(record->apartment, fields[7]);

    return record->phone[0] != '\0';
}

static BOOL looksLikeHeader(const char *line)
{
    char first;

    while (*line != '\0' && isspace((unsigned char)*line)) {
        ++line;
    }

    first = *line;
    return first != '+' && !isdigit((unsigned char)first);
}

static int utf8ToWide(const char *source, wchar_t *destination, int destinationSize)
{
    int written = MultiByteToWideChar(
        CP_UTF8,
        0,
        source,
        -1,
        destination,
        destinationSize
    );

    if (written == 0) {
        written = MultiByteToWideChar(
            CP_ACP,
            0,
            source,
            -1,
            destination,
            destinationSize
        );
    }

    if (written == 0 && destinationSize > 0) {
        destination[0] = L'\0';
    }

    return written;
}

static BOOL containsIgnoreCase(const char *text, const char *fragment)
{
    wchar_t wideText[PHONE_DB_FIELD_SIZE];
    wchar_t wideFragment[PHONE_DB_FIELD_SIZE];

    if (fragment == NULL || fragment[0] == '\0') {
        return TRUE;
    }

    if (text == NULL || text[0] == '\0') {
        return FALSE;
    }

    utf8ToWide(text, wideText, PHONE_DB_FIELD_SIZE);
    utf8ToWide(fragment, wideFragment, PHONE_DB_FIELD_SIZE);
    CharLowerBuffW(wideText, (DWORD)wcslen(wideText));
    CharLowerBuffW(wideFragment, (DWORD)wcslen(wideFragment));

    return wcsstr(wideText, wideFragment) != NULL;
}

static BOOL recordMatches(const PhoneRecord *record, const PhoneSearchCriteria *criteria)
{
    if (criteria == NULL) {
        return TRUE;
    }

    return containsIgnoreCase(record->phone, criteria->phone) &&
           containsIgnoreCase(record->surname, criteria->surname) &&
           containsIgnoreCase(record->name, criteria->name) &&
           containsIgnoreCase(record->patronymic, criteria->patronymic) &&
           containsIgnoreCase(record->street, criteria->street) &&
           containsIgnoreCase(record->house, criteria->house) &&
           containsIgnoreCase(record->building, criteria->building) &&
           containsIgnoreCase(record->apartment, criteria->apartment);
}

PHONE_DB_API int WINAPI PhoneDbOpen(const char *dbPath, DWORD maxRecords)
{
    char mappingName[128];
    char mutexName[128];
    DWORD capacity;
    ULONGLONG size;

    if (dbPath == NULL || dbPath[0] == '\0') {
        setLastErrorText("Database path is empty");
        return 0;
    }

    if (maxRecords == 0) {
        setLastErrorText("Database capacity must be greater than zero");
        return 0;
    }

    PhoneDbClose();
    buildObjectNames(dbPath, mappingName, mutexName);

    g_mutex = CreateMutexA(NULL, FALSE, mutexName);
    if (g_mutex == NULL) {
        setLastErrorText("Cannot create mutex, WinAPI error %lu", GetLastError());
        return 0;
    }

    if (!lockDatabase()) {
        PhoneDbClose();
        return 0;
    }

    g_dbFile = CreateFileA(
        dbPath,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );

    if (g_dbFile == INVALID_HANDLE_VALUE) {
        setLastErrorText("Cannot open database file '%s', WinAPI error %lu", dbPath, GetLastError());
        g_dbFile = NULL;
        unlockDatabase();
        PhoneDbClose();
        return 0;
    }

    if (!readExistingCapacity(g_dbFile, maxRecords, &capacity) ||
        !ensureFileSize(g_dbFile, capacity)) {
        unlockDatabase();
        PhoneDbClose();
        return 0;
    }

    size = databaseSize(capacity);
    g_dbMapping = CreateFileMappingA(
        g_dbFile,
        NULL,
        PAGE_READWRITE,
        (DWORD)(size >> 32),
        (DWORD)(size & 0xFFFFFFFFu),
        mappingName
    );

    if (g_dbMapping == NULL) {
        setLastErrorText("Cannot create database mapping, WinAPI error %lu", GetLastError());
        unlockDatabase();
        PhoneDbClose();
        return 0;
    }

    g_header = (PhoneDbHeader *)MapViewOfFile(g_dbMapping, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (g_header == NULL) {
        setLastErrorText("Cannot map database file, WinAPI error %lu", GetLastError());
        unlockDatabase();
        PhoneDbClose();
        return 0;
    }

    if (!isHeaderValid(g_header)) {
        initializeHeader(g_header, capacity);
    }

    g_records = (PhoneRecord *)((BYTE *)g_header + sizeof(PhoneDbHeader));
    unlockDatabase();
    setLastErrorText("No error");
    return 1;
}

PHONE_DB_API void WINAPI PhoneDbClose(void)
{
    if (g_header != NULL) {
        FlushViewOfFile(g_header, 0);
        UnmapViewOfFile(g_header);
        g_header = NULL;
        g_records = NULL;
    }

    if (g_dbMapping != NULL) {
        CloseHandle(g_dbMapping);
        g_dbMapping = NULL;
    }

    if (g_dbFile != NULL) {
        CloseHandle(g_dbFile);
        g_dbFile = NULL;
    }

    if (g_mutex != NULL) {
        CloseHandle(g_mutex);
        g_mutex = NULL;
    }
}

PHONE_DB_API int WINAPI PhoneDbLoadTextFile(const char *textPath)
{
    HANDLE textFile = NULL;
    HANDLE textMapping = NULL;
    const char *text = NULL;
    DWORD textSize = 0;
    DWORD position = 0;
    DWORD loaded = 0;
    BOOL firstLine = TRUE;

    if (g_header == NULL || g_records == NULL) {
        setLastErrorText("Database is not open");
        return 0;
    }

    if (textPath == NULL || textPath[0] == '\0') {
        setLastErrorText("Text file path is empty");
        return 0;
    }

    if (!openTextMapping(textPath, &textFile, &textMapping, &text, &textSize)) {
        return 0;
    }

    if (!lockDatabase()) {
        UnmapViewOfFile(text);
        CloseHandle(textMapping);
        CloseHandle(textFile);
        return 0;
    }

    g_header->count = 0;

    while (position < textSize) {
        char line[1024];
        DWORD length = 0;
        PhoneRecord record;

        while (position < textSize &&
               text[position] != '\n' &&
               text[position] != '\r' &&
               length < sizeof(line) - 1) {
            line[length++] = text[position++];
        }

        while (position < textSize && (text[position] == '\n' || text[position] == '\r')) {
            ++position;
        }

        line[length] = '\0';
        trim(line);

        if (line[0] == '\0') {
            continue;
        }

        if (firstLine && looksLikeHeader(line)) {
            firstLine = FALSE;
            continue;
        }

        firstLine = FALSE;
        ZeroMemory(&record, sizeof(record));

        if (!parseLine(line, &record)) {
            continue;
        }

        if (g_header->count >= g_header->capacity) {
            setLastErrorText("Database capacity exceeded after %lu records", loaded);
            unlockDatabase();
            UnmapViewOfFile(text);
            CloseHandle(textMapping);
            CloseHandle(textFile);
            return 0;
        }

        g_records[g_header->count++] = record;
        ++loaded;
    }

    FlushViewOfFile(g_header, 0);
    unlockDatabase();
    UnmapViewOfFile(text);
    CloseHandle(textMapping);
    CloseHandle(textFile);
    setLastErrorText("Loaded %lu records", loaded);
    return 1;
}

PHONE_DB_API DWORD WINAPI PhoneDbGetCount(void)
{
    DWORD count = 0;

    if (g_header == NULL) {
        return 0;
    }

    if (!lockDatabase()) {
        return 0;
    }

    count = g_header->count;
    unlockDatabase();
    return count;
}

PHONE_DB_API DWORD WINAPI PhoneDbGetCapacity(void)
{
    DWORD capacity = 0;

    if (g_header == NULL) {
        return 0;
    }

    if (!lockDatabase()) {
        return 0;
    }

    capacity = g_header->capacity;
    unlockDatabase();
    return capacity;
}

PHONE_DB_API int WINAPI PhoneDbGetRecord(DWORD index, PhoneRecord *outRecord)
{
    if (g_header == NULL || g_records == NULL) {
        setLastErrorText("Database is not open");
        return 0;
    }

    if (outRecord == NULL) {
        setLastErrorText("Output record pointer is NULL");
        return 0;
    }

    if (!lockDatabase()) {
        return 0;
    }

    if (index >= g_header->count) {
        setLastErrorText("Record index %lu is out of range", index);
        unlockDatabase();
        return 0;
    }

    *outRecord = g_records[index];
    unlockDatabase();
    setLastErrorText("No error");
    return 1;
}

PHONE_DB_API int WINAPI PhoneDbSearch(
    const PhoneSearchCriteria *criteria,
    PhoneRecordCallback callback,
    void *userData,
    DWORD *foundCount
)
{
    DWORD i;
    DWORD found = 0;

    if (g_header == NULL || g_records == NULL) {
        setLastErrorText("Database is not open");
        return 0;
    }

    if (callback == NULL) {
        setLastErrorText("Search callback is NULL");
        return 0;
    }

    if (!lockDatabase()) {
        return 0;
    }

    for (i = 0; i < g_header->count; ++i) {
        if (recordMatches(&g_records[i], criteria)) {
            ++found;
            if (!callback(&g_records[i], i, userData)) {
                break;
            }
        }
    }

    unlockDatabase();

    if (foundCount != NULL) {
        *foundCount = found;
    }

    setLastErrorText("Found %lu records", found);
    return 1;
}

PHONE_DB_API const char *WINAPI PhoneDbGetLastErrorText(void)
{
    return g_lastError;
}
