#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// The same simple source is compiled twice, as processes X and Y.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
#ifdef LAB5_PROCESS_X
    MessageBoxW(nullptr,
        L"Process X is running.\nClose this window to finish X.\n"
        L"The driver should cause process Y to stop.",
        L"Lab5 - Process X", MB_OK | MB_ICONINFORMATION);
#else
    MessageBoxW(nullptr,
        L"Process Y was started by the controller after the driver detected X.\n"
        L"Leave this window open and close process X.",
        L"Lab5 - Process Y", MB_OK | MB_ICONINFORMATION);
#endif
    return 0;
}
