// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/anarqz/SpaceAnimalsMP
// Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
// (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
// Folders and files by name. A name inside the mod is UTF-8, whatever the computer's language: Infinity's library and
// parts take nothing else, and SpaceAnimalsRecomp gives its names (mod_dir, RECOMP_LOG_PATH) in the ANSI code page on Windows,
// where C:\Users\José is no UTF-8 and a letter from another code page is a "?". So the mod asks Windows for its own folder.
#include "sfmp.h"
#include "plat.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>

static int from_wide(const wchar_t *w, char *out, size_t cap) {
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0) return 1;
    if (cap) out[0] = 0;
    return 0;
}

// A name for Windows' own functions, to be freed. One of MAX_PATH and more has to be whole, and says so with \\?\ in front.
static wchar_t *to_wide(const char *path) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    wchar_t *w = n > 0 ? malloc(((size_t)n + 8) * sizeof *w) : NULL;
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, n);
    for (wchar_t *c = w; *c; c++) if (*c == L'/') *c = L'\\';
    const int share = w[0] == L'\\' && w[1] == L'\\' && w[2] != L'?' && w[2] != L'.', drive = w[0] && w[1] == L':' && w[2] == L'\\';
    if (n < MAX_PATH || !(share || drive)) return w;
    const wchar_t *front = share ? L"\\\\?\\UNC\\" : L"\\\\?\\";
    const size_t k = wcslen(front), skip = share ? 2 : 0;
    memmove(w + k, w + skip, ((size_t)n - skip) * sizeof *w);
    memcpy(w, front, k * sizeof *w);
    return w;
}

int sfmp_utf8(const char *s, char *out, size_t cap) {
    static wchar_t w[SFMP_PATH];   // under the lock
    static SRWLOCK lock = SRWLOCK_INIT;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0) > 0) return (size_t)snprintf(out, cap, "%s", s) < cap;
    AcquireSRWLockExclusive(&lock);
    int ok = MultiByteToWideChar(CP_ACP, 0, s, -1, w, SFMP_PATH) > 0 && from_wide(w, out, cap);
    ReleaseSRWLockExclusive(&lock);
    if (!ok && cap) out[0] = 0;
    return ok;
}

// The folder that this library's file is in, else 0
static int own_folder(char *out, size_t cap) {
    enum { LONGEST = 32768 };   // Windows'
    HMODULE me = NULL;
    wchar_t *w = malloc(LONGEST * sizeof *w);
    int ok = 0;
    if (w && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)(void *)&own_folder, &me)) {
        const DWORD n = GetModuleFileNameW(me, w, LONGEST);
        wchar_t *from = w, *cut = n && n < LONGEST ? wcsrchr(w, L'\\') : NULL;
        if (cut) {
            *cut = 0;
            if (!wcsncmp(w, L"\\\\?\\UNC\\", 8)) from = w + 6, from[0] = L'\\';
            else if (!wcsncmp(w, L"\\\\?\\", 4)) from = w + 4;
            ok = from_wide(from, out, cap);
        }
    }
    free(w);
    return ok;
}

FILE *sfmp_fopen(const char *path, const char *mode) {
    wchar_t m[8] = {0}, *w = to_wide(path);
    for (int i = 0; mode[i] && i < 7; i++) m[i] = (wchar_t)mode[i];
    FILE *f = w ? _wfopen(w, m) : NULL;
    free(w);
    return f;
}

void *sfmp_dl_open(const char *path) {
    wchar_t *w = to_wide(path);
    void *lib = w ? (void *)LoadLibraryW(w) : NULL;
    const DWORD why = GetLastError();
    free(w);
    SetLastError(why);   // plat_last_error
    return lib;
}

void sfmp_remove(const char *path) {
    wchar_t *w = to_wide(path);
    if (w) DeleteFileW(w);
    free(w);
}

int sfmp_env_folder(const char *name, char *out, size_t cap) {
    wchar_t key[64], *w = malloc(SFMP_PATH * sizeof *w);
    int ok = 0;
    if (w && MultiByteToWideChar(CP_UTF8, 0, name, -1, key, 64) > 0) {
        const DWORD n = GetEnvironmentVariableW(key, w, SFMP_PATH);
        ok = n && n < SFMP_PATH && from_wide(w, out, cap);
    }
    free(w);
    if (!ok && cap) out[0] = 0;
    return ok;
}

void sfmp_env_folder_set(const char *name, const char *folder) {
    wchar_t key[64], *w = malloc(SFMP_PATH * sizeof *w);
    if (w && MultiByteToWideChar(CP_UTF8, 0, name, -1, key, 64) > 0 && MultiByteToWideChar(CP_UTF8, 0, folder, -1, w, SFMP_PATH) > 0)
        SetEnvironmentVariableW(key, w);
    free(w);
}

#else   // one kind of name everywhere

int sfmp_utf8(const char *s, char *out, size_t cap) { return (size_t)snprintf(out, cap, "%s", s) < cap; }
static int own_folder(char *out, size_t cap) { return (void)out, (void)cap, 0; }   // mod_dir will do
FILE *sfmp_fopen(const char *path, const char *mode) { return fopen(path, mode); }
void *sfmp_dl_open(const char *path) { return plat_dl_open(path); }
void sfmp_remove(const char *path) { remove(path); }
int sfmp_env_folder(const char *name, char *out, size_t cap) {
    const char *v = getenv(name);
    const int ok = v && v[0] && (size_t)snprintf(out, cap, "%s", v) < cap;
    if (!ok && cap) out[0] = 0;
    return ok;
}
void sfmp_env_folder_set(const char *name, const char *folder) { setenv(name, folder, 1); }

#endif

size_t sfmp_up(char *path) {
    char *s = strrchr(path, '/'), *w = strrchr(path, '\\'), *cut = !s || (w && w > s) ? w : s;
    if (cut) *cut = 0;
    return strlen(path);
}

const char *sfmp_folder(void) {
    static char folder[SFMP_PATH];   // written by the plugin's init, before there are threads
    if (folder[0] || !g_api) return folder[0] ? folder : ".";
    // <game>/mods/starfoxmp/plugin/starfoxmp.dll. The tests' program is not in such a folder.
    if (own_folder(folder, sizeof folder)) {
        const size_t n = sfmp_up(folder);
        if (n && (!strcmp(folder + n + 1, "plugin") || !strcmp(folder + n + 1, "Plugin"))) return folder;
    }
    folder[0] = 0;
    if (g_api->mod_dir) sfmp_utf8(g_api->mod_dir, folder, sizeof folder);
    return folder[0] ? folder : ".";
}

int sfmp_data_folder(char *out, size_t cap) {
    if (sfmp_env_folder("SFMP_DATA_DIR", out, cap) || plat_user_data_dir(out, cap, NPLN_PRODUCT_ID)) return 1;
    if (cap) out[0] = 0;
    return 0;
}