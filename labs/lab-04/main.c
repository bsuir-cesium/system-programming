#define _CRT_SECURE_NO_WARNINGS
#include "phone_db.h"
#include <commdlg.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "PhoneDB.lib")
#pragma warning(                                                               \
    disable : 4267) // Отключаем предупреждение о преобразовании size_t

#define NUM_WORKERS 4

// ID элементов интерфейса
#define ID_BTN_LOAD_DB 101
#define ID_BTN_SHOW_DB 102
#define ID_BTN_START 103
#define ID_EDIT_DB 104
#define ID_EDIT_QUERIES 105
#define ID_BTN_SELECT_DB 106
#define ID_BTN_SELECT_QUERIES 107
#define ID_LIST_DB 108

// Структура для передачи данных воркерам
typedef struct {
  HANDLE hTaskPipeRead;
  HANDLE hResultPipeWrite;
  int workerId;
} WorkerContext;

// Функция добавления строки в список на экране
void AddToList(HWND hwnd, const char *text) {
  HWND hList = GetDlgItem(hwnd, ID_LIST_DB);
  WCHAR wbuf[512];
  MultiByteToWideChar(CP_ACP, 0, text, -1, wbuf, 512);
  SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)wbuf);
  // Прокрутка вниз
  int count = SendMessageW(hList, LB_GETCOUNT, 0, 0);
  SendMessageW(hList, LB_SETTOPINDEX, count - 1, 0);
}

// --- ФУНКЦИЯ ВОРКЕРА (Слушает трубу, ищет, отвечает) ---
DWORD WINAPI WorkerThread(LPVOID lpParam) {
  WorkerContext *ctx = (WorkerContext *)lpParam;
  char task[256];
  DWORD bytesRead;

  while (1) {
    // Читаем задачу из трубы (блокирующая операция)
    if (!ReadFile(ctx->hTaskPipeRead, task, sizeof(task) - 1, &bytesRead,
                  NULL) ||
        bytesRead == 0)
      break;
    task[bytesRead] = '\0';
    if (strcmp(task, "EXIT") == 0)
      break;

    // Парсим запрос формата "Поле:Значение"
    char *colon = strchr(task, ':');
    char *field = task;
    char *value = "";

    if (colon) {
      *colon = '\0';
      value = colon + 1;
      while (*value == ' ')
        value++; // Убираем пробелы
    } else {
      field = "Везде";
      value = task;
    }

    DBRecord results[100];
    DWORD found = 0;

    // Ищем в зависимости от указанного поля
    if (_stricmp(field, "Фамилия") == 0) {
      found = DB_Search("", value, "", "", "", "", "", "", results, 100);
    } else if (_stricmp(field, "Улица") == 0) {
      found = DB_Search("", "", "", "", value, "", "", "", results, 100);
    } else if (_stricmp(field, "Телефон") == 0) {
      found = DB_Search(value, "", "", "", "", "", "", "", results, 100);
    } else {
      // Если поле не указано, ищем везде
      found = DB_Search(value, value, value, value, value, value, value, value,
                        results, 100);
    }

    // Формируем строку отчета для главного потока
    char reportBuffer[4096];
    int offset = sprintf(
        reportBuffer, "\r\n[Поток %d] Поиск '%s' по полю '%s'. Найдено: %u\r\n",
        ctx->workerId, value, field, found);

    if (found == 0) {
      offset += sprintf(reportBuffer + offset, "  (Совпадений не найдено)\r\n");
    } else {
      for (DWORD i = 0; i < found && i < 5; i++) {
        offset += sprintf(reportBuffer + offset, "  - %s %s %s (Тел: %s)\r\n",
                          results[i].lastName, results[i].firstName,
                          results[i].street, results[i].phone);
      }
      if (found > 5)
        offset +=
            sprintf(reportBuffer + offset, "  ... и еще %u\r\n", found - 5);
    }
    offset += sprintf(reportBuffer + offset,
                      "-----------------------------------\r\n");

    // Отправляем результат обратно
    DWORD bytesWritten;
    WriteFile(ctx->hResultPipeWrite, reportBuffer, strlen(reportBuffer),
              &bytesWritten, NULL);
  }
  return 0;
}

// --- ФУНКЦИЯ ЗАГРУЗКИ БД В ПАМЯТЬ ---
void LoadDatabase(HWND hwnd) {
  char dbPath[256];
  GetWindowTextA(GetDlgItem(hwnd, ID_EDIT_DB), dbPath, 256);

  if (!DB_Open()) {
    MessageBoxW(hwnd, L"Ошибка открытия БД в памяти", L"Ошибка", MB_ICONERROR);
    return;
  }

  DWORD loaded = DB_LoadFromText(dbPath);
  if (loaded == (DWORD)-1) {
    MessageBoxW(hwnd,
                L"Не удалось прочитать файл БД!\nПроверьте, что файл "
                L"существует и путь верный.",
                L"Ошибка", MB_ICONERROR);
    return;
  }
  char msg[128];
  sprintf(msg, "База данных успешно загружена!\nЗаписей: %u", loaded);
  MessageBoxA(hwnd, msg, "Успех", MB_ICONINFORMATION);
}

// --- ФУНКЦИЯ ВЫВОДА ВСЕЙ БАЗЫ НА ЭКРАН ---
void ShowDatabase(HWND hwnd) {
  HWND hList = GetDlgItem(hwnd, ID_LIST_DB);
  SendMessageW(hList, LB_RESETCONTENT, 0, 0); // Очищаем список

  DBRecord *allRecords = (DBRecord *)malloc(sizeof(DBRecord) * 100000);
  if (!allRecords)
    return;

  // Пустые строки означают "вернуть всё"
  DWORD count = DB_Search("", "", "", "", "", "", "", "", allRecords, 100000);

  if (count == 0) {
    AddToList(hwnd,
              "База пуста или не загружена! Нажмите 'Загрузить в память'.");
  } else {
    char buf[512];
    for (DWORD i = 0; i < count; i++) {
      sprintf(buf, "%-12s | %-15s | %-12s | %-15s | %-20s | %s",
              allRecords[i].phone, allRecords[i].lastName,
              allRecords[i].firstName, allRecords[i].middleName,
              allRecords[i].street, allRecords[i].house);
      AddToList(hwnd, buf);
    }
  }
  free(allRecords);
}

// --- ФУНКЦИЯ ЗАПУСКА МНОГОПОТОЧНОГО ПОИСКА ---
void RunSearch(HWND hwnd) {
  char queryPath[256];
  GetWindowTextA(GetDlgItem(hwnd, ID_EDIT_QUERIES), queryPath, 256);

  FILE *queryFile = fopen(queryPath, "r");
  if (!queryFile) {
    MessageBoxW(hwnd, L"Не удалось открыть файл запросов!\nПроверьте путь.",
                L"Ошибка", MB_ICONERROR);
    return;
  }

  SendMessageW(GetDlgItem(hwnd, ID_LIST_DB), LB_RESETCONTENT, 0,
               0); // Очищаем экран
  AddToList(hwnd, "=== НАЧАЛО ПОИСКА ===");

  FILE *reportFile = fopen("report.txt", "w");
  fprintf(reportFile,
          "ОТЧЕТ О ПОИСКЕ\r\n======================================\r\n");

  // Создаем потоки и трубы
  HANDLE hThreads[NUM_WORKERS];
  WorkerContext contexts[NUM_WORKERS];
  HANDLE hTaskPipes[NUM_WORKERS][2];
  HANDLE hResultPipes[NUM_WORKERS][2];

  for (int i = 0; i < NUM_WORKERS; i++) {
    CreatePipe(&hTaskPipes[i][0], &hTaskPipes[i][1], NULL, 0);
    CreatePipe(&hResultPipes[i][0], &hResultPipes[i][1], NULL, 0);

    contexts[i].hTaskPipeRead = hTaskPipes[i][0];
    contexts[i].hResultPipeWrite = hResultPipes[i][1];
    contexts[i].workerId = i + 1;

    hThreads[i] = CreateThread(NULL, 0, WorkerThread, &contexts[i], 0, NULL);
  }

  char query[256];
  int currentWorker = 0;

  // Раздаем задачи по кругу (Round Robin)
  while (fgets(query, sizeof(query), queryFile)) {
    size_t len = strlen(query);
    if (len > 0 && query[len - 1] == '\n')
      query[len - 1] = '\0';
    if (strlen(query) == 0)
      continue;

    DWORD bytesWritten;
    WriteFile(hTaskPipes[currentWorker][1], query, strlen(query), &bytesWritten,
              NULL);

    // Читаем результат от воркера
    char resultBuf[4096];
    DWORD bytesRead = 0;
    ReadFile(hResultPipes[currentWorker][0], resultBuf, sizeof(resultBuf) - 1,
             &bytesRead, NULL);
    resultBuf[bytesRead] = '\0';

    // Пишем в файл
    fprintf(reportFile, "%s", resultBuf);

    // Выводим на экран (разбивая на строки)
    char *next_token = NULL;
    char *line = strtok_s(resultBuf, "\r\n", &next_token);
    while (line) {
      AddToList(hwnd, line);
      line = strtok_s(NULL, "\r\n", &next_token);
    }

    currentWorker = (currentWorker + 1) % NUM_WORKERS;
  }

  // Завершаем потоки
  for (int i = 0; i < NUM_WORKERS; i++) {
    DWORD bytesWritten;
    WriteFile(hTaskPipes[i][1], "EXIT", 4, &bytesWritten, NULL);
    WaitForSingleObject(hThreads[i], INFINITE);

    CloseHandle(hThreads[i]);
    CloseHandle(hTaskPipes[i][0]);
    CloseHandle(hTaskPipes[i][1]);
    CloseHandle(hResultPipes[i][0]);
    CloseHandle(hResultPipes[i][1]);
  }

  fclose(queryFile);
  fclose(reportFile);
  AddToList(hwnd, "=== КОНЕЦ ПОИСКА. ОТЧЕТ В report.txt ===");
  MessageBoxW(
      hwnd,
      L"Поиск завершен! Результаты выведены на экран и сохранены в report.txt",
      L"Готово", MB_ICONINFORMATION);
}

// --- ОКОННАЯ ПРОЦЕДУРА (ИНТЕРФЕЙС) ---
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
  case WM_CREATE: {
    HFONT hFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    // 1. Поле для БД
    CreateWindowW(L"STATIC", L"Файл базы:", WS_CHILD | WS_VISIBLE, 10, 10, 100,
                  20, hwnd, NULL, NULL, NULL);
    HWND hEditDb =
        CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"phones.txt",
                        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 120, 10, 350,
                        22, hwnd, (HMENU)ID_EDIT_DB, NULL, NULL);
    SendMessageW(hEditDb, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(CreateWindowW(L"BUTTON", L"...", WS_CHILD | WS_VISIBLE, 475,
                               10, 30, 22, hwnd, (HMENU)ID_BTN_SELECT_DB, NULL,
                               NULL),
                 WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(CreateWindowW(L"BUTTON", L"Загрузить в память",
                               WS_CHILD | WS_VISIBLE, 510, 10, 150, 24, hwnd,
                               (HMENU)ID_BTN_LOAD_DB, NULL, NULL),
                 WM_SETFONT, (WPARAM)hFont, TRUE);

    // 2. Поле для Запросов
    CreateWindowW(L"STATIC", L"Файл запросов:", WS_CHILD | WS_VISIBLE, 10, 40,
                  100, 20, hwnd, NULL, NULL, NULL);
    HWND hEditQ =
        CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"queries.txt",
                        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 120, 40, 350,
                        22, hwnd, (HMENU)ID_EDIT_QUERIES, NULL, NULL);
    SendMessageW(hEditQ, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(CreateWindowW(L"BUTTON", L"...", WS_CHILD | WS_VISIBLE, 475,
                               40, 30, 22, hwnd, (HMENU)ID_BTN_SELECT_QUERIES,
                               NULL, NULL),
                 WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(CreateWindowW(L"BUTTON", L"Многопоточный поиск (Pipes)",
                               WS_CHILD | WS_VISIBLE, 510, 40, 200, 24, hwnd,
                               (HMENU)ID_BTN_START, NULL, NULL),
                 WM_SETFONT, (WPARAM)hFont, TRUE);

    // 3. Кнопка "Показать БД"
    SendMessageW(CreateWindowW(L"BUTTON", L"Показать всю БД на экране",
                               WS_CHILD | WS_VISIBLE, 10, 75, 200, 25, hwnd,
                               (HMENU)ID_BTN_SHOW_DB, NULL, NULL),
                 WM_SETFONT, (WPARAM)hFont, TRUE);

    // 4. Список (ListBox) для вывода
    HWND hList = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOINTEGRALHEIGHT, 10, 110, 760,
        400, hwnd, (HMENU)ID_LIST_DB, NULL, NULL);
    SendMessageW(hList, WM_SETFONT, (WPARAM)GetStockObject(ANSI_FIXED_FONT),
                 TRUE);

    return 0;
  }
  case WM_COMMAND:
    if (LOWORD(wp) == ID_BTN_LOAD_DB) {
      LoadDatabase(hwnd);
    } else if (LOWORD(wp) == ID_BTN_SHOW_DB) {
      ShowDatabase(hwnd);
    } else if (LOWORD(wp) == ID_BTN_START) {
      EnableWindow(GetDlgItem(hwnd, ID_BTN_START), FALSE);
      RunSearch(hwnd);
      EnableWindow(GetDlgItem(hwnd, ID_BTN_START), TRUE);
    }
    // Обработка кнопок выбора файлов "..."
    else if (LOWORD(wp) == ID_BTN_SELECT_DB ||
             LOWORD(wp) == ID_BTN_SELECT_QUERIES) {
      OPENFILENAMEW ofn = {0};
      WCHAR path[MAX_PATH] = L"";
      ofn.lStructSize = sizeof(ofn);
      ofn.hwndOwner = hwnd;
      ofn.lpstrFilter = L"Текстовые файлы\0*.txt\0Все файлы\0*.*\0";
      ofn.lpstrFile = path;
      ofn.nMaxFile = MAX_PATH;
      ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

      if (GetOpenFileNameW(&ofn)) {
        char pathA[MAX_PATH];
        WideCharToMultiByte(CP_ACP, 0, path, -1, pathA, MAX_PATH, NULL, NULL);
        if (LOWORD(wp) == ID_BTN_SELECT_DB)
          SetWindowTextA(GetDlgItem(hwnd, ID_EDIT_DB), pathA);
        else
          SetWindowTextA(GetDlgItem(hwnd, ID_EDIT_QUERIES), pathA);
      }
    }
    return 0;
  case WM_DESTROY:
    DB_Close();
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

// --- ТОЧКА ВХОДА ---
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, PWSTR cmd, int show) {
  WNDCLASSW wc = {0};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = hInst;
  wc.lpszClassName = L"Lab4Class";
  wc.hCursor = LoadCursor(NULL, IDC_ARROW);
  wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
  RegisterClassW(&wc);

  HWND hwnd =
      CreateWindowW(L"Lab4Class", L"Лаба 4: БД в памяти + Потоки + Трубы",
                    WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 560,
                    NULL, NULL, hInst, NULL);

  ShowWindow(hwnd, show);
  UpdateWindow(hwnd);

  MSG msg;
  while (GetMessageW(&msg, NULL, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return (int)msg.wParam;
}
