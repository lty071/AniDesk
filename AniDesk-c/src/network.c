#include "network.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

bool http_cancelled(volatile LONG *flag)
{
    return flag && InterlockedCompareExchange(flag, 0, 0) != 0;
}

void http_open(HttpClient *client, volatile LONG *cancel)
{
    *client = (HttpClient){.cancel = cancel};
    client->session = WinHttpOpen(L"AniDesk-C/0.3 (https://github.com/lty071/AniDesk)",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (client->session) WinHttpSetTimeouts(client->session, 5000, 5000, 8000, 10000);
    else client->error = GetLastError();
}

void http_close(HttpClient *client)
{
    if (client->session) WinHttpCloseHandle(client->session);
    client->session = NULL;
}

bool http_playback_url(const wchar_t *url)
{
    if (!url || wcslen(url) > 4096 || wcspbrk(url, L" \t\r\n\\")) return false;
    URL_COMPONENTSW parts = {.dwStructSize = sizeof parts, .dwHostNameLength = (DWORD)-1,
                             .dwUserNameLength = (DWORD)-1, .dwPasswordLength = (DWORD)-1};
    return WinHttpCrackUrl(url, 0, 0, &parts) && parts.dwHostNameLength &&
        !parts.dwUserNameLength && !parts.dwPasswordLength &&
        (parts.nScheme == INTERNET_SCHEME_HTTP || parts.nScheme == INTERNET_SCHEME_HTTPS);
}

static void read_body(HttpClient *client, HINTERNET request, size_t limit, HttpResponse *response)
{
    size_t used = 0, capacity = 0;
    bool ok = true;
    for (;;) {
        char chunk[16384];
        DWORD received = 0;
        ok = !http_cancelled(client->cancel) && WinHttpReadData(request, chunk, sizeof chunk, &received)
             && received <= limit - used;
        if (!ok || !received) break;
        if (used + received + 1 > capacity) {
            capacity = (used + received + 1) * 2;
            char *grown = realloc(response->body, capacity);
            if (!grown) { ok = false; break; }
            response->body = grown;
        }
        memcpy(response->body + used, chunk, received);
        used += received;
    }
    if (ok && used) {
        response->body[used] = '\0';
        response->length = used;
    } else {
        free(response->body);
        response->body = NULL;
    }
}

HttpResponse http_request(HttpClient *client, const wchar_t *url, const char *json, size_t limit)
{
    HttpResponse response = {0};
    if (http_cancelled(client->cancel)) return response;
    if (!client->session) { response.status = -(int)client->error; return response; }
    wchar_t host[256] = {0};
    wchar_t path[4096] = {0};
    wchar_t extra[2048] = {0};
    URL_COMPONENTSW parts = {.dwStructSize = sizeof parts, .lpszHostName = host, .dwHostNameLength = ARRAYSIZE(host),
        .lpszUrlPath = path, .dwUrlPathLength = ARRAYSIZE(path),
        .lpszExtraInfo = extra, .dwExtraInfoLength = ARRAYSIZE(extra),
        .dwUserNameLength = (DWORD)-1, .dwPasswordLength = (DWORD)-1};
    if (!WinHttpCrackUrl(url, 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS ||
        parts.dwUserNameLength || parts.dwPasswordLength) {
        response.status = -(int)ERROR_INVALID_PARAMETER;
        return response;
    }
    if (!*path) wcscpy(path, L"/");
    wchar_t *fragment = wcschr(extra, L'#');
    if (fragment) *fragment = 0;
    if (wcslen(path) + wcslen(extra) >= ARRAYSIZE(path)) {
        response.status = -(int)ERROR_INVALID_PARAMETER;
        return response;
    }
    wcscat(path, extra);
    HINTERNET connection = WinHttpConnect(client->session, host, parts.nPort, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, json ? L"POST" : L"GET", *path ? path : L"/",
        NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : NULL;
    if (!request) {
        response.status = -(int)GetLastError();
        if (connection) WinHttpCloseHandle(connection);
        return response;
    }

    DWORD compression = WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE;
    WinHttpSetOption(request, WINHTTP_OPTION_DECOMPRESSION, &compression, sizeof compression);
    DWORD length = json ? (DWORD)strlen(json) : 0;
    const wchar_t *headers = json ? L"Accept: application/json\r\nContent-Type: application/json" : WINHTTP_NO_ADDITIONAL_HEADERS;
    bool ok = WinHttpSendRequest(request, headers, json ? (DWORD)-1 : 0, (void *)json, length, length, 0)
        && WinHttpReceiveResponse(request, NULL);
    DWORD status = 0, size = sizeof status;
    if (ok) ok = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    response.status = ok ? (int)status : -(int)GetLastError();
    if (ok && status == 429) {
        wchar_t retry[64];
        size = sizeof retry;
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, L"Retry-After", retry, &size, WINHTTP_NO_HEADER_INDEX)) {
            unsigned long seconds = wcstoul(retry, NULL, 10);
            response.retry_after = seconds <= 86400 ? (unsigned)seconds : 86400;
        }
    }
    if (ok && status == 200) read_body(client, request, limit, &response);
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    return response;
}
