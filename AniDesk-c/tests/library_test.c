#include "age_source.h"
#include "browser_bridge.h"
#include "catalog.h"
#include "library.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int number(const wchar_t *database, const char *sql)
{
    sqlite3 *db = storage_read(database);
    sqlite3_stmt *row = NULL;
    assert(db && sqlite3_prepare_v2(db, sql, -1, &row, NULL) == SQLITE_OK);
    assert(sqlite3_step(row) == SQLITE_ROW);
    int value = sqlite3_column_int(row, 0);
    sqlite3_finalize(row);
    sqlite3_close(db);
    return value;
}

static bool check_row(const wchar_t *database, const char *sql)
{
    return number(database, sql) == 1;
}

static void good(const wchar_t *database, LibraryAction action, LibraryEdit edit)
{
    assert(library_write(database, action, &edit) == LIBRARY_OK);
}

typedef struct { int calls, fail_at; } Mock;

static HttpResponse catalog_mock(void *context, const wchar_t *url, const char *query)
{
    Mock *mock = context;
    ++mock->calls;
    if (mock->calls == mock->fail_at) return (HttpResponse){.status = 503};
    const char *body;
    if (query) {
        assert(wcsstr(url, L"/v0/search/subjects?limit=30") && strstr(query, "\"sort\":\"match\""));
        assert(strstr(query, "\"keyword\":\"海风邮局\""));
        body = "{\"total\":1,\"data\":[{\"id\":42,\"name\":\"海風郵便局\",\"name_cn\":\"海风邮局\",\"date\":\"2026-10-02\"}]}";
    } else if (wcsstr(url, L"month=10") && wcsstr(url, L"offset=0")) {
        body = "{\"total\":2,\"data\":[{\"id\":42,\"name\":\"海風郵便局\",\"name_cn\":\"海风邮局\",\"date\":\"2026-10-02\","
               "\"images\":{\"medium\":\"https://lain.bgm.tv/pic/cover/demo.jpg\"}}]}";
    } else if (wcsstr(url, L"month=10")) {
        assert(wcsstr(url, L"offset=1"));
        body = "{\"total\":2,\"data\":[{\"id\":43,\"name\":\"Moon Letters\",\"date\":\"2026-10-07\"}]}";
    } else if (wcsstr(url, L"month=11")) {
        body = "{\"total\":1,\"data\":[{\"id\":42,\"name\":\"海風郵便局\",\"name_cn\":\"海风邮局\",\"date\":\"2026-10-02\","
               "\"images\":{\"medium\":\"https://lain.bgm.tv/pic/cover/demo.jpg\"}}]}";
    } else {
        assert(wcsstr(url, L"month=12"));
        body = "{\"total\":0,\"data\":[]}";
    }
    return (HttpResponse){.status = 200, .body = _strdup(body), .length = strlen(body)};
}

static void test_catalog(const wchar_t *database)
{
    sqlite3 *db = storage_open(database);
    assert(db && storage_exec(db, "INSERT INTO anime VALUES('legacy',42,154587,'旧标题','旧原名','','',"
        "'data:image/png;base64,AA==',2026,'FALL','2026-10-02','unknown','')"));
    sqlite3_close(db);
    Mock mock = {0};
    Catalog catalog = {.request = catalog_mock, .context = &mock};
    LibraryItems catalog_items = {0}, season = {0};
    assert(catalog_season(&catalog, 2026, FALL, &catalog_items));
    assert(mock.calls == 4 && catalog_items.count == 2 && library_cache_subjects(database, &catalog_items));
    library_free_items(&catalog_items);
    assert(library_read(database, LIBRARY_SEASON, 2026, FALL, &season) && season.count == 2);
    assert(wcscmp(season.items[0].id, L"legacy") == 0 && season.items[0].embedded && season.items[0].weekday == 5);
    assert(library_contains(season.items[0].title, L"海风") && library_contains(season.items[1].title, L"moon"));
    assert(!library_contains(season.items[0].title, L"风海"));
    assert(check_row(database, "SELECT anilist_id=154587 AND cover_data<>'' FROM anime WHERE id='legacy'"));
    library_free_items(&season);
    mock = (Mock){.fail_at = 2};
    assert(!catalog_season(&catalog, 2026, FALL, &catalog_items) && !catalog_items.count);
    assert(library_read(database, LIBRARY_SEASON, 2026, FALL, &season) && season.count == 2);
    library_free_items(&season);
    mock = (Mock){0};
    assert(catalog_search(&catalog, L"海风邮局", &catalog_items) && catalog_items.count == 1);
    assert(library_write(database, WORK_ADD_BACKLOG, &(LibraryEdit){.remote = &catalog_items.items[0]}) == LIBRARY_OK);
    library_free_items(&catalog_items);
    assert(library_search_local(database, L"海风", &catalog_items) && catalog_items.count == 1);
    library_free_items(&catalog_items);
    assert(check_row(database, "SELECT count(*)=1 AND min(anime_id)='legacy' FROM backlog_records"));
}

static void test_collections(const wchar_t *database)
{
    const wchar_t *id = L"legacy";
    good(database, WORK_FOLLOW, (LibraryEdit){.id = id});
    good(database, WORK_PROGRESS, (LibraryEdit){.id = id, .episode = 8});
    good(database, WORK_PROGRESS, (LibraryEdit){.id = id, .episode = 3});
    assert(library_write(database, WORK_PROGRESS, &(LibraryEdit){.id = id, .episode = 100001}) == LIBRARY_INVALID_PROGRESS);
    assert(check_row(database, "SELECT watched_episode=3 FROM backlog_records WHERE anime_id='legacy'"));

    good(database, LINK_ADD, (LibraryEdit){.id = id, .url = L"https://agedm.io/play/123/1/3", .name = L"正片"});
    good(database, LINK_ADD, (LibraryEdit){.id = id, .url = L"https://example.org/watch", .name = L"备用"});
    good(database, LINK_ADD, (LibraryEdit){.id = id, .url = L"HTTPS://EXAMPLE.ORG/watch", .name = L"备用地址"});
    assert(library_write(database, LINK_ADD, &(LibraryEdit){.id = id, .url = L"file:///C:/test", .name = L"无效"}) == LIBRARY_INVALID_URL);
    LibraryLinks links = {0};
    assert(library_read_links(database, id, &links) && links.count == 2 && links.items[0].preferred);
    assert(wcscmp(links.items[1].name, L"备用地址") == 0);
    good(database, LINK_PREFER, (LibraryEdit){.id = id, .link = links.items[1].id});
    good(database, LINK_MOVE, (LibraryEdit){.id = id, .link = links.items[1].id});
    assert(check_row(database, "SELECT a.sort_order < b.sort_order AND a.is_default=1 AND b.is_default=0 FROM playback_links a"
        " JOIN playback_links b ON a.anime_id=b.anime_id WHERE a.name='备用地址' AND b.name='正片'"));
    good(database, LINK_DELETE, (LibraryEdit){.id = id, .link = links.items[1].id});
    library_free_links(&links);
    assert(library_read_links(database, id, &links) && links.count == 1 && links.items[0].preferred);
    library_free_links(&links);

    assert(library_write(database, WORK_FINISH_BACKLOG, &(LibraryEdit){.id = id, .date = L"2026-02-29"}) == LIBRARY_INVALID_DATE);
    assert(check_row(database, "SELECT count(*)=1 FROM backlog_records WHERE anime_id='legacy'"));
    good(database, WORK_FINISH_BACKLOG, (LibraryEdit){.id = id, .date = L"2026-11-30"});
    assert(check_row(database, "SELECT source='backlog' FROM archive_records WHERE anime_id='legacy'"));
    assert(check_row(database, "SELECT (SELECT count(*) FROM follow_records)=0 AND (SELECT count(*) FROM backlog_records)=0"
        " AND (SELECT count(*) FROM playback_links)=1"));
    assert(library_write(database, WORK_ADD_BACKLOG, &(LibraryEdit){.id = id}) == LIBRARY_ALREADY_ARCHIVED);
    good(database, WORK_SAVE_RATING, (LibraryEdit){.id = id, .rating = 8.7});
    assert(library_write(database, WORK_SAVE_RATING, &(LibraryEdit){.id = id, .rating = 8.77}) == LIBRARY_INVALID_RATING);
    wchar_t text[20001];
    for (size_t i = 0; i < ARRAYSIZE(text) - 1; ++i) text[i] = L"观后感\n"[i % 4];
    text[ARRAYSIZE(text) - 1] = 0;
    good(database, WORK_SAVE_NOTE, (LibraryEdit){.id = id, .date = L"2026-11-30", .note = text});
    good(database, WORK_SAVE_DATE, (LibraryEdit){.id = id, .date = L"2024-02-29"});
    good(database, WORK_ADD_ARCHIVE, (LibraryEdit){.title = L"手动收藏", .date = L"2026-12-01"});
    LibraryItems archive = {0};
    assert(library_read(database, LIBRARY_ARCHIVE, 2026, FALL, &archive) && archive.count == 2);
    assert(wcscmp(archive.items[0].title, L"手动收藏") == 0 && wcscmp(archive.items[1].finished, L"2024-02-29") == 0);
    assert(wcscmp(archive.items[1].note, text) == 0 && archive.items[1].rating == 8.7);
    good(database, WORK_DELETE_ARCHIVE, (LibraryEdit){.id = archive.items[0].id});
    library_free_items(&archive);
    good(database, WORK_SAVE_RATING, (LibraryEdit){.id = id, .rating = -1});
    assert(check_row(database, "SELECT rating IS NULL AND length(note)=20000 FROM archive_records WHERE anime_id='legacy'"));
    good(database, WORK_RESTORE, (LibraryEdit){.id = id});
    assert(check_row(database, "SELECT (SELECT count(*) FROM archive_records)=0 AND (SELECT count(*) FROM follow_records)=1"
        " AND (SELECT count(*) FROM playback_links)=1"));
    const wchar_t *follow_url = L"https://example.org/following";
    good(database, LINK_ADD, (LibraryEdit){.id = id, .url = follow_url, .name = L"追更备用"});
    assert(library_read_links(database, id, &links) && links.count == 2 && wcscmp(links.items[1].url, follow_url) == 0);
    good(database, LINK_DELETE, (LibraryEdit){.id = id, .link = links.items[1].id});
    library_free_links(&links);
    good(database, WORK_ADD_BACKLOG, (LibraryEdit){.id = id});
    good(database, WORK_ADD_BACKLOG, (LibraryEdit){.title = L"手动补番", .original = L"テスト", .cover_file = L"art\\sea.png"});
    assert(check_row(database, "SELECT cover_data LIKE 'data:image/png;base64,%' FROM anime WHERE title_cn='手动补番'"));
}

static int local_request(const wchar_t *method, const wchar_t *route, const wchar_t *token, const wchar_t *origin, const char *json)
{
    HINTERNET session = WinHttpOpen(L"AniDesk C test", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    assert(session && WinHttpSetTimeouts(session, 2500, 2500, 2500, 3500));
    HINTERNET connection = WinHttpConnect(session, L"127.0.0.1", C_BROWSER_PORT, 0);
    assert(connection);
    HINTERNET request = WinHttpOpenRequest(connection, method, route, NULL, NULL, NULL, 0);
    assert(request);
    wchar_t headers[320] = L"Content-Type: application/json\r\n";
    if (token) { wcscat(headers, L"Authorization: Bearer "); wcscat(headers, token); wcscat(headers, L"\r\n"); }
    if (origin) { wcscat(headers, L"Origin: "); wcscat(headers, origin); wcscat(headers, L"\r\n"); }
    DWORD length = json ? (DWORD)strlen(json) : 0;
    assert(WinHttpSendRequest(request, headers, (DWORD)-1, (LPVOID)json, length, length, 0));
    assert(WinHttpReceiveResponse(request, NULL));
    DWORD status = 0, size = sizeof status;
    assert(WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                               WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX));
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return (int)status;
}

static void test_episode_routes(void)
{
    wchar_t canonical[2049];
    int episode = 0;
    assert(browser_episode(L"https://AGEDM.IO/play/123/1/3/?foo=1#t", &episode, canonical));
    assert(episode == 3 && wcscmp(canonical, L"https://agedm.io/play/123/1/3") == 0);
    assert(!browser_episode(L"https://agedm.io:443/play/123/1/3", NULL, NULL));
    assert(!browser_episode(L"https://agedm.io.example.org/play/123/1/3", NULL, NULL));
}

static void test_local_watch(const wchar_t *database)
{
    const wchar_t *id = L"legacy", *url = L"https://agedm.io/play/123/1/4";
    assert(!browser_record_local(database, L"not-in-library", url, 18, false));
    assert(!browser_record_local(database, id, L"https://example.org/video", 18, false));
    assert(browser_record_local(database, id, url, 18, false));
    assert(browser_resume_position(database, id, url) == 18);
    assert(browser_resume_position(database, id, L"https://agedm.io/play/123/1/5") == 0);
    assert(browser_record_local(database, id, url, 124, true));
    assert(browser_resume_position(database, id, url) == 0);
    assert(check_row(database, "SELECT watched_episode=4 FROM backlog_records WHERE anime_id='legacy'"));
}

static void test_unfollow(const wchar_t *database)
{
    const wchar_t *id = L"legacy", *url = L"https://agedm.io/play/123/1/5";
    assert(browser_record_local(database, id, url, 31, false));
    sqlite3 *db = storage_open(database);
    assert(db && storage_exec(db, "INSERT INTO episode_schedules(id,anime_id,episode,air_at,source,synced_at)"
        " VALUES('unfollow-test','legacy',5,'2026-12-09T12:00:00Z','anilist','2026-12-08T12:00:00Z')"));
    sqlite3_close(db);
    Day monday = calendar_day((SYSTEMTIME){.wYear = 2026, .wMonth = 12, .wDay = 7});
    Following following = {0};
    assert(load_following(database, monday, &following) == SCHEDULE_OK && following.work_count == 1 && following.airing_count == 1);
    free_following(&following);

    good(database, WORK_UNFOLLOW, (LibraryEdit){.id = id});
    good(database, WORK_UNFOLLOW, (LibraryEdit){.id = id});
    assert(load_following(database, monday, &following) == SCHEDULE_OK && !following.work_count && !following.airing_count);
    free_following(&following);
    assert(check_row(database, "SELECT count(*)=1 AND min(is_default)=1 FROM playback_links WHERE anime_id='legacy'"));
    assert(check_row(database, "SELECT watched_episode=4 FROM backlog_records WHERE anime_id='legacy'"));
    assert(check_row(database, "SELECT count(*)=0 FROM archive_records WHERE anime_id='legacy'"));
    assert(browser_resume_position(database, id, url) == 31);

    good(database, WORK_FOLLOW, (LibraryEdit){.id = id});
    assert(load_following(database, monday, &following) == SCHEDULE_OK && following.work_count == 1 && following.airing_count == 1);
    const FollowedWork *work = &following.works[0];
    assert(work->link_count == 1 && work->links[0].preferred && work->resume_episode == 5 && work->position_seconds == 31);
    free_following(&following);

    good(database, WORK_DELETE_BACKLOG, (LibraryEdit){.id = id});
    good(database, WORK_UNFOLLOW, (LibraryEdit){.id = id});
    assert(browser_resume_position(database, id, url) == 31);
    assert(check_row(database, "SELECT EXISTS(SELECT 1 FROM shared_browser_watch_events WHERE anime_id='legacy')"));
    good(database, WORK_FOLLOW, (LibraryEdit){.id = id});
}

static void test_bridge(const wchar_t *database, const wchar_t *directory)
{
    const wchar_t canonical[] = L"https://agedm.io/play/123/1/3";
    BrowserBridge *bridge = browser_start(database, directory, NULL, 0);
    assert(bridge && browser_configured(directory));
    const wchar_t *token = browser_token(bridge);
    assert(local_request(L"GET", L"/v1/ping", NULL, NULL, NULL) == 401);
    assert(local_request(L"GET", L"/v1/library", token, L"https://example.org", NULL) == 403);
    assert(local_request(L"GET", L"/v1/library", token, NULL, NULL) == 200);
    wchar_t launch[128];
    assert(browser_launch(bridge, L"legacy", canonical, launch));
    char claim[120];
    snprintf(claim, sizeof claim, "{\"ticket\":\"%ls\"}", wcschr(launch, L'#') + 1);
    assert(local_request(L"POST", L"/v1/claim", NULL, NULL, claim) == 200);
    assert(local_request(L"POST", L"/v1/claim", NULL, NULL, claim) == 400);
    SYSTEMTIME now;
    GetSystemTime(&now);
    char date[40], payload[350];
    snprintf(date, sizeof date, "%04u-%02u-%02uT%02u:%02u:%02uZ",
        (unsigned)now.wYear, (unsigned)now.wMonth, (unsigned)now.wDay,
        (unsigned)now.wHour, (unsigned)now.wMinute, (unsigned)now.wSecond);
    const char format[] = "{\"anime_id\":\"%s\",\"event_id\":\"case-%017d\",\"episode\":%d,"
        "\"url\":\"https://agedm.io/play/123/1/3\",\"position_seconds\":94,\"completed_at\":\"%s\"}";
    snprintf(payload, sizeof payload, format, "legacy", 1, 2, date);
    assert(local_request(L"POST", L"/v1/progress", token, NULL, payload) == 400);
    snprintf(payload, sizeof payload, format, "missing", 1, 3, date);
    assert(local_request(L"POST", L"/v1/progress", token, NULL, payload) == 409);
    snprintf(payload, sizeof payload, format, "legacy", 1, 3, date);
    assert(local_request(L"POST", L"/v1/progress", token, NULL, payload) == 200);
    assert(check_row(database, "SELECT last_watched_episode=3 AND last_position_seconds=94 AND last_watch_completed=0"
        " FROM browser_watch_progress WHERE anime_id='legacy'"));
    snprintf(payload, sizeof payload, format, "legacy", 2, 3, date);
    assert(local_request(L"POST", L"/v1/complete", token, NULL, payload) == 200);
    assert(local_request(L"POST", L"/v1/complete", token, NULL, payload) == 200);
    assert(check_row(database, "SELECT watched_episode=3 FROM backlog_records WHERE anime_id='legacy'"));
    assert(check_row(database, "SELECT count(*)=2 FROM shared_browser_watch_events WHERE anime_id='legacy'"));
    LibraryItems items = {0};
    assert(library_read(database, LIBRARY_BACKLOG, 2026, FALL, &items) && items.count == 2);
    bool found = false;
    for (size_t i = 0; i < items.count; ++i) {
        LibraryItem *item = &items.items[i];
        if (wcscmp(item->id, L"legacy") != 0) continue;
        found = item->episode == 3 && item->resume_episode == 3 && item->complete && wcscmp(item->resume, canonical) == 0;
    }
    assert(found);
    library_free_items(&items);
    browser_close(bridge);
}

typedef struct {
    const char *html;
    const wchar_t *database, *add_manual_to, *unfollow;
    int calls;
} AgeMock;

static HttpResponse age_mock(void *context, const wchar_t *url, size_t limit)
{
    AgeMock *mock = context;
    ++mock->calls;
    assert(wcsstr(url, L"https://www.agedm.io/search?query=%") == url && limit > 1024);
    if (mock->add_manual_to)
        good(mock->database, LINK_ADD, (LibraryEdit){.id = mock->add_manual_to, .url = L"https://example.org/watch", .name = L"手动地址"});
    if (mock->unfollow)
        good(mock->database, WORK_UNFOLLOW, (LibraryEdit){.id = mock->unfollow});
    if (!mock->html) return (HttpResponse){.status = 503};
    return (HttpResponse){.status = 200, .body = _strdup(mock->html), .length = strlen(mock->html)};
}

#define AGE_CARD(href, title, fields) "<div class='card-body'><h5 class='card-title'><a href='" href "'>" title "</a></h5>" fields "</div>"
#define AGE_FIELD(label, value) "<div class='video_detail_info'><span>" label "：</span>" value "</div>"

static void test_age_bindings(const wchar_t *database)
{
    static const char alias[] =
        AGE_CARD("/detail/100", "青空邮局", AGE_FIELD("原版名称", "青空郵便局") AGE_FIELD("首播时间", "1998-10-07"))
        AGE_CARD("https://elsewhere.test/detail/101", "青空郵便局", AGE_FIELD("首播时间", "2026-10-07"))
        AGE_CARD("http://www.agedm.io/detail/102", "<em>蓝天邮局</em>",
            AGE_FIELD("原版名称", "青空郵便局&#65281;") AGE_FIELD("其他名称", "Airmail / 青空邮局") AGE_FIELD("首播时间", "2026-10-07"));
    static const char ambiguous[] =
        AGE_CARD("/detail/120", "青空郵便局", AGE_FIELD("首播时间", "2026-10-07"))
        AGE_CARD("/detail/121", "青空郵便局", AGE_FIELD("首播时间", "2026-10-07"));
    const wchar_t *automatic = L"https://www.agedm.io/detail/102";
    sqlite3 *db = storage_open(database);
    assert(db && storage_exec(db, "INSERT INTO anime VALUES"
        "('age-a',601,0,'青空邮局','青空郵便局','','','',2026,'FALL','2026-10-07','unknown',''),"
        "('age-b',602,0,'青空邮局','青空郵便局','','','',2026,'FALL','2026-10-07','unknown',''),"
        "('age-c',603,0,'青空邮局','青空郵便局','','','',2026,'FALL','2026-10-07','unknown',''),"
        "('age-d',604,0,'青空邮局','青空郵便局','','','',2026,'FALL','2026-10-07','unknown',''),"
        "('age-e',605,0,'青空邮局','青空郵便局','','','',2026,'FALL','2026-10-07','unknown','')"));
    sqlite3_close(db);
    good(database, WORK_FOLLOW, (LibraryEdit){.id = L"age-a"});
    good(database, WORK_FOLLOW, (LibraryEdit){.id = L"age-b"});
    good(database, WORK_FOLLOW, (LibraryEdit){.id = L"age-c"});
    good(database, WORK_FOLLOW, (LibraryEdit){.id = L"age-d"});

    AgeMock mock = {.html = alias};
    assert(age_bind(database, L"age-a", AGE_MATCH_FOLLOWING, age_mock, &mock, NULL) == AGE_BOUND);
    AgePlayback playback;
    assert(age_saved_playback(database, L"age-a", NULL, 0, &playback) && wcscmp(playback.url, automatic) == 0 && playback.episode == 0);
    assert(check_row(database, "SELECT count(*)=1 AND min(is_default)=1 FROM playback_links WHERE anime_id='age-a'"));
    assert(age_bind(database, L"age-a", AGE_MATCH_FOLLOWING, age_mock, &mock, NULL) == AGE_ALREADY_CONFIGURED && mock.calls == 1);

    mock = (AgeMock){.html = ambiguous};
    assert(age_bind(database, L"age-b", AGE_MATCH_FOLLOWING, age_mock, &mock, NULL) == AGE_AMBIGUOUS && mock.calls == 2);
    assert(check_row(database, "SELECT count(*)=0 FROM playback_links WHERE anime_id='age-b'"));
    mock = (AgeMock){0};
    assert(age_bind(database, L"age-b", AGE_MATCH_FOLLOWING, age_mock, &mock, NULL) == AGE_UNAVAILABLE && mock.calls == 1);
    mock = (AgeMock){.html = "<html></html>"};
    assert(age_bind(database, L"age-b", AGE_MATCH_FOLLOWING, age_mock, &mock, NULL) == AGE_NOT_FOUND && mock.calls == 2);
    mock = (AgeMock){.html = alias};
    assert(age_bind(database, L"age-b", AGE_MATCH_FOLLOWING, age_mock, &mock, NULL) == AGE_BOUND);

    mock = (AgeMock){.html = alias, .database = database, .add_manual_to = L"age-c"};
    assert(age_bind(database, L"age-c", AGE_MATCH_FOLLOWING, age_mock, &mock, NULL) == AGE_ALREADY_CONFIGURED);
    assert(check_row(database, "SELECT count(*)=1 AND min(is_default)=1 AND min(url)='https://example.org/watch'"
        " FROM playback_links WHERE anime_id='age-c'"));
    assert(!age_saved_playback(database, L"age-c", NULL, 0, &playback));
    mock = (AgeMock){.html = alias, .database = database, .unfollow = L"age-d"};
    assert(age_bind(database, L"age-d", AGE_MATCH_FOLLOWING, age_mock, &mock, NULL) == AGE_ALREADY_CONFIGURED);
    assert(check_row(database, "SELECT count(*)=0 FROM playback_links WHERE anime_id='age-d'"));
    volatile LONG cancel = 1;
    assert(age_bind(database, L"age-d", AGE_MATCH_FOLLOWING, age_mock, &mock, &cancel) == AGE_CANCELLED && mock.calls == 1);

    const wchar_t *legacy_detail = L"http://AGEDM.IO/detail/102/?from=legacy#episodes";
    good(database, LINK_ADD, (LibraryEdit){.id = L"age-c", .url = legacy_detail, .name = L"旧地址"});
    mock = (AgeMock){.html = alias};
    assert(age_bind(database, L"age-c", AGE_MATCH_ON_DEMAND, age_mock, &mock, NULL) == AGE_ALREADY_CONFIGURED && !mock.calls);
    assert(age_saved_playback(database, L"age-c", NULL, 0, &playback) && wcscmp(playback.url, automatic) == 0 && playback.episode == 0);
    const wchar_t *watched = L"https://www.agedm.io/play/102/2/5";
    assert(browser_record_local(database, L"age-c", watched, 47, false));
    assert(age_saved_playback(database, L"age-c", legacy_detail, 0, &playback) && wcscmp(playback.url, watched) == 0);
    assert(age_saved_playback(database, L"age-c", legacy_detail, 8, &playback) && playback.episode == 8 &&
        wcscmp(playback.url, automatic) == 0);
    assert(browser_record_local(database, L"age-c", watched, 1400, true));
    assert(age_saved_playback(database, L"age-c", NULL, 0, &playback) && playback.episode == 6 && wcscmp(playback.url, automatic) == 0);

    good(database, WORK_ADD_BACKLOG, (LibraryEdit){.id = L"age-d"});
    good(database, WORK_PROGRESS, (LibraryEdit){.id = L"age-d", .episode = 4});
    good(database, LINK_ADD, (LibraryEdit){.id = L"age-d", .url = L"https://example.org/watch", .name = L"外部地址"});
    assert(!age_saved_playback(database, L"age-d", NULL, 0, &playback));
    assert(age_bind(database, L"age-d", AGE_MATCH_ON_DEMAND, age_mock, &mock, NULL) == AGE_BOUND);
    assert(age_saved_playback(database, L"age-d", NULL, 0, &playback) && playback.episode == 5 && wcscmp(playback.url, automatic) == 0);
    assert(check_row(database, "SELECT count(*)=2 AND sum(is_default AND url='https://example.org/watch')=1"
        " FROM playback_links WHERE anime_id='age-d'"));

    assert(age_bind(database, L"age-e", AGE_MATCH_ON_DEMAND, age_mock, &mock, NULL) == AGE_BOUND);
    assert(age_saved_playback(database, L"age-e", NULL, 0, &playback) && !playback.episode);
    assert(browser_record_local(database, L"age-e", watched, 18, false));
    assert(browser_resume_position(database, L"age-e", watched) == 18);
    assert(check_row(database, "SELECT NOT EXISTS(SELECT 1 FROM follow_records WHERE anime_id='age-e')"
        " AND NOT EXISTS(SELECT 1 FROM backlog_records WHERE anime_id='age-e')"));
    assert(!age_series_url(L"https://www.agedm.io.example.net/detail/102", NULL));
}

#undef AGE_CARD
#undef AGE_FIELD

static HttpResponse cover_mock(void *context, const wchar_t *url, const char *query)
{
    Mock *mock = context;
    assert(!query && wcscmp(url, L"https://lain.bgm.tv/pic/saved-test.jpg") == 0);
    if (++mock->calls == mock->fail_at) return (HttpResponse){.status = 503};
    const char jpeg[] = "\xff\xd8\xff" "cover";
    return (HttpResponse){.status = 200, .body = _strdup(jpeg), .length = sizeof jpeg - 1};
}

static void test_saved_covers(const wchar_t *database, const wchar_t *directory)
{
    sqlite3 *db = storage_open(database);
    assert(db && storage_exec(db, "INSERT INTO anime VALUES"
        "('cover-old',631,0,'Saved','','','https://lain.bgm.tv/pic/saved-test.jpg','',2025,'SPRING','','unknown',''),"
        "('cover-shared',632,0,'Shared','','','https://lain.bgm.tv/pic/saved-test.jpg','',2025,'SPRING','','unknown',''),"
        "('cover-embedded',633,0,'Embedded','','','https://lain.bgm.tv/pic/unused.jpg','data:image/png;base64,AA==',2025,'SPRING','','unknown',''),"
        "('cover-archive',634,0,'Archive','','','https://lain.bgm.tv/pic/archive-test.jpg','',2025,'SPRING','','unknown',''),"
        "('cover-catalog',635,0,'Catalog only','','','https://lain.bgm.tv/pic/catalog-only.jpg','',2025,'SPRING','','unknown','')"));
    sqlite3_close(db);
    good(database, WORK_ADD_BACKLOG, (LibraryEdit){.id = L"cover-old"});
    good(database, WORK_ADD_BACKLOG, (LibraryEdit){.id = L"cover-shared"});
    good(database, WORK_ADD_BACKLOG, (LibraryEdit){.id = L"cover-embedded"});
    good(database, WORK_FOLLOW, (LibraryEdit){.id = L"cover-shared"});
    good(database, WORK_ADD_ARCHIVE, (LibraryEdit){.id = L"cover-archive", .date = L"2026-12-12"});
    LibraryItems covers = {0};
    assert(catalog_saved_covers(database, COVERS_BACKLOG, &covers) && covers.count == 1);
    const LibraryItem *item = &covers.items[0];
    assert(*item->cover_key && wcscmp(item->cover_url, L"https://lain.bgm.tv/pic/saved-test.jpg") == 0);
    Mock mock = {.fail_at = 1};
    Catalog catalog = {.request = cover_mock, .context = &mock};
    assert(!catalog_cover(&catalog, directory, item->cover_url, item->cover_key) && mock.calls == 1);
    assert(catalog_cover(&catalog, directory, item->cover_url, item->cover_key) && mock.calls == 2);
    wchar_t file[PORTABLE_PATH_LENGTH];
    int size = swprintf(file, ARRAYSIZE(file), L"%ls\\covers\\%ls", directory, item->cover_key);
    assert(size > 0 && (size_t)size < ARRAYSIZE(file) && GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES);
    assert(!catalog_cover(&catalog, directory, item->cover_url, item->cover_key) && mock.calls == 2);
    library_free_items(&covers);
    assert(catalog_saved_covers(database, COVERS_ARCHIVE, &covers) && covers.count == 1 &&
        wcscmp(covers.items[0].cover_url, L"https://lain.bgm.tv/pic/archive-test.jpg") == 0);
    library_free_items(&covers);
    assert(catalog_saved_covers(database, COVERS_BACKLOG | COVERS_ARCHIVE | COVERS_FOLLOWING, &covers) && covers.count == 2);
    library_free_items(&covers);
}

static int live_catalog(const wchar_t *database, const wchar_t *directory)
{
    Catalog catalog;
    LibraryItems season = {0}, matches = {0};
    catalog_open(&catalog, NULL);
    bool listed = catalog_season(&catalog, 2024, WINTER, &season);
    bool cached = listed && season.count && library_cache_subjects(database, &season);
    bool searched = catalog_search(&catalog, L"葬送的芙莉莲", &matches);
    bool cover = false;
    for (size_t i = 0; searched && !cover && i < matches.count && i < 3; ++i)
        cover = catalog_cover(&catalog, directory, matches.items[i].cover_url, matches.items[i].cover_key);
    printf("Bangumi season: %zu / committed: %d; search: %zu; cover stored: %d\n", season.count, cached, matches.count, cover);
    int result = cached && searched && matches.count && cover ? 0 : 1;
    library_free_items(&season);
    library_free_items(&matches);
    catalog_close(&catalog);
    return result;
}

int wmain(int argc, wchar_t **argv)
{
    assert(argc == 2 || argc == 3);
    wchar_t database[PORTABLE_PATH_LENGTH];
    int length = swprintf(database, ARRAYSIZE(database), L"%ls\\anidesk.db", argv[1]);
    assert(length > 0 && (size_t)length < ARRAYSIZE(database));
    if (argc == 3 && wcscmp(argv[2], L"--live") == 0) return live_catalog(database, argv[1]);
    test_catalog(database);
    test_collections(database);
    test_episode_routes();
    if (argc == 3 && wcscmp(argv[2], L"--bridge") == 0) {
        test_bridge(database, argv[1]);
        puts("C browser bridge tests passed (authenticated loopback, single-use tickets and idempotent watch events).");
    }
    test_local_watch(database);
    test_unfollow(database);
    test_age_bindings(database);
    test_saved_covers(database, argv[1]);
    puts("Library tests passed (catalog and saved covers, follow and unfollow, backlog, archive, playback progress and AGE binding).");
    return 0;
}
