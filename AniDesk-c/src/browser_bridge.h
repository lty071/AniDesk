#ifndef ANIDESK_C_BROWSER_BRIDGE_H
#define ANIDESK_C_BROWSER_BRIDGE_H

#include <windows.h>

#include "storage.h"

#define C_BROWSER_PORT 18744

typedef struct BrowserBridge BrowserBridge;

bool browser_configured(const wchar_t *directory);
bool browser_episode(const wchar_t *url, int *episode, wchar_t canonical[2049]);
BrowserBridge *browser_start(const wchar_t *database, const wchar_t *directory, HWND window, UINT changed);
void browser_close(BrowserBridge *bridge);
const wchar_t *browser_token(const BrowserBridge *bridge);
bool browser_launch(BrowserBridge *bridge, const wchar_t *id, const wchar_t *url, wchar_t address[128]);
bool browser_record_local(const wchar_t *database, const wchar_t *id, const wchar_t *url, double position, bool complete);
double browser_resume_position(const wchar_t *database, const wchar_t *id, const wchar_t *url);

#endif
