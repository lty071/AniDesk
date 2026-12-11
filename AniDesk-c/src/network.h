#ifndef ANIDESK_C_NETWORK_H
#define ANIDESK_C_NETWORK_H

#include <stdbool.h>
#include <stddef.h>
#include <windows.h>
#include <winhttp.h>

typedef struct {
    HINTERNET session;
    volatile LONG *cancel;
    DWORD error;
} HttpClient;

typedef struct {
    int status;
    unsigned retry_after;
    char *body;
    size_t length;
} HttpResponse;

bool http_cancelled(volatile LONG *flag);
void http_open(HttpClient *client, volatile LONG *cancel);
void http_close(HttpClient *client);
HttpResponse http_request(HttpClient *client, const wchar_t *url, const char *json, size_t limit);
bool http_playback_url(const wchar_t *url);

#endif
