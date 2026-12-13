#ifndef PHONE_DB_H
#define PHONE_DB_H

#include <windows.h>

#ifdef PHONE_DB_EXPORTS
#define PHONE_DB_API __declspec(dllexport)
#else
#define PHONE_DB_API __declspec(dllimport)
#endif

#define PHONE_DB_FIELD_SIZE 64
#define PHONE_DB_ERROR_SIZE 256

typedef struct PhoneRecord {
    char phone[PHONE_DB_FIELD_SIZE];
    char surname[PHONE_DB_FIELD_SIZE];
    char name[PHONE_DB_FIELD_SIZE];
    char patronymic[PHONE_DB_FIELD_SIZE];
    char street[PHONE_DB_FIELD_SIZE];
    char house[PHONE_DB_FIELD_SIZE];
    char building[PHONE_DB_FIELD_SIZE];
    char apartment[PHONE_DB_FIELD_SIZE];
} PhoneRecord;

typedef struct PhoneSearchCriteria {
    char phone[PHONE_DB_FIELD_SIZE];
    char surname[PHONE_DB_FIELD_SIZE];
    char name[PHONE_DB_FIELD_SIZE];
    char patronymic[PHONE_DB_FIELD_SIZE];
    char street[PHONE_DB_FIELD_SIZE];
    char house[PHONE_DB_FIELD_SIZE];
    char building[PHONE_DB_FIELD_SIZE];
    char apartment[PHONE_DB_FIELD_SIZE];
} PhoneSearchCriteria;

typedef BOOL (CALLBACK *PhoneRecordCallback)(
    const PhoneRecord *record,
    DWORD index,
    void *userData
);

PHONE_DB_API int WINAPI PhoneDbOpen(const char *dbPath, DWORD maxRecords);
PHONE_DB_API void WINAPI PhoneDbClose(void);
PHONE_DB_API int WINAPI PhoneDbLoadTextFile(const char *textPath);
PHONE_DB_API DWORD WINAPI PhoneDbGetCount(void);
PHONE_DB_API DWORD WINAPI PhoneDbGetCapacity(void);
PHONE_DB_API int WINAPI PhoneDbGetRecord(DWORD index, PhoneRecord *outRecord);
PHONE_DB_API int WINAPI PhoneDbSearch(
    const PhoneSearchCriteria *criteria,
    PhoneRecordCallback callback,
    void *userData,
    DWORD *foundCount
);
PHONE_DB_API const char *WINAPI PhoneDbGetLastErrorText(void);

#endif
