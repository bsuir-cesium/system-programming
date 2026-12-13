#include <ntddk.h>
#include <wdmsec.h>
#include "protocol.h"

// One monitored X at a time. Other copies are deliberately ignored.
static HANDLE g_processId = nullptr;
static BOOLEAN g_connected = FALSE;
static KSPIN_LOCK g_lock;
static constexpr ULONG QueueSize = 128;
static Lab5Event g_queue[QueueSize];
static ULONG g_head = 0;
static ULONG g_count = 0;
static BOOLEAN g_overflow = FALSE;
static UNICODE_STRING g_link = RTL_CONSTANT_STRING(LAB5_LINK_NAME);
static const GUID DeviceClass =
    {0x320dba97, 0x0a11, 0x4f9d, {0x9c, 0xec, 0xc4, 0xa8, 0xf9, 0x18, 0x5e, 0x65}};

// Called only with g_lock held. No allocation and no waiting in the callback.
static void PushEvent(ULONG type, HANDLE pid)
{
    if (g_count == QueueSize) {
        g_overflow = TRUE;
        return;
    }
    g_queue[(g_head + g_count) % QueueSize] = {type, HandleToULong(pid)};
    ++g_count;
}

static bool IsTarget(const UNICODE_STRING* image)
{
    if (!image || !image->Buffer) return false;
    USHORT start = static_cast<USHORT>(image->Length / sizeof(WCHAR));
    const USHORT end = start;
    while (start > 0 && image->Buffer[start - 1] != L'\\') --start;
    UNICODE_STRING name;
    name.Buffer = image->Buffer + start;
    name.Length = static_cast<USHORT>((end - start) * sizeof(WCHAR));
    name.MaximumLength = name.Length;
    UNICODE_STRING target = RTL_CONSTANT_STRING(LAB5_X_NAME);
    return RtlEqualUnicodeString(&name, &target, TRUE) != FALSE;
}

static void ProcessNotify(PEPROCESS, HANDLE pid, PPS_CREATE_NOTIFY_INFO info)
{
    // info != nullptr: creation; info == nullptr: exit (including forced exit).
    const bool isTarget = info && IsTarget(info->ImageFileName);
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_lock, &oldIrql);
    if (g_connected) {
        if (info && isTarget && g_processId == nullptr) {
            g_processId = pid;
            PushEvent(Lab5Started, pid);
        } else if (!info && pid == g_processId) {
            PushEvent(Lab5Stopped, pid);
            g_processId = nullptr;
        }
    }
    KeReleaseSpinLock(&g_lock, oldIrql);
}

static NTSTATUS Complete(PIRP irp, NTSTATUS status, ULONG_PTR bytes = 0)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = bytes;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS Unsupported(PDEVICE_OBJECT, PIRP irp)
{
    return Complete(irp, STATUS_INVALID_DEVICE_REQUEST);
}

static NTSTATUS OpenClose(PDEVICE_OBJECT, PIRP irp)
{
    const UCHAR major = IoGetCurrentIrpStackLocation(irp)->MajorFunction;
    // CLEANUP occurs when the application closes its handle or crashes.
    if (major == IRP_MJ_CREATE || major == IRP_MJ_CLEANUP) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_lock, &oldIrql);
        g_connected = (major == IRP_MJ_CREATE);
        g_processId = nullptr;
        g_head = g_count = 0;
        g_overflow = FALSE;
        KeReleaseSpinLock(&g_lock, oldIrql);
    }
    return Complete(irp, STATUS_SUCCESS);
}

static NTSTATUS DeviceControl(PDEVICE_OBJECT, PIRP irp)
{
    const auto stack = IoGetCurrentIrpStackLocation(irp);
    if (stack->Parameters.DeviceIoControl.IoControlCode != IOCTL_LAB5_NEXT_EVENT)
        return Complete(irp, STATUS_INVALID_DEVICE_REQUEST);
    if (stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(Lab5Event))
        return Complete(irp, STATUS_BUFFER_TOO_SMALL);
    NTSTATUS status = STATUS_NO_MORE_ENTRIES;
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_lock, &oldIrql);
    if (g_overflow) {
        status = STATUS_DATA_OVERRUN;
    } else if (g_count != 0) {
        *static_cast<Lab5Event*>(irp->AssociatedIrp.SystemBuffer) = g_queue[g_head];
        g_head = (g_head + 1) % QueueSize;
        --g_count;
        status = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&g_lock, oldIrql);
    return Complete(irp, status, NT_SUCCESS(status) ? sizeof(Lab5Event) : 0);
}

static void Unload(PDRIVER_OBJECT driver)
{
    // Removing the callback also waits until callbacks already running finish.
    PsSetCreateProcessNotifyRoutineEx(ProcessNotify, TRUE);
    IoDeleteSymbolicLink(&g_link);
    IoDeleteDevice(driver->DeviceObject);
}

extern "C" DRIVER_INITIALIZE DriverEntry;
extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING)
{
    KeInitializeSpinLock(&g_lock);
    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i)
        driver->MajorFunction[i] = Unsupported;
    driver->MajorFunction[IRP_MJ_CREATE] = OpenClose;
    driver->MajorFunction[IRP_MJ_CLOSE] = OpenClose;
    driver->MajorFunction[IRP_MJ_CLEANUP] = OpenClose;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DeviceControl;
    driver->DriverUnload = Unload;
    UNICODE_STRING name = RTL_CONSTANT_STRING(LAB5_DEVICE_NAME);
    UNICODE_STRING sddl = RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    PDEVICE_OBJECT device = nullptr;
    // Administrators/System only; exclusive device: one controller.
    NTSTATUS status = IoCreateDeviceSecure(driver, 0, &name,
        FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, TRUE,
        &sddl, &DeviceClass, &device);
    if (!NT_SUCCESS(status)) return status;
    status = IoCreateSymbolicLink(&g_link, &name);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(device);
        return status;
    }
    status = PsSetCreateProcessNotifyRoutineEx(ProcessNotify, FALSE);
    if (!NT_SUCCESS(status)) {
        IoDeleteSymbolicLink(&g_link);
        IoDeleteDevice(device);
        return status;
    }
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
