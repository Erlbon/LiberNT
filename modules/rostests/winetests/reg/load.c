/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for REG LOAD and REG UNLOAD
 * COPYRIGHT:   Copyright 2026 Erlbon
 */

#include "reg_test.h"

#define KEY_LOAD "winetest_reg_load"

static void test_command_syntax(void)
{
    DWORD r;

    run_reg_exe("reg load", &r);
    ok(r == REG_EXIT_FAILURE, "got exit code %ld, expected 1\n", r);

    run_reg_exe("reg load /?", &r);
    ok(r == REG_EXIT_SUCCESS, "got exit code %ld, expected 0\n", r);

    run_reg_exe("reg load HKLM\\" KEY_LOAD, &r);
    ok(r == REG_EXIT_FAILURE, "got exit code %ld, expected 1\n", r);

    run_reg_exe("reg load HKLM\\" KEY_LOAD " a.hiv b.hiv", &r);
    ok(r == REG_EXIT_FAILURE, "got exit code %ld, expected 1\n", r);

    run_reg_exe("reg load HKLM\\" KEY_LOAD " a.hiv /reg:64", &r);
    ok(r == REG_EXIT_FAILURE, "got exit code %ld, expected 1\n", r);

    run_reg_exe("reg load HKCU\\" KEY_LOAD " a.hiv", &r);
    ok(r == REG_EXIT_FAILURE, "got exit code %ld, expected 1\n", r);

    run_reg_exe("reg load HKLM a.hiv", &r);
    ok(r == REG_EXIT_FAILURE, "got exit code %ld, expected 1\n", r);

    run_reg_exe("reg unload", &r);
    ok(r == REG_EXIT_FAILURE, "got exit code %ld, expected 1\n", r);

    run_reg_exe("reg unload /?", &r);
    ok(r == REG_EXIT_SUCCESS, "got exit code %ld, expected 0\n", r);

    run_reg_exe("reg unload HKCU\\" KEY_LOAD, &r);
    ok(r == REG_EXIT_FAILURE, "got exit code %ld, expected 1\n", r);

    run_reg_exe("reg unload HKLM", &r);
    ok(r == REG_EXIT_FAILURE, "got exit code %ld, expected 1\n", r);
}

static BOOL enable_privilege(const char *name)
{
    HANDLE token;
    TOKEN_PRIVILEGES tp;
    BOOL ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token))
        return FALSE;

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    ret = LookupPrivilegeValueA(NULL, name, &tp.Privileges[0].Luid) &&
          AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL) &&
          GetLastError() == ERROR_SUCCESS;

    CloseHandle(token);
    return ret;
}

static void test_load_unload(void)
{
    char hive[MAX_PATH], cmd[MAX_PATH + 64];
    HKEY hkey;
    DWORD r, dword = 0x12345678;
    LONG err;

    if (!enable_privilege("SeBackupPrivilege"))
    {
        win_skip("SeBackupPrivilege is not available; skipping load tests\n");
        return;
    }

    GetTempPathA(MAX_PATH, hive);
    strcat(hive, KEY_LOAD ".hiv");
    if (strlen(hive) > 180)
    {
        skip("The temporary path is too long for the reg command line\n");
        return;
    }
    DeleteFileA(hive);

    delete_tree(HKEY_CURRENT_USER, KEY_BASE, 0);
    add_key(HKEY_CURRENT_USER, KEY_BASE, 0, &hkey);
    add_value(hkey, "TestValue", REG_DWORD, &dword, sizeof(dword));
    err = RegSaveKeyA(hkey, hive, NULL);
    ok(err == ERROR_SUCCESS, "RegSaveKeyA failed: %ld\n", err);
    close_key(hkey);
    delete_key(HKEY_CURRENT_USER, KEY_BASE, 0);
    if (err != ERROR_SUCCESS)
        return;

    verify_key_nonexist(HKEY_LOCAL_MACHINE, KEY_LOAD, 0);

    sprintf(cmd, "reg load HKLM\\" KEY_LOAD " \"%s\"", hive);
    run_reg_exe(cmd, &r);
    ok(r == REG_EXIT_SUCCESS, "got exit code %ld, expected 0\n", r);

    open_key(HKEY_LOCAL_MACHINE, KEY_LOAD, 0, &hkey);
    verify_reg(hkey, "TestValue", REG_DWORD, &dword, sizeof(dword), 0);
    close_key(hkey);

    run_reg_exe("reg unload HKLM\\" KEY_LOAD, &r);
    ok(r == REG_EXIT_SUCCESS, "got exit code %ld, expected 0\n", r);
    verify_key_nonexist(HKEY_LOCAL_MACHINE, KEY_LOAD, 0);

    sprintf(cmd, "reg load HKU\\" KEY_LOAD " \"%s\"", hive);
    run_reg_exe(cmd, &r);
    ok(r == REG_EXIT_SUCCESS, "got exit code %ld, expected 0\n", r);
    verify_key(HKEY_USERS, KEY_LOAD, 0);

    run_reg_exe("reg unload HKEY_USERS\\" KEY_LOAD, &r);
    ok(r == REG_EXIT_SUCCESS, "got exit code %ld, expected 0\n", r);
    verify_key_nonexist(HKEY_USERS, KEY_LOAD, 0);

    delete_file(hive);
}

START_TEST(load)
{
    DWORD r;

    if (!run_reg_exe("reg.exe /?", &r)) {
        win_skip("reg.exe not available, skipping 'load' tests\n");
        return;
    }

    test_command_syntax();

    if (!is_elevated_process())
    {
        win_skip("reg.exe is not running with elevated privileges; "
                 "skipping load tests\n");
        return;
    }

    test_load_unload();
}
