/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests that folder windows open while a program other than Explorer is the shell
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <apitest.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <browseui_undoc.h>

/* Only a hang uses up this limit, which turns it into a failure */
#define HANG_LIMIT_MS 60000
#define DESKTOP_NAME L"OpenFolderOtherShell"

static HWND FolderWindow;
static BOOL Asked;

static LRESULT CALLBACK
OtherShellProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
    if (Message == WM_EXPLORER_OPEN_NEW_WINDOW)
        Asked = TRUE;
    return DefWindowProcW(Window, Message, wParam, lParam);
}

static void CALLBACK
WindowShown(HWINEVENTHOOK Hook, DWORD Event, HWND Window, LONG Object, LONG Child, DWORD Thread, DWORD Time)
{
    WCHAR Class[32];

    if (Object == OBJID_WINDOW && Child == CHILDID_SELF && GetClassNameW(Window, Class, ARRAYSIZE(Class)) &&
        !wcscmp(Class, L"CabinetWClass"))
    {
        FolderWindow = Window;
    }
}

static DWORD WINAPI
OpenFolderThread(PVOID Parameter)
{
    SHELLEXECUTEINFOW Execute = { sizeof(Execute), SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC };
    PCWSTR Way = Parameter;
    WCHAR Folder[MAX_PATH];
    PIDLIST_ABSOLUTE IdList;
    HRESULT Initialized = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    DWORD Error = ERROR_SUCCESS;

    GetWindowsDirectoryW(Folder, ARRAYSIZE(Folder));
    IdList = ILCreateFromPathW(Folder);
    Execute.nShow = SW_SHOWNORMAL;
    if (!wcscmp(Way, L"select"))
    {
        Error = SHOpenFolderAndSelectItems(IdList, 0, NULL, 0);
    }
    else
    {
        if (!wcscmp(Way, L"explorer"))
        {
            Execute.lpFile = L"explorer.exe";
            Execute.lpParameters = Folder;
        }
        else if (!wcscmp(Way, L"path"))
        {
            Execute.lpFile = Folder;
        }
        else
        {
            Execute.fMask |= SEE_MASK_INVOKEIDLIST;
            Execute.lpIDList = IdList;
        }
        if (!ShellExecuteExW(&Execute))
            Error = GetLastError();
    }
    ILFree(IdList);
    if (SUCCEEDED(Initialized))
        CoUninitialize();
    return Error;
}

static void
OpenFolderAsOtherShell(PWSTR Way)
{
    BOOL (WINAPI *SetShellWindow)(HWND) = (PVOID)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetShellWindow");
    WNDCLASSW Class = { 0 };
    ULONGLONG End = GetTickCount64() + HANG_LIMIT_MS, Now;
    HWINEVENTHOOK Hook;
    HANDLE Thread;
    HWND Shell;
    DWORD Error = ERROR_TIMEOUT;
    BOOL Ended = FALSE;
    /* Windows 11 opens the other ways on the desktop of its Explorer, or not at all */
    BOOL Shows = !wcscmp(Way, L"explorer") || !wcscmp(Way, L"path");
    MSG Message;

    /* The name that programs look for, which other shells may use too */
    Class.lpfnWndProc = OtherShellProc;
    Class.lpszClassName = L"Progman";
    ok(RegisterClassW(&Class) != 0, "The window class was not registered, error %lu\n", GetLastError());
    Shell = CreateWindowExW(WS_EX_TOOLWINDOW, L"Progman", NULL, WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, NULL, NULL, NULL,
                            NULL);
    ok(Shell && SetShellWindow(Shell) && GetShellWindow() == Shell, "The test is not the shell, error %lu\n",
       GetLastError());
    Hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, NULL, WindowShown, 0, 0, WINEVENT_OUTOFCONTEXT);
    ok(Hook != NULL, "The window events are not hooked, error %lu\n", GetLastError());
    Thread = CreateThread(NULL, 0, OpenFolderThread, Way, 0, NULL);
    ok(Thread != NULL, "The opening thread was not created, error %lu\n", GetLastError());
    if (!Shell || !Hook || !Thread)
        return;

    while (!Asked && (!Ended || (Shows && !FolderWindow)) && (Now = GetTickCount64()) < End)
    {
        DWORD Wait = MsgWaitForMultipleObjects(Ended ? 0 : 1, &Thread, FALSE, (DWORD)(End - Now), QS_ALLINPUT);

        if (!Ended && Wait == WAIT_OBJECT_0)
            Ended = GetExitCodeThread(Thread, &Error);
        while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Message);
    }
    ok(!Asked, "The other shell was asked to open the folder\n");
    ok(Ended, "The call that opens the folder did not return\n");
    if (Shows)
    {
        ok(FolderWindow != NULL, "No folder window was shown\n");
        ok(Error == ERROR_SUCCESS, "The call that opens the folder failed, error 0x%08lx\n", Error);
    }

    if (FolderWindow)
        PostMessageW(FolderWindow, WM_CLOSE, 0, 0);
    UnhookWinEvent(Hook);
    CloseHandle(Thread);
}

static void
RunOnOwnDesktop(PCWSTR Way)
{
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Child;
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 64];
    HANDLE Job = CreateJobObjectW(NULL, NULL);
    DWORD Failures = 0;
    BOOL Created;

    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    wsprintfW(Command, L"\"%s\" OpenFolderOtherShell %s", Path, Way);
    /* A bare name fails for LocalSystem, the user of the live CD: it means the window station of the services */
    Startup.lpDesktop = L"WinSta0\\" DESKTOP_NAME;
    Created = CreateProcessW(Path, Command, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &Startup, &Child);
    ok(Created, "The child process was not created, error %lu\n", GetLastError());
    if (!Created)
        return;
    ok(AssignProcessToJobObject(Job, Child.hProcess), "The child process is not in the job, error %lu\n", GetLastError());
    ResumeThread(Child.hThread);
    if (WaitForSingleObject(Child.hProcess, 2 * HANG_LIMIT_MS) != WAIT_OBJECT_0)
        TerminateProcess(Child.hProcess, ERROR_TIMEOUT);
    WaitForSingleObject(Child.hProcess, INFINITE);
    GetExitCodeProcess(Child.hProcess, &Failures);
    ok(Failures == 0, "%S: ended with %lu\n", Way, Failures);
    /* An Explorer that opened its window after the child ended would keep the desktop alive */
    TerminateJobObject(Job, 1);
    CloseHandle(Job);
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);
}

START_TEST(OpenFolderOtherShell)
{
    static const PCWSTR Ways[] = { L"explorer", L"path", L"idlist", L"select" };
    WCHAR Way[16];
    char **Arguments;
    HDESK Desktop;
    ULONG i;

    if (winetest_get_mainargs(&Arguments) > 2)
    {
        MultiByteToWideChar(CP_ACP, 0, Arguments[2], -1, Way, ARRAYSIZE(Way));
        OpenFolderAsOtherShell(Way);
        return;
    }
    /* Explorer stays the shell of the desktop in use */
    Desktop = CreateDesktopW(DESKTOP_NAME, NULL, NULL, 0, GENERIC_ALL, NULL);
    ok(Desktop != NULL, "The desktop was not created, error %lu\n", GetLastError());
    if (!Desktop)
        return;
    for (i = 0; i < ARRAYSIZE(Ways); i++)
        RunOnOwnDesktop(Ways[i]);
    CloseDesktop(Desktop);
}
