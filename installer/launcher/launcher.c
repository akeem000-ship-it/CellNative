/* CellNative.exe: starts the bundled Python with the CellNative window. */
#include <windows.h>
#include <wchar.h>

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR args, int show)
{
    (void)inst; (void)prev; (void)show;
    wchar_t dir[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return 1;
    wchar_t* slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;

    static wchar_t cmd[8192];
    swprintf(cmd, 8192, L"\"%ls\\python\\pythonw.exe\" \"%ls\\app\\cellnative.py\" %ls",
             dir, dir, (args && *args) ? args : L"gui");

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    ZeroMemory(&pi, sizeof pi);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        wchar_t msg[512];
        swprintf(msg, 512, L"CellNative could not start its Python runtime (error %lu).\n"
                           L"Reinstalling CellNative usually fixes this.", GetLastError());
        MessageBoxW(NULL, msg, L"CellNative", MB_ICONERROR);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
