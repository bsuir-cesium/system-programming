#pragma once
#include <windows.h>

#ifdef PHONEDB_EXPORTS
#define PHONEDB_API __declspec(dllexport)
#else
#define PHONEDB_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DB_PHONE_LEN 20
#define DB_NAME_LEN 32
#define DB_STREET_LEN 64
#define DB_ADDR_LEN 8
#define DB_MAX_RECS 100000

typedef struct {
  char phone[DB_PHONE_LEN];
  char lastName[DB_NAME_LEN];
  char firstName[DB_NAME_LEN];
  char middleName[DB_NAME_LEN];
  char street[DB_STREET_LEN];
  char house[DB_ADDR_LEN];
  char building[DB_ADDR_LEN];
  char apartment[DB_ADDR_LEN];
} DBRecord;

PHONEDB_API BOOL DB_Open(void);
PHONEDB_API void DB_Close(void);
PHONEDB_API DWORD DB_LoadFromText(const char *path);
PHONEDB_API DWORD DB_Search(const char *phone, const char *lastName,
                            const char *firstName, const char *middleName,
                            const char *street, const char *house,
                            const char *building, const char *apartment,
                            DBRecord *results, DWORD maxResults);

#ifdef __cplusplus
}
#endif
