/*
 * PROJECT:     LiberNT Registry Console Tool
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     REG LOAD and REG UNLOAD operations
 * COPYRIGHT:   Copyright 2026 Erlbon
 */

#include "reg.h"

static void enable_privilege(const WCHAR *name)
{
    HANDLE token;
    TOKEN_PRIVILEGES tp;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token))
        return;

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, name, &tp.Privileges[0].Luid))
        AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);

    CloseHandle(token);
}

static void output_error(LONG error)
{
    WCHAR *str;

    if (!FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, (WCHAR *)&str, 0, NULL))
        return;

    output_writeconsole(str, lstrlenW(str));
    LocalFree(str);
}

static BOOL parse_hive_key(WCHAR *key, HKEY *root, WCHAR **path)
{
    if (!parse_registry_key(key, root, path))
        return FALSE;

    if (*root != HKEY_LOCAL_MACHINE && *root != HKEY_USERS)
    {
        output_message(STRING_LOAD_UNLOAD_ROOT);
        return FALSE;
    }

    if (!*path)
    {
        output_message(STRING_INVALID_SYNTAX);
        return FALSE;
    }

    return TRUE;
}

int reg_load(int argc, WCHAR *argvW[])
{
    HKEY root;
    WCHAR *path;
    LONG rc;

    if (argc != 4) goto invalid;

    if (!parse_hive_key(argvW[2], &root, &path))
        goto help;

    enable_privilege(SE_BACKUP_NAME);
    enable_privilege(SE_RESTORE_NAME);

    rc = RegLoadKeyW(root, path, argvW[3]);
    if (rc != ERROR_SUCCESS)
    {
        output_error(rc);
        return 1;
    }

    output_message(STRING_SUCCESS);
    return 0;

invalid:
    output_message(STRING_INVALID_SYNTAX);
help:
    output_message(STRING_FUNC_HELP, wcsupr(argvW[1]));
    return 1;
}

int reg_unload(int argc, WCHAR *argvW[])
{
    HKEY root;
    WCHAR *path;
    LONG rc;

    if (argc != 3) goto invalid;

    if (!parse_hive_key(argvW[2], &root, &path))
        goto help;

    enable_privilege(SE_BACKUP_NAME);
    enable_privilege(SE_RESTORE_NAME);

    rc = RegUnLoadKeyW(root, path);
    if (rc != ERROR_SUCCESS)
    {
        output_error(rc);
        return 1;
    }

    output_message(STRING_SUCCESS);
    return 0;

invalid:
    output_message(STRING_INVALID_SYNTAX);
help:
    output_message(STRING_FUNC_HELP, wcsupr(argvW[1]));
    return 1;
}
