#include "data_location.h"
#include "storage.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <stdio.h>

static bool join(wchar_t *out, const wchar_t *parent, const wchar_t *leaf)
{
    int n = swprintf(out, MAX_PATH, L"%ls\\%ls", parent, leaf);
    return n > 0 && n < MAX_PATH;
}

bool location_init(DataLocation *location)
{
    wchar_t root[MAX_PATH], local[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, root, MAX_PATH);
    if (!n || n >= MAX_PATH || !PathRemoveFileSpecW(root) ||
        !join(location->file, root, L"data-location.txt")) return false;
    if (!_wcsicmp(PathFindFileNameW(root), L"App")) PathRemoveFileSpecW(root);
#ifdef ANIDESK_INSTALLER_FIXTURE
    (void)local;
    return join(location->standard, root, L"Data") && join(location->legacy, root, L"legacy-test");
#else
    return join(location->standard, root, L"Data") &&
        SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, local) == S_OK &&
        join(location->legacy, local, L"AniDesk\\data-c");
#endif
}

static bool normal_folder(const wchar_t *path)
{
    DWORD flags = GetFileAttributesW(path);
    return flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_DIRECTORY) && !(flags & FILE_ATTRIBUTE_REPARSE_POINT);
}

static bool path_valid(const wchar_t *path)
{
    wchar_t full[MAX_PATH];
    size_t n = wcslen(path);
    return n > 3 && n < MAX_PATH - 32 && iswalpha(path[0]) && path[1] == L':' && path[2] == L'\\' &&
        path[n-1] != L'\\' && path[n-1] != L'.' && path[n-1] != L' ' && !wcspbrk(path + 2, L":*?\"<>|/") &&
        GetFullPathNameW(path, MAX_PATH, full, NULL) == n && !_wcsicmp(full, path);
}

bool location_read(const DataLocation *location, wchar_t *current, bool legacy)
{
    HANDLE f = CreateFileW(location->file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) return false;
        if (legacy && normal_folder(location->legacy)) wcscpy(current, location->legacy);
        else current[0] = 0;
        return true;
    }
    char bytes[MAX_PATH * 4];
    DWORD size = 0;
    bool ok = ReadFile(f, bytes, sizeof bytes, &size, NULL) && size && size < sizeof bytes && !memchr(bytes, 0, size);
    CloseHandle(f);
    if (!ok) return false;
    bytes[size] = 0;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, -1, current, MAX_PATH) &&
           path_valid(current) && normal_folder(current);
}

static bool save_location(const DataLocation *location, const wchar_t *path)
{
    wchar_t temp[MAX_PATH + 24];
    swprintf(temp, ARRAYSIZE(temp), L"%ls.%lu.tmp", location->file, GetCurrentProcessId());
    char *text = storage_utf8(path);
    if (!text) return false;
    HANDLE f = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written;
    bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, text, (DWORD)strlen(text), &written, NULL) &&
              written == strlen(text) && FlushFileBuffers(f);
    free(text);
    if (f == INVALID_HANDLE_VALUE) return false;
    CloseHandle(f);
    if (ok && MoveFileExW(temp, location->file, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temp);
    return false;
}

bool location_empty(const wchar_t *folder)
{
    if (!path_valid(folder)) return false;
    if (GetFileAttributesW(folder) == INVALID_FILE_ATTRIBUTES) {
        DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    return normal_folder(folder) && PathIsDirectoryEmptyW(folder);
}

// Only roll back files that this invocation created with fail-if-exists.
typedef struct Created {
    struct Created *next;
    bool directory;
    wchar_t path[MAX_PATH];
} Created;

static bool copy_tree(const wchar_t *src, const wchar_t *dst, int depth, Created **created)
{
    wchar_t pattern[MAX_PATH];
    if (depth > 32 || !join(pattern, src, L"*")) return false;
    WIN32_FIND_DATAW item;
    HANDLE search = FindFirstFileW(pattern, &item);
    if (search == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    bool ok = true;
    do {
        const wchar_t *name = item.cFileName;
        if (!wcscmp(name, L".") || !wcscmp(name, L"..")) continue;
        bool directory = (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        bool database = depth == 0 && !_wcsicmp(name, L"anidesk.db");
        // SQLite sidecars belong to the live source. The snapshot below includes committed WAL pages.
        if (!depth && !_wcsnicmp(name, L"anidesk.db-", 11)) continue;
        if (depth == 1 && !_wcsnicmp(name, L"WebView2Loader-", 15)) continue;
        wchar_t from[MAX_PATH], to[MAX_PATH];
        if ((item.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !join(from, src, name) ||
            !join(to, dst, name) || (database && directory)) { ok = false; break; }
        Created *entry = malloc(sizeof *entry);
        if (!entry) { ok = false; break; }
        ok = directory ? CreateDirectoryW(to, NULL) : database ? storage_copy_database(from, to) : CopyFileW(from, to, TRUE);
        if (!ok) { free(entry); break; }
        entry->next = *created;
        entry->directory = directory;
        wcscpy(entry->path, to);
        *created = entry;
        if (directory) ok = copy_tree(from, to, depth + 1, created);
        else if (database) ok = storage_valid_copy(to);
        else {
            WIN32_FILE_ATTRIBUTE_DATA info;
            ok = GetFileAttributesExW(to, GetFileExInfoStandard, &info) &&
                 info.nFileSizeHigh == item.nFileSizeHigh && info.nFileSizeLow == item.nFileSizeLow;
        }
        if (!ok) break;
    } while (FindNextFileW(search, &item));
    ok = ok && GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(search);
    return ok;
}

bool location_configure(const DataLocation *location, const wchar_t *destination, bool legacy)
{
    wchar_t current[MAX_PATH], db[MAX_PATH];
    if (!path_valid(destination) || !location_read(location, current, legacy)) return false;
    if (*current && !_wcsicmp(current, destination)) return save_location(location, current);
    if (*current && (PathIsPrefixW(current, destination) || PathIsPrefixW(destination, current))) return false;
    if (!location_empty(destination)) {
        // Never point an installed instance directly at the portable data-c folder.
        return !*current && _wcsicmp(PathFindFileNameW(destination), L"data-c") &&
               normal_folder(destination) && join(db, destination, L"anidesk.db") &&
               storage_valid_copy(db) && save_location(location, destination);
    }
    int result = SHCreateDirectoryExW(NULL, destination, NULL);
    if ((result != ERROR_SUCCESS && result != ERROR_ALREADY_EXISTS) || !location_empty(destination)) return false;
    wchar_t probe[MAX_PATH];
    if (!GetTempFileNameW(destination, L"ani", 0, probe) || !DeleteFileW(probe)) return false;
    Created *created = NULL;
    bool ok = (!*current || copy_tree(current, destination, 0, &created)) && save_location(location, destination);
    while (created) {
        Created *item = created;
        created = item->next;
        if (!ok) {
            if (item->directory) RemoveDirectoryW(item->path);
            else DeleteFileW(item->path);
        }
        free(item);
    }
    return ok;
}
