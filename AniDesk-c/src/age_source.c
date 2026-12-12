#include "age_source.h"
#include "browser_bridge.h"
#include "library.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { AGE_TEXT = 512, AGE_HTML_LIMIT = 2 * 1024 * 1024 };
static const wchar_t age_host[] = L"https://www.agedm.io";

bool age_detail_id(const wchar_t *url, wchar_t series[AGE_SERIES_ID])
{
    if (!url || wcslen(url) > 2048 || wcspbrk(url, L" \t\r\n\\")) return false;
    const wchar_t *host = _wcsnicmp(url, L"https://", 8) == 0 ? url + 8 : _wcsnicmp(url, L"http://", 7) == 0 ? url + 7 : NULL;
    if (!host) return false;
    if (_wcsnicmp(host, L"www.", 4) == 0) host += 4;
    const wchar_t prefix[] = L"agedm.io/detail/";
    if (_wcsnicmp(host, prefix, ARRAYSIZE(prefix) - 1) != 0) return false;
    const wchar_t *digits = host + ARRAYSIZE(prefix) - 1;
    size_t count = wcsspn(digits, L"0123456789");
    const wchar_t *suffix = digits + count;
    if (*suffix == L'/') ++suffix;
    if (!count || count >= AGE_SERIES_ID || (*suffix && *suffix != L'?' && *suffix != L'#')) return false;
    if (series) {
        wmemcpy(series, digits, count);
        series[count] = 0;
    }
    return true;
}

bool age_series_url(const wchar_t *url, wchar_t detail[AGE_SERIES_URL])
{
    wchar_t series[AGE_SERIES_ID];
    if (!age_detail_id(url, series)) {
        if (!browser_episode(url, NULL, NULL)) return false;
        const wchar_t *digits = wcsstr(url, L"/play/") + 6;
        size_t length = wcsspn(digits, L"0123456789");
        if (length >= ARRAYSIZE(series)) return false;
        wmemcpy(series, digits, length);
        series[length] = 0;
    }
    if (detail) swprintf(detail, AGE_SERIES_URL, L"%ls/detail/%ls", age_host, series);
    return true;
}

typedef struct { wchar_t url[2049]; int watched, episode; bool complete; } WatchState;

static void read_watch_state(const wchar_t *database, const wchar_t *work, WatchState *state)
{
    const char sql[] = "SELECT COALESCE(b.watched_episode,p.watched_episode,0),p.last_watched_url,p.last_watched_episode,p.last_watch_completed"
        " FROM anime a LEFT JOIN backlog_records b ON b.anime_id=a.id LEFT JOIN browser_watch_progress p ON p.anime_id=a.id WHERE a.id=?1";
    sqlite3 *db = storage_read(database);
    sqlite3_stmt *row = NULL;
    if (db && sqlite3_prepare_v2(db, sql, -1, &row, NULL) == SQLITE_OK &&
        sqlite3_bind_text16(row, 1, work, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW) {
        state->watched = sqlite3_column_int(row, 0);
        const wchar_t *url = sqlite3_column_text16(row, 1);
        if (url && wcslen(url) < ARRAYSIZE(state->url)) wcscpy(state->url, url);
        state->episode = sqlite3_column_int(row, 2);
        state->complete = sqlite3_column_int(row, 3) != 0;
    }
    sqlite3_finalize(row);
    sqlite3_close(db);
}

bool age_saved_playback(const wchar_t *database, const wchar_t *work, const wchar_t *preferred, int wanted, AgePlayback *playback)
{
    *playback = (AgePlayback){0};
    WatchState state = {0};
    read_watch_state(database, work, &state);
    if (!wanted) {
        if (!state.complete && state.episode > state.watched && state.episode <= 100000) wanted = state.episode;
        else if (state.watched > 0 && state.watched < 100000) wanted = state.watched + 1;
    }

    LibraryLinks links = {0};
    wchar_t detail[AGE_SERIES_URL], last_series[AGE_SERIES_URL];
    const wchar_t *source = preferred;
    if (!age_series_url(source, detail)) {
        source = NULL;
        if (library_read_links(database, work, &links)) {
            for (size_t i = 0; i < links.count; ++i) {
                if (!age_series_url(links.items[i].url, detail)) continue;
                source = links.items[i].url;
                break;
            }
        }
        if (!source && age_series_url(state.url, detail)) source = state.url;
    }
    if (source) {
        int current_episode = 0;
        if (wanted && state.episode == wanted && age_series_url(state.url, last_series) && wcscmp(detail, last_series) == 0 &&
            browser_episode(state.url, NULL, NULL)) source = state.url;
        if (!browser_episode(source, &current_episode, playback->url) || (wanted && current_episode != wanted)) {
            wcscpy(playback->url, detail);
            playback->episode = wanted;
        }
    }
    library_free_links(&links);
    return *playback->url != 0;
}

typedef struct { const char *first, *end; } Span;
typedef struct { Span name, fields; const char *start; bool closing; } Tag;

static bool space(char byte) { return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n' || byte == '\f'; }

static bool word(Span text, const char *literal)
{
    size_t length = strlen(literal);
    return text.first && (size_t)(text.end - text.first) == length && _strnicmp(text.first, literal, length) == 0;
}

static bool next_tag(Span *input, Tag *tag)
{
    while (input->first < input->end) {
        const char *start = memchr(input->first, '<', (size_t)(input->end - input->first));
        if (!start || start + 1 == input->end) break;
        if (input->end - start >= 4 && memcmp(start, "<!--", 4) == 0) {
            const char *close = strstr(start + 4, "-->");
            if (!close || close + 3 > input->end) break;
            input->first = close + 3;
            continue;
        }
        const char *name = start + 1;
        bool closing = *name == '/';
        if (closing) ++name;
        const char *at = name;
        while (at < input->end && ((*at >= 'a' && *at <= 'z') || (*at >= 'A' && *at <= 'Z') ||
            (*at >= '0' && *at <= '9') || *at == '-')) ++at;
        const char *fields = at;
        char quote = 0;
        for (; at < input->end; ++at) {
            if (quote) { if (*at == quote) quote = 0; }
            else if (*at == '\'' || *at == '"') quote = *at;
            else if (*at == '>') break;
        }
        if (at == input->end) break;
        input->first = at + 1;
        if (fields == name) continue;
        *tag = (Tag){{name, fields}, {fields, at}, start, closing};
        return true;
    }
    input->first = input->end;
    return false;
}

static Span attribute(Tag tag, const char *name)
{
    const char *at = tag.fields.first, *end = tag.fields.end;
    while (at < end) {
        while (at < end && space(*at)) ++at;
        const char *key = at;
        while (at < end && !space(*at) && *at != '=') ++at;
        Span field = {key, at};
        while (at < end && space(*at)) ++at;
        if (at == end) break;
        if (*at != '=') continue;
        ++at;
        while (at < end && space(*at)) ++at;
        if (at == end) break;
        char quote = (*at == '\'' || *at == '"') ? *at++ : 0;
        const char *value = at;
        while (at < end && (quote ? *at != quote : !space(*at))) ++at;
        if (word(field, name)) return (Span){value, at};
        if (quote && at < end) ++at;
    }
    return (Span){0};
}

static bool has_class(Tag tag, const char *name)
{
    Span classes = attribute(tag, "class");
    for (const char *at = classes.first; at && at < classes.end;) {
        while (at < classes.end && space(*at)) ++at;
        const char *begin = at;
        while (at < classes.end && !space(*at)) ++at;
        if (word((Span){begin, at}, name)) return true;
    }
    return false;
}

static void skip_raw(Span *input, Tag tag);

static Span contents(Span *input, Tag open)
{
    const char *start = input->first;
    size_t length = (size_t)(open.name.end - open.name.first);
    unsigned depth = 1;
    Tag tag;
    while (next_tag(input, &tag)) {
        if (!tag.closing) skip_raw(input, tag);
        if ((size_t)(tag.name.end - tag.name.first) != length || _strnicmp(tag.name.first, open.name.first, length) != 0) continue;
        if (tag.closing) { if (--depth == 0) return (Span){start, tag.start}; }
        else ++depth;
    }
    return (Span){0};
}

static void skip_raw(Span *input, Tag tag)
{
    const char *close = word(tag.name, "script") ? "</script" : word(tag.name, "style") ? "</style" : NULL;
    if (!close) return;
    size_t size = strlen(close);
    for (const char *at = input->first; input->end - at >= (ptrdiff_t)size; ++at) {
        if (_strnicmp(at, close, size) == 0) { input->first = at; next_tag(input, &tag); return; }
    }
    input->first = input->end;
}

static void html_text(Span source, wchar_t text[AGE_TEXT])
{
    text[0] = 0;
    if (!source.first) return;
    char utf8[AGE_TEXT * 4];
    size_t bytes = 0;
    const char *at = source.first;
    Tag tag;
    Span tags = source;
    while (at < source.end) {
        bool found = next_tag(&tags, &tag);
        const char *until = found ? tag.start : source.end;
        size_t length = (size_t)(until - at);
        if (length >= sizeof utf8 - bytes) return;
        memcpy(utf8 + bytes, at, length);
        bytes += length;
        if (found && word(tag.name, "br") && bytes + 1 < sizeof utf8) utf8[bytes++] = '/';
        at = tags.first;
    }
    wchar_t raw[AGE_TEXT];
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, (int)bytes, raw, ARRAYSIZE(raw) - 1);
    if (length <= 0) return;
    raw[length] = 0;
    size_t used = 0;
    for (wchar_t *p = raw; *p;) {
        if (*p == L'&') {
            wchar_t *end = wcschr(p + 1, L';');
            if (end && end - p <= 12) {
                unsigned long value = 0;
                if (p[1] == L'#') {
                    bool hex = p[2] == L'x' || p[2] == L'X';
                    wchar_t *last;
                    value = wcstoul(p + (hex ? 3 : 2), &last, hex ? 16 : 10);
                    if (last != end) value = 0;
                } else {
                    static const struct { const wchar_t *name; wchar_t value; } entities[] = {
                        {L"amp;", L'&'}, {L"quot;", L'"'}, {L"apos;", L'\''}, {L"lt;", L'<'}, {L"gt;", L'>'}, {L"nbsp;", L' '}
                    };
                    for (size_t i = 0; i < ARRAYSIZE(entities); ++i)
                        if (wcsncmp(p + 1, entities[i].name, (size_t)(end - p)) == 0) value = entities[i].value;
                }
                if (value && value <= 0xffff && !(value >= 0xd800 && value <= 0xdfff)) {
                    text[used++] = (wchar_t)value;
                    p = end + 1;
                    continue;
                }
            }
        }
        text[used++] = *p++;
    }
    text[used] = 0;
}

static bool detail_href(Span href, wchar_t series[AGE_SERIES_ID])
{
    wchar_t url[256];
    if (!href.first || href.first == href.end) return false;
    size_t prefix = *href.first == '/' ? ARRAYSIZE(age_host) - 1 : 0;
    size_t length = (size_t)(href.end - href.first);
    if (length + prefix >= ARRAYSIZE(url)) return false;
    if (prefix) wmemcpy(url, age_host, prefix);
    for (size_t i = 0; i < length; ++i) url[prefix + i] = (unsigned char)href.first[i];
    url[prefix + length] = 0;
    return age_detail_id(url, series);
}

static void normalize(const wchar_t *text, wchar_t output[AGE_TEXT])
{
    wchar_t unicode[AGE_TEXT];
    output[0] = 0;
    if (NormalizeString(NormalizationKC, text, -1, unicode, ARRAYSIZE(unicode)) <= 0) return;
    size_t used = 0;
    for (const wchar_t *at = unicode; *at; ++at) {
        WORD type = 0;
        GetStringTypeW(CT_CTYPE1, at, 1, &type);
        if (type & (C1_SPACE | C1_PUNCT | C1_CNTRL)) continue;
        output[used++] = *at >= L'A' && *at <= L'Z' ? *at + (L'a' - L'A') : *at;
    }
    output[used] = 0;
}

typedef struct {
    wchar_t titles[2][AGE_TEXT], normalized[2][AGE_TEXT], date[16];
    int year;
} WorkIdentity;

typedef struct { wchar_t series[AGE_SERIES_ID]; int score; bool ambiguous; } Match;

static int identify(const WorkIdentity *work, const wchar_t *title)
{
    wchar_t name[AGE_TEXT];
    normalize(title, name);
    if (!*name) return 0;
    if (wcscmp(work->normalized[1], name) == 0) return 2;
    return wcscmp(work->normalized[0], name) == 0 ? 1 : 0;
}

static int release_year(const wchar_t *date)
{
    if (wcsspn(date, L"0123456789") != 4) return 0;
    long year = wcstol(date, NULL, 10);
    return year >= 1900 && year <= 2100 ? (int)year : 0;
}

static void consider_card(Span card, const WorkIdentity *work, Match *best)
{
    wchar_t id[AGE_SERIES_ID] = L"";
    wchar_t first_aired[AGE_TEXT] = L"";
    int names = 0;
    Tag tag;
    while (next_tag(&card, &tag)) {
        if (tag.closing) continue;
        if (word(tag.name, "h5") && has_class(tag, "card-title")) {
            Span heading = contents(&card, tag);
            if (heading.first && next_tag(&heading, &tag) && word(tag.name, "a") && detail_href(attribute(tag, "href"), id)) {
                wchar_t title[AGE_TEXT];
                html_text(contents(&heading, tag), title);
                names = max(names, identify(work, title));
            }
        } else if (word(tag.name, "div") && has_class(tag, "video_detail_info")) {
            Span field = contents(&card, tag);
            if (!field.first || !next_tag(&field, &tag) || !word(tag.name, "span")) continue;
            wchar_t label[AGE_TEXT], value[AGE_TEXT];
            html_text(contents(&field, tag), label);
            html_text(field, value);
            if (wcsstr(label, L"首播时间")) {
                const wchar_t *start = value + wcsspn(value, L" \r\n\t");
                wcscpy(first_aired, start);
            } else if (wcsstr(label, L"原版名称") || wcsstr(label, L"其他名称")) {
                names = max(names, identify(work, value));
                for (wchar_t *part = value; part;) {
                    wchar_t *split = wcspbrk(part, L"/／|｜;；");
                    if (split) *split++ = 0;
                    names = max(names, identify(work, part));
                    part = split;
                }
            }
        } else skip_raw(&card, tag);
    }
    int year = release_year(first_aired);
    if (!*id || !names || (work->year && year && work->year != year)) return;
    int score = names + (year && year == work->year ? 4 : 0) +
        (*work->date && wcsncmp(work->date, first_aired, 10) == 0 ? 8 : 0);
    if (score > best->score) {
        wcscpy(best->series, id);
        best->score = score;
        best->ambiguous = false;
    } else if (score == best->score && wcscmp(best->series, id) != 0) best->ambiguous = true;
}

static bool search_url(const wchar_t *title, wchar_t url[2048])
{
    char *encoded = storage_utf8(title);
    if (!encoded) return false;
    size_t length = wcslen(wcscpy(url, L"https://www.agedm.io/search?query="));
    const char hex[] = "0123456789ABCDEF";
    const unsigned char *at = (const unsigned char *)encoded;
    for (; *at && length + 4 < 2048; ++at) {
        if ((*at >= 'a' && *at <= 'z') || (*at >= 'A' && *at <= 'Z') || (*at >= '0' && *at <= '9') || strchr("-_.~", *at))
            url[length++] = *at;
        else { url[length++] = L'%'; url[length++] = hex[*at >> 4]; url[length++] = hex[*at & 15]; }
    }
    bool ok = !*at && *encoded;
    url[length] = 0;
    free(encoded);
    return ok;
}

static void sqlite_age_address(sqlite3_context *context, int argc, sqlite3_value **argv)
{
    (void)argc;
    sqlite3_result_int(context, age_series_url(sqlite3_value_text16(argv[0]), NULL));
}

static bool prepare_match(sqlite3 *db, const char *sql, const wchar_t *id, AgeMatchMode mode, sqlite3_stmt **row)
{
    return db && sqlite3_create_function_v2(db, "is_age_address", 1, SQLITE_UTF8 | SQLITE_DETERMINISTIC, NULL,
        sqlite_age_address, NULL, NULL, NULL) == SQLITE_OK && sqlite3_prepare_v2(db, sql, -1, row, NULL) == SQLITE_OK &&
        sqlite3_bind_text16(*row, 1, id, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_int(*row, 2, mode == AGE_MATCH_ON_DEMAND) == SQLITE_OK;
}

#define MATCHABLE_WORK " a.id=?1 AND (?2 OR EXISTS(SELECT 1 FROM follow_records WHERE anime_id=a.id))" \
    " AND NOT EXISTS(SELECT 1 FROM playback_links l WHERE l.anime_id=a.id AND (NOT ?2 OR is_age_address(l.url)))"

static int read_identity(const wchar_t *database, const wchar_t *id, AgeMatchMode mode, WorkIdentity *work)
{
    const char query[] = "SELECT a.title_cn,a.title_native,a.start_date,a.season_year FROM anime a WHERE" MATCHABLE_WORK;
    sqlite3 *db = storage_read(database);
    sqlite3_stmt *row = NULL;
    int result = prepare_match(db, query, id, mode, &row) ? sqlite3_step(row) : SQLITE_ERROR;
    if (result == SQLITE_ROW) {
        for (int i = 0; i < 2; ++i) {
            const wchar_t *title = sqlite3_column_text16(row, i);
            if (title && wcslen(title) < AGE_TEXT) wcscpy(work->titles[i], title);
            normalize(work->titles[i], work->normalized[i]);
        }
        const wchar_t *date = sqlite3_column_text16(row, 2);
        if (date && wcslen(date) >= 10) wmemcpy(work->date, date, 10);
        work->year = release_year(work->date);
        if (!work->year) work->year = sqlite3_column_int(row, 3);
    }
    sqlite3_finalize(row);
    sqlite3_close(db);
    return result;
}

static AgeBindResult save_match(const wchar_t *database, const wchar_t *work, AgeMatchMode mode, const Match *match)
{
    const char insert[] = "WITH saved(n,position) AS (SELECT count(*),coalesce(max(sort_order)+1,0) FROM playback_links WHERE anime_id=?1)"
        " INSERT OR IGNORE INTO playback_links(id,anime_id,name,url,sort_order,is_default,updated_at)"
        " SELECT 'c-age:'||lower(hex(randomblob(16))),a.id,?4,?3,s.position,s.n=0,strftime('%Y-%m-%dT%H:%M:%fZ','now')"
        " FROM anime a CROSS JOIN saved s WHERE" MATCHABLE_WORK;
    wchar_t url[AGE_SERIES_URL];
    swprintf(url, ARRAYSIZE(url), L"%ls/detail/%ls", age_host, match->series);
    sqlite3 *db = storage_open(database);
    sqlite3_stmt *row = NULL;
    bool saved = prepare_match(db, insert, work, mode, &row) && sqlite3_bind_text16(row, 3, url, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_text16(row, 4, L"AGE 自动匹配", -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_DONE;
    AgeBindResult result = !saved ? AGE_STORAGE_ERROR : sqlite3_changes(db) ? AGE_BOUND : AGE_ALREADY_CONFIGURED;
    sqlite3_finalize(row);
    sqlite3_close(db);
    return result;
}

static HttpResponse age_request(void *context, const wchar_t *url, size_t limit)
{
    return http_request(context, url, NULL, limit);
}

AgeBindResult age_bind(const wchar_t *database, const wchar_t *work, AgeMatchMode mode, AgeRequest request, void *context, volatile LONG *cancel)
{
    if (http_cancelled(cancel)) return AGE_CANCELLED;
    WorkIdentity identity = {0};
    int status = read_identity(database, work, mode, &identity);
    if (status != SQLITE_ROW) return status == SQLITE_DONE ? AGE_ALREADY_CONFIGURED : AGE_STORAGE_ERROR;
    HttpClient http = {0};
    if (!request) { http_open(&http, cancel); request = age_request; context = &http; }
    Match match = {0};
    bool reached = false;
    for (int i = 0; i < 2 && !http_cancelled(cancel); ++i) {
        wchar_t url[2048];
        if (!*identity.normalized[i] || (i && wcscmp(identity.titles[0], identity.titles[1]) == 0) ||
            !search_url(identity.titles[i], url)) continue;
        HttpResponse response = request(context, url, AGE_HTML_LIMIT);
        if (response.status == 200 && response.body && response.length <= AGE_HTML_LIMIT) {
            reached = true;
            Span html = {response.body, response.body + response.length};
            Tag tag;
            while (next_tag(&html, &tag)) {
                if (tag.closing) continue;
                if (word(tag.name, "div") && has_class(tag, "card-body")) {
                    Span card = contents(&html, tag);
                    if (card.first) consider_card(card, &identity, &match);
                } else skip_raw(&html, tag);
            }
        }
        free(response.body);
        if (response.status != 200 || (match.score >= 14 && !match.ambiguous)) break;
    }
    http_close(&http);
    if (http_cancelled(cancel)) return AGE_CANCELLED;
    if (match.ambiguous) return AGE_AMBIGUOUS;
    if (match.score) return save_match(database, work, mode, &match);
    return reached || (!*identity.normalized[0] && !*identity.normalized[1]) ? AGE_NOT_FOUND : AGE_UNAVAILABLE;
}
