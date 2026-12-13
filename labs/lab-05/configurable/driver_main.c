#include "common_defs.h"
#include <ntddk.h>
#include <ntstrsafe.h>

// Состояние наблюдения за одним экземпляром X.
typedef struct _DRIVER_CONTEXT {
  // Созданное устройство драйвера.
  PDEVICE_OBJECT DeviceObject;
  // Блокировка общего состояния.
  KSPIN_LOCK StateLock;
  WCHAR MonitoredName[MAX_EXE_NAME_LEN];
  USHORT MonitoredNameLen;
  HANDLE ActiveTargetPid;
  // Запрос клиента, ожидающий события.
  PIRP PendingIrp;
} DRIVER_CONTEXT, *PDRIVER_CONTEXT;

static DRIVER_CONTEXT g_Context;
static UNICODE_STRING g_DeviceName;
static UNICODE_STRING g_SymLink;

// Из полного пути выделяем имя exe.
static UNICODE_STRING ExtractFileName(PCUNICODE_STRING FullPath) {
  UNICODE_STRING base = *FullPath;
  // UNICODE_STRING хранит длину в байтах.
  USHORT lengthInChars = FullPath->Length / sizeof(WCHAR);

  // Ищем последний разделитель с конца пути.
  for (USHORT i = lengthInChars; i > 0; --i) {
    if (FullPath->Buffer[i - 1] == L'\\') {
      // Начало имени сразу после обратного слеша.
      base.Buffer = &FullPath->Buffer[i];
      // Длина оставшейся части пути в байтах.
      base.Length = (lengthInChars - i) * sizeof(WCHAR);
      base.MaximumLength = base.Length;
      break;
    }
  }
  return base;
}

// Отвечаем клиенту на сохранённый запрос.
static VOID CompletePendingIrpLocked(PROC_ACTION_TYPE Action, HANDLE Pid) {
  if (g_Context.PendingIrp != NULL) {
    // Забираем запрос для завершения.
    PIRP irp = g_Context.PendingIrp;
    // Освобождаем место для следующего запроса.
    g_Context.PendingIrp = NULL;

    // Системный буфер используем как структуру ответа.
    PWATCH_RESPONSE response = (PWATCH_RESPONSE)irp->AssociatedIrp.SystemBuffer;
    // Передаём тип события: запуск или завершение.
    response->Action = Action;
    // Передаём PID процесса X.
    response->ProcessIdentifier = (ULONG)(ULONG_PTR)Pid;

    irp->IoStatus.Status = STATUS_SUCCESS;
    // Сообщаем размер записанного ответа.
    irp->IoStatus.Information = sizeof(WATCH_RESPONSE);
    // Будит ожидающего клиента; здесь ещё удерживается spin lock.
    IoCompleteRequest(irp, IO_NO_INCREMENT);
  }
}

// Шаг 3 README: системные события создания и завершения.
static VOID ProcessCreationWatcher(PEPROCESS Process, HANDLE ProcessId,
                                   PPS_CREATE_NOTIFY_INFO CreateInfo) {
  // Объект процесса не нужен: используем PID и имя.
  UNREFERENCED_PARAMETER(Process);
  KIRQL irql;

  KeAcquireSpinLock(&g_Context.StateLock, &irql);

  // Обрабатываем события только после команды START.
  if (g_Context.MonitoredNameLen > 0) {
    // Создание процесса: проверяем доступность его пути.
    if (CreateInfo != NULL && CreateInfo->ImageFileName != NULL) {
      // Получаем имя exe без каталогов.
      UNICODE_STRING imgName = ExtractFileName(CreateInfo->ImageFileName);
      UNICODE_STRING targetUni;
      // Готовим заданное имя X для сравнения.
      RtlInitUnicodeString(&targetUni, g_Context.MonitoredName);

      // Берём первый подходящий X; TRUE ниже отключает учёт регистра.
      if (g_Context.ActiveTargetPid == NULL &&
          RtlCompareUnicodeString(&imgName, &targetUni, TRUE) == 0) {

        // Запоминаем конкретный экземпляр X.
        g_Context.ActiveTargetPid = ProcessId;
        // Сообщаем клиенту: пора запустить Y.
        CompletePendingIrpLocked(ACTION_SPAWNED, ProcessId);
      }
      // Отсутствие CreateInfo означает завершение процесса.
    } else if (CreateInfo == NULL) {
      // Реагируем только на завершение выбранного PID.
      if (g_Context.ActiveTargetPid != NULL &&
          g_Context.ActiveTargetPid == ProcessId) {
        g_Context.ActiveTargetPid = NULL;
        // Сообщаем клиенту: пора завершить Y.
        CompletePendingIrpLocked(ACTION_TERMINATED, ProcessId);
      }
    }
  }

  KeReleaseSpinLock(&g_Context.StateLock, irql);
}

// Шаг 6 README: сброс настроек и ожидающего запроса.
static VOID ResetMonitoringState(VOID) {
  KIRQL irql;
  PIRP irpToCancel = NULL;

  KeAcquireSpinLock(&g_Context.StateLock, &irql);
  // Удаляем имя X и выключаем наблюдение.
  RtlZeroMemory(g_Context.MonitoredName, sizeof(g_Context.MonitoredName));
  g_Context.MonitoredNameLen = 0;
  g_Context.ActiveTargetPid = NULL;

  if (g_Context.PendingIrp != NULL) {
    // Забираем запрос, который больше не должен ждать.
    irpToCancel = g_Context.PendingIrp;
    // Освобождаем место для следующего запроса.
    g_Context.PendingIrp = NULL;
  }
  KeReleaseSpinLock(&g_Context.StateLock, irql);

  if (irpToCancel != NULL) {
    // Возвращаем отмену вместо события процесса.
    irpToCancel->IoStatus.Status = STATUS_CANCELLED;
    irpToCancel->IoStatus.Information = 0;
    // Завершаем запрос уже без блокировки.
    IoCompleteRequest(irpToCancel, IO_NO_INCREMENT);
  }
}

// Открытие и закрытие устройства: возвращаем успех.
static NTSTATUS DispatchGeneric(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
  UNREFERENCED_PARAMETER(DeviceObject);
  Irp->IoStatus.Status = STATUS_SUCCESS;
  Irp->IoStatus.Information = 0;
  IoCompleteRequest(Irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

// При очистке дескриптора отключаем наблюдение.
static NTSTATUS DispatchCleanup(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
  UNREFERENCED_PARAMETER(DeviceObject);
  ResetMonitoringState();
  Irp->IoStatus.Status = STATUS_SUCCESS;
  Irp->IoStatus.Information = 0;
  IoCompleteRequest(Irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

// Шаг 4 README: обработка команд клиента.
static NTSTATUS DispatchControl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
  UNREFERENCED_PARAMETER(DeviceObject);
  // Берём параметры текущего запроса.
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
  // Номер IOCTL выбирает ветку switch.
  ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
  // Размер данных от клиента.
  ULONG inLength = stack->Parameters.DeviceIoControl.InputBufferLength;
  // Размер места для ответа клиенту.
  ULONG outLength = stack->Parameters.DeviceIoControl.OutputBufferLength;
  // Общий системный буфер при METHOD_BUFFERED.
  PVOID buffer = Irp->AssociatedIrp.SystemBuffer;

  // Неизвестная команда по умолчанию считается ошибкой.
  NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
  ULONG_PTR bytesReturned = 0;
  KIRQL irql;

  switch (code) {
  // START: сохранить имя X.
  case IOCTL_SUPERVISE_START: {
    // Проверяем, что структура настроек помещается в буфере.
    if (inLength < sizeof(WATCH_CONFIG)) {
      status = STATUS_BUFFER_TOO_SMALL;
      break;
    }

    // Читаем буфер как WATCH_CONFIG.
    PWATCH_CONFIG cfg = (PWATCH_CONFIG)buffer;
    // Гарантируем завершающий ноль строки.
    cfg->TargetProcess[MAX_EXE_NAME_LEN - 1] = L'\0';

    KeAcquireSpinLock(&g_Context.StateLock, &irql);
    // Копируем имя X в состояние драйвера.
    RtlStringCchCopyW(g_Context.MonitoredName, MAX_EXE_NAME_LEN,
                      cfg->TargetProcess);
    g_Context.MonitoredNameLen =
        (USHORT)(wcslen(g_Context.MonitoredName) * sizeof(WCHAR));
    g_Context.ActiveTargetPid = NULL;
    KeReleaseSpinLock(&g_Context.StateLock, irql);

    status = STATUS_SUCCESS;
    break;
  }

  // POLL_EVENT: ждать следующего события X.
  case IOCTL_SUPERVISE_POLL_EVENT: {
    // Проверяем место для WATCH_RESPONSE.
    if (outLength < sizeof(WATCH_RESPONSE)) {
      status = STATUS_BUFFER_TOO_SMALL;
      break;
    }

    KeAcquireSpinLock(&g_Context.StateLock, &irql);
    if (g_Context.PendingIrp != NULL) {
      KeReleaseSpinLock(&g_Context.StateLock, irql);
      // Второй ожидающий запрос не поддерживается.
      status = STATUS_DEVICE_BUSY;
      break;
    }

    // Помечаем запрос как отложенный.
    IoMarkIrpPending(Irp);
    // Сохраняем до callback; очереди событий нет.
    g_Context.PendingIrp = Irp;
    KeReleaseSpinLock(&g_Context.StateLock, irql);

    // Ответим позже; обработчик отмены здесь пока не задан.
    return STATUS_PENDING;
  }

  // STOP: сбросить наблюдение и отменить ожидание.
  case IOCTL_SUPERVISE_STOP: {
    ResetMonitoringState();
    status = STATUS_SUCCESS;
    break;
  }
  }

  Irp->IoStatus.Status = status;
  // START и STOP не возвращают полезных данных.
  Irp->IoStatus.Information = bytesReturned;
  IoCompleteRequest(Irp, IO_NO_INCREMENT);
  return status;
}

// Шаг 6 README: выгрузка драйвера.
static VOID DriverShutdown(PDRIVER_OBJECT DriverObject) {
  UNREFERENCED_PARAMETER(DriverObject);

  // TRUE снимает регистрацию callback.
  PsSetCreateProcessNotifyRoutineEx(ProcessCreationWatcher, TRUE);
  ResetMonitoringState();

  // Удаляем ссылку для доступа из клиента.
  IoDeleteSymbolicLink(&g_SymLink);
  if (g_Context.DeviceObject != NULL) {
    // Освобождаем объект устройства.
    IoDeleteDevice(g_Context.DeviceObject);
  }
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject,
                     PUNICODE_STRING RegistryPath) {
  UNREFERENCED_PARAMETER(RegistryPath);
  NTSTATUS status;

  // Начинаем с пустого состояния.
  RtlZeroMemory(&g_Context, sizeof(g_Context));
  // Подготавливаем блокировку.
  KeInitializeSpinLock(&g_Context.StateLock);

  // Имя устройства внутри ядра.
  RtlInitUnicodeString(&g_DeviceName, DEV_NT_PATH);
  // Имя ссылки для пользовательского приложения.
  RtlInitUnicodeString(&g_SymLink, DEV_DOS_PATH);

  status =
      // Создаём устройство ProcessSupervisor.
      IoCreateDevice(DriverObject, 0, &g_DeviceName, FILE_DEVICE_UNKNOWN,
                     FILE_DEVICE_SECURE_OPEN, FALSE, &g_Context.DeviceObject);
  if (!NT_SUCCESS(status))
    return status;

  // Связываем пользовательское имя с устройством.
  status = IoCreateSymbolicLink(&g_SymLink, &g_DeviceName);
  if (!NT_SUCCESS(status)) {
    // Освобождаем объект устройства.
    IoDeleteDevice(g_Context.DeviceObject);
    return status;
  }

  // Назначаем обработчики запросов к устройству.
  DriverObject->MajorFunction[IRP_MJ_CREATE] = DispatchGeneric;
  DriverObject->MajorFunction[IRP_MJ_CLOSE] = DispatchGeneric;
  DriverObject->MajorFunction[IRP_MJ_CLEANUP] = DispatchCleanup;
  DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DispatchControl;
  // Назначаем очистку при выгрузке.
  DriverObject->DriverUnload = DriverShutdown;

  // FALSE включает системные уведомления о процессах.
  status = PsSetCreateProcessNotifyRoutineEx(ProcessCreationWatcher, FALSE);
  if (!NT_SUCCESS(status)) {
    // Удаляем ссылку для доступа из клиента.
    IoDeleteSymbolicLink(&g_SymLink);
    // Освобождаем объект устройства.
    IoDeleteDevice(g_Context.DeviceObject);
    return status;
  }

  return STATUS_SUCCESS;
}
