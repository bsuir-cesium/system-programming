#pragma once
// Include ntddk.h (driver) or windows.h (application) before this header.
#define LAB5_DEVICE_NAME L"\\Device\\Lab5Monitor"
#define LAB5_LINK_NAME L"\\DosDevices\\Lab5Monitor"
#define LAB5_USER_PATH L"\\\\.\\Lab5Monitor"
#define LAB5_X_NAME L"Lab5X.exe"
#define IOCTL_LAB5_NEXT_EVENT CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_READ_DATA)
enum : ULONG { Lab5Started = 1, Lab5Stopped = 2 };
struct Lab5Event {
    ULONG type;
    ULONG processId;
};
static_assert(sizeof(Lab5Event) == 8, "Protocol layout must match");
