#define _CRT_SECURE_NO_WARNINGS
#include "phone_db.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define DB_MAGIC 0x50444231u
#define DB_MAP_NAME L"MyPhoneDB_Shared"

typedef struct {
  DWORD magic;
  DWORD version;
  DWORD recordCount;
  DWORD reserved[13];
  DBRecord records[DB_MAX_RECS];
} DBHeader;

static HANDLE g_hMap = NULL;
static DBHeader *g_db = NULL;

static void ToLowerCopy(char *dst, const char *src, size_t cap) {
  size_t i = 0;
  if (cap == 0)
    return;
  for (; src[i] && i < cap - 1; i++)
    dst[i] = (char)tolower((unsigned char)src[i]);
  dst[i] = 0;
}

static BOOL ContainsCI(const char *haystack, const char *needle) {
  if (!needle || !needle[0])
    return TRUE;
  if (!haystack)
    return FALSE;
  char h[256], n[256];
  ToLowerCopy(h, haystack, sizeof(h));
  ToLowerCopy(n, needle, sizeof(n));
  return strstr(h, n) != NULL;
}

static int ParseCsvLine(char *line, DBRecord *rec) {
  char *fields[8];
  int n = 0;
  char *p = line;
  fields[n++] = p;
  while (*p && n < 8) {
    if (*p == ';') {
      *p = 0;
      fields[n++] = p + 1;
    }
    p++;
  }
  if (n > 0) {
    char *last = fields[n - 1];
    size_t L = strlen(last);
    while (L > 0 && (last[L - 1] == '\r' || last[L - 1] == '\n'))
      last[--L] = 0;
  }
  if (n < 8)
    return 0;

  strncpy(rec->phone, fields[0], DB_PHONE_LEN - 1);
  strncpy(rec->lastName, fields[1], DB_NAME_LEN - 1);
  strncpy(rec->firstName, fields[2], DB_NAME_LEN - 1);
  strncpy(rec->middleName, fields[3], DB_NAME_LEN - 1);
  strncpy(rec->street, fields[4], DB_STREET_LEN - 1);
  strncpy(rec->house, fields[5], DB_ADDR_LEN - 1);
  strncpy(rec->building, fields[6], DB_ADDR_LEN - 1);
  strncpy(rec->apartment, fields[7], DB_ADDR_LEN - 1);
  return 1;
}

PHONEDB_API BOOL DB_Open(void) {
  if (g_db)
    return TRUE;
  g_hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                              sizeof(DBHeader), DB_MAP_NAME);
  if (!g_hMap)
    return FALSE;
  BOOL alreadyExisted = (GetLastError() == ERROR_ALREADY_EXISTS);
  g_db = (DBHeader *)MapViewOfFile(g_hMap, FILE_MAP_ALL_ACCESS, 0, 0,
                                   sizeof(DBHeader));
  if (!g_db) {
    CloseHandle(g_hMap);
    return FALSE;
  }
  if (!alreadyExisted || g_db->magic != DB_MAGIC) {
    g_db->magic = DB_MAGIC;
    g_db->version = 1;
    g_db->recordCount = 0;
  }
  return TRUE;
}

PHONEDB_API void DB_Close(void) {
  if (g_db) {
    UnmapViewOfFile(g_db);
    g_db = NULL;
  }
  if (g_hMap) {
    CloseHandle(g_hMap);
    g_hMap = NULL;
  }
}

PHONEDB_API DWORD DB_LoadFromText(const char *path) {
  if (!g_db)
    return (DWORD)-1;
  FILE *f = fopen(path, "r");
  if (!f)
    return (DWORD)-1;
  char line[512];
  DWORD count = 0;
  if (fgets(line, sizeof(line), f)) {
    if (!strstr(line, "Телефон")) {
      DBRecord r;
      ZeroMemory(&r, sizeof(r));
      if (ParseCsvLine(line, &r) && count < DB_MAX_RECS)
        g_db->records[count++] = r;
    }
  }
  while (fgets(line, sizeof(line), f) && count < DB_MAX_RECS) {
    DBRecord r;
    ZeroMemory(&r, sizeof(r));
    if (ParseCsvLine(line, &r))
      g_db->records[count++] = r;
  }
  fclose(f);
  g_db->recordCount = count;
  return count;
}

PHONEDB_API DWORD DB_Search(const char *phone, const char *lastName,
                            const char *firstName, const char *middleName,
                            const char *street, const char *house,
                            const char *building, const char *apartment,
                            DBRecord *results, DWORD maxResults) {
  if (!g_db)
    return 0;
  DWORD found = 0;
  for (DWORD i = 0; i < g_db->recordCount; i++) {
    DBRecord *r = &g_db->records[i];
    if (!ContainsCI(r->phone, phone) || !ContainsCI(r->lastName, lastName) ||
        !ContainsCI(r->firstName, firstName) ||
        !ContainsCI(r->middleName, middleName) ||
        !ContainsCI(r->street, street) || !ContainsCI(r->house, house) ||
        !ContainsCI(r->building, building) ||
        !ContainsCI(r->apartment, apartment))
      continue;
    if (results && found < maxResults)
      results[found] = *r;
    found++;
  }
  return found;
}
