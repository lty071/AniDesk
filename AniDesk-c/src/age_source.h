#ifndef ANIDESK_C_AGE_SOURCE_H
#define ANIDESK_C_AGE_SOURCE_H

#include "network.h"

enum { AGE_SERIES_ID = 16 };

typedef enum {
    AGE_BOUND, AGE_ALREADY_CONFIGURED, AGE_NOT_FOUND, AGE_AMBIGUOUS, AGE_UNAVAILABLE, AGE_STORAGE_ERROR, AGE_CANCELLED
} AgeBindResult;

typedef HttpResponse (*AgeRequest)(void *context, const wchar_t *url, size_t limit);

bool age_detail_id(const wchar_t *url, wchar_t series[AGE_SERIES_ID]);
bool age_automatic_address(const wchar_t *database, const wchar_t *work, const wchar_t *url);
AgeBindResult age_bind_following(const wchar_t *database, const wchar_t *work, AgeRequest request, void *context, volatile LONG *cancel);

#endif
