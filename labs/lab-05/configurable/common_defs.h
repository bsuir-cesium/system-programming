// Шаг 1 README: общий протокол драйвера и клиента.
#pragma once

// Выбираем заголовки для ядра или обычного приложения.
#ifdef _KERNEL_MODE
#include <ntddk.h>
#else
#include <windows.h>
#include <winioctl.h>
#endif

// Имя устройства в ядре
#define DEV_NT_PATH L"\\Device\\ProcessSupervisor"
// Символическая ссылка на устройство
#define DEV_DOS_PATH L"\\DosDevices\\ProcSupervisor"
// Путь, который клиент открывает через CreateFileW
#define DEV_USER_PATH L"\\\\.\\ProcSupervisor"

#define MAX_EXE_NAME_LEN 128

// START передаёт настройки наблюдения
#define IOCTL_SUPERVISE_START                                                  \
  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_WRITE_DATA)

// POLL_EVENT ожидает запуск или завершение X
#define IOCTL_SUPERVISE_POLL_EVENT                                             \
  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_READ_DATA)

// STOP очищает настройки и отменяет ожидание
#define IOCTL_SUPERVISE_STOP                                                   \
  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x903, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef enum _PROC_ACTION_TYPE {
  ACTION_NONE = 0,
  ACTION_SPAWNED,
  ACTION_TERMINATED
} PROC_ACTION_TYPE;

// Настройки: клиент → драйвер.
typedef struct _WATCH_CONFIG {
  // Имя файла X, например notepad.exe.
  WCHAR TargetProcess[MAX_EXE_NAME_LEN];
} WATCH_CONFIG, *PWATCH_CONFIG;

// Событие: драйвер → клиент.
typedef struct _WATCH_RESPONSE {
  // Тип события.
  PROC_ACTION_TYPE Action;
  // PID конкретного экземпляра X.
  ULONG ProcessIdentifier;
} WATCH_RESPONSE, *PWATCH_RESPONSE;
