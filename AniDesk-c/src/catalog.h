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

void catalog_open(Catalog *catalog, volatile LONG *cancel);
void catalog_close(Catalog *catalog);
bool catalog_season(Catalog *catalog, int year, Quarter quarter, LibraryItems *items);
bool catalog_search(Catalog *catalog, const wchar_t *query, LibraryItems *items);
bool catalog_cover(Catalog *catalog, const wchar_t *directory, const wchar_t *url, const wchar_t *key);

#endif
