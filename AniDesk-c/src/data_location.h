#ifndef ANIDESK_DATA_LOCATION_H
#define ANIDESK_DATA_LOCATION_H

#include <windows.h>
#include <stdbool.h>

typedef struct {
    wchar_t file[MAX_PATH], standard[MAX_PATH], legacy[MAX_PATH];
} DataLocation;

bool location_init(DataLocation *location);
bool location_read(const DataLocation *location, wchar_t *current, bool legacy);
bool location_empty(const wchar_t *folder);
bool location_configure(const DataLocation *location, const wchar_t *destination, bool legacy);

#endif
