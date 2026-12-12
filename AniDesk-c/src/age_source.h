#ifndef ANIDESK_C_AGE_SOURCE_H
#define ANIDESK_C_AGE_SOURCE_H

#include "network.h"

enum { AGE_SERIES_ID = 16, AGE_SERIES_URL = 80 };

typedef enum {
    AGE_BOUND, AGE_ALREADY_CONFIGURED, AGE_NOT_FOUND, AGE_AMBIGUOUS, AGE_UNAVAILABLE, AGE_STORAGE_ERROR, AGE_CANCELLED
} AgeBindResult;

typedef enum { AGE_MATCH_FOLLOWING, AGE_MATCH_ON_DEMAND } AgeMatchMode;
typedef HttpResponse (*AgeRequest)(void *context, const wchar_t *url, size_t limit);

typedef struct {
    wchar_t url[2049];
    int episode;
} AgePlayback;

bool age_detail_id(const wchar_t *url, wchar_t series[AGE_SERIES_ID]);
bool age_series_url(const wchar_t *url, wchar_t detail[AGE_SERIES_URL]);
bool age_saved_playback(const wchar_t *database, const wchar_t *work, const wchar_t *preferred, int episode, AgePlayback *playback);
AgeBindResult age_bind(const wchar_t *database, const wchar_t *work, AgeMatchMode mode, AgeRequest request, void *context, volatile LONG *cancel);

#endif
