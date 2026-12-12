#ifndef ANIDESK_C_CATALOG_H
#define ANIDESK_C_CATALOG_H

#include "library.h"
#include "network.h"

typedef HttpResponse (*CatalogRequest)(void *context, const wchar_t *url, const char *json);

typedef struct {
    CatalogRequest request;
    void *context;
    HttpClient http;
} Catalog;

enum { COVERS_FOLLOWING = 1, COVERS_BACKLOG = 2, COVERS_ARCHIVE = 4 };

void catalog_open(Catalog *catalog, volatile LONG *cancel);
void catalog_close(Catalog *catalog);
bool catalog_season(Catalog *catalog, int year, Quarter quarter, LibraryItems *items);
bool catalog_search(Catalog *catalog, const wchar_t *query, LibraryItems *items);
/* Only the cover URL and cache key are populated. */
bool catalog_saved_covers(const wchar_t *database, unsigned scope, LibraryItems *items);
bool catalog_cover(Catalog *catalog, const wchar_t *directory, const wchar_t *url, const wchar_t *key);

#endif
