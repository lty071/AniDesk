import json

import httpx
import pytest
from fastapi.testclient import TestClient

from app.bangumi import SEASON_TTL_SECONDS, thumb_source_url
from app.main import create_app

TOKEN = "test-only"
HEADERS = {"Authorization": f"Bearer {TOKEN}"}
JPEG = b"\xff\xd8\xff\xe0" + b"0" * 60


def make_subject(sid, name="Native", name_cn="", date="2026-10-05", image=True):
    images = None
    if image:
        images = {
            "large": f"https://lain.bgm.tv/pic/cover/l/aa/bb/{sid}_x.jpg",
            "common": f"https://lain.bgm.tv/r/400/pic/cover/l/aa/bb/{sid}_x.jpg",
            "medium": f"https://lain.bgm.tv/r/800/pic/cover/l/aa/bb/{sid}_x.jpg",
        }
    return {
        "id": sid, "name": name, "name_cn": name_cn, "summary": "简介" * 10,
        "date": date, "images": images,
    }


def follow(anime_id, bgm_id, cover_url="", updated_at="2026-12-01T00:00:00.000Z"):
    return {"anime_id": anime_id, "title_cn": f"番 {anime_id}", "bgm_id": bgm_id,
            "cover_url": cover_url, "updated_at": updated_at}


def test_thumb_source_url_variants():
    assert thumb_source_url(
        "https://lain.bgm.tv/pic/cover/l/a1/ec/735431_i2yW5.jpg", 400
    ) == "https://lain.bgm.tv/r/400/pic/cover/l/a1/ec/735431_i2yW5.jpg"
    assert thumb_source_url(
        "https://lain.bgm.tv/r/800/pic/cover/l/a1/ec/735431_i2yW5.jpg", 200
    ) == "https://lain.bgm.tv/r/200/pic/cover/l/a1/ec/735431_i2yW5.jpg"
    assert thumb_source_url("https://example.com/pic/cover/l/a.jpg", 400) == "https://example.com/pic/cover/l/a.jpg"
    assert thumb_source_url("", 400) is None


def test_season_paginates_dedupes_caches_and_serves_stale(tmp_path):
    calls = []
    state = {"fail": False}

    def handler(request: httpx.Request) -> httpx.Response:
        calls.append((request.method, str(request.url), dict(request.url.params)))
        if state["fail"]:
            return httpx.Response(503, json={"title": "down"})
        if request.url.host == "lain.bgm.tv":
            if "/r/400/pic/cover/l/aa/bb/101_x.jpg" in str(request.url):
                return httpx.Response(200, content=JPEG, headers={"content-type": "image/jpeg"})
            return httpx.Response(404)
        assert request.url.path == "/v0/subjects"
        month = request.url.params["month"]
        offset = request.url.params.get("offset", "0")
        assert request.url.params["type"] == "2"
        assert request.url.params["year"] == "2026"
        if month == "10" and offset == "0":
            return httpx.Response(200, json={"total": 3, "limit": 100, "offset": 0, "data": [
                make_subject(102, "B", "乙", "2026-10-09"),
                make_subject(101, "A", "甲", "2026-10-03"),
            ]})
        if month == "10" and offset == "2":
            return httpx.Response(200, json={"total": 3, "limit": 100, "offset": 2, "data": [
                make_subject(103, "C", "", "2026-10-20", image=False),
            ]})
        if month == "11":
            return httpx.Response(200, json={"total": 1, "limit": 100, "offset": 0, "data": [
                make_subject(101, "A", "甲", "2026-10-03"),
            ]})
        return httpx.Response(200, json={"total": 0, "limit": 100, "offset": 0, "data": []})

    now = [10_000.0]
    app = create_app(
        token=TOKEN, db_path=tmp_path / "ani-sync.db",
        upstream_transport=httpx.MockTransport(handler), clock=lambda: now[0],
    )
    with TestClient(app) as client:
        assert client.get("/api/catalog/season", params={"year": 2026, "season": "FALL"}).status_code == 401
        assert client.get(
            "/api/catalog/season", headers=HEADERS, params={"year": 2026, "season": "AUTUMN"}
        ).status_code == 400

        response = client.get("/api/catalog/season", headers=HEADERS, params={"year": 2026, "season": "fall"})
        assert response.status_code == 200, response.text
        body = response.json()
        assert body["cached"] is False and body["stale"] is False
        assert [item["bgm_id"] for item in body["items"]] == [101, 102, 103]
        first = body["items"][0]
        assert first["anime_id"] == "bgm:101"
        assert first["title_cn"] == "甲" and first["title_native"] == "A"
        assert first["cover_url"] == "https://lain.bgm.tv/pic/cover/l/aa/bb/101_x.jpg"
        assert first["thumb_url"] == "/api/thumbs/bgm:101?s=400"
        assert first["season_year"] == 2026 and first["season"] == "FALL"
        assert first["start_date"] == "2026-10-03"
        assert "summary" not in first
        no_image = body["items"][2]
        assert no_image["cover_url"] == "" and "thumb_url" not in no_image

        # 10 月分两页 + 11 月一页 + 12 月一页 = 4 次上游请求
        assert len(calls) == 4

        # 第二次直接读缓存
        again = client.get("/api/catalog/season", headers=HEADERS, params={"year": 2026, "season": "FALL"})
        assert again.json()["cached"] is True and again.json()["stale"] is False
        assert len(calls) == 4

        # 目录结果里记住的封面可以直接取缩略图
        thumb = client.get("/api/thumbs/bgm:101?s=400", headers=HEADERS)
        assert thumb.status_code == 200 and thumb.content == JPEG

        # 过期后上游故障：返回旧缓存并标记 stale
        state["fail"] = True
        now[0] += SEASON_TTL_SECONDS + 1
        stale = client.get("/api/catalog/season", headers=HEADERS, params={"year": 2026, "season": "FALL"})
        assert stale.status_code == 200
        assert stale.json()["cached"] is True and stale.json()["stale"] is True
        assert [item["bgm_id"] for item in stale.json()["items"]] == [101, 102, 103]


def test_search_maps_season_and_caches(tmp_path):
    calls = []

    def handler(request: httpx.Request) -> httpx.Response:
        calls.append((request.method, str(request.url)))
        assert request.method == "POST" and request.url.path == "/v0/search/subjects"
        assert request.url.params["limit"] == "30"
        body = json.loads(request.content)
        assert body == {"keyword": "药屋", "sort": "match", "filter": {"type": [2], "nsfw": False}}
        return httpx.Response(200, json={"total": 1, "limit": 30, "offset": 0, "data": [
            make_subject(568244, "薬屋のひとりごと", "药屋少女的呢喃", "2026-04-15"),
        ]})

    app = create_app(token=TOKEN, db_path=tmp_path / "ani-sync.db",
                     upstream_transport=httpx.MockTransport(handler))
    with TestClient(app) as client:
        response = client.get("/api/catalog/search", headers=HEADERS, params={"q": "  药屋  "})
        assert response.status_code == 200, response.text
        body = response.json()
        assert body["query"] == "药屋" and body["cached"] is False
        item = body["items"][0]
        assert item["bgm_id"] == 568244
        assert item["season_year"] == 2026 and item["season"] == "SPRING"
        assert len(calls) == 1

        cached = client.get("/api/catalog/search", headers=HEADERS, params={"q": "药屋"})
        assert cached.json()["cached"] is True
        assert len(calls) == 1

        assert client.get("/api/catalog/search", headers=HEADERS, params={"q": "   "}).status_code == 400


def test_search_upstream_failure_without_cache(tmp_path):
    app = create_app(token=TOKEN, db_path=tmp_path / "ani-sync.db",
                     upstream_transport=httpx.MockTransport(lambda request: httpx.Response(503)))
    with TestClient(app) as client:
        assert client.get("/api/catalog/search", headers=HEADERS, params={"q": "x"}).status_code == 502


def test_subject_detail_has_summary_and_caches(tmp_path):
    calls = []

    def handler(request: httpx.Request) -> httpx.Response:
        calls.append(request.url.path)
        assert request.url.path == "/v0/subjects/568244"
        return httpx.Response(200, json=make_subject(568244, "薬屋", "药屋少女", "2026-10-05"))

    app = create_app(token=TOKEN, db_path=tmp_path / "ani-sync.db",
                     upstream_transport=httpx.MockTransport(handler))
    with TestClient(app) as client:
        response = client.get("/api/catalog/subject/568244", headers=HEADERS)
        assert response.status_code == 200
        item = response.json()["item"]
        assert item["summary"] == "简介" * 10
        assert item["season_year"] == 2026 and item["season"] == "FALL"
        assert response.json()["cached"] is False
        again = client.get("/api/catalog/subject/568244", headers=HEADERS)
        assert again.json()["cached"] is True and len(calls) == 1


def test_thumbs_cache_auth_and_sizes(tmp_path):
    requests_seen = []

    def handler(request: httpx.Request) -> httpx.Response:
        requests_seen.append(str(request.url))
        if request.url.host == "lain.bgm.tv":
            if "/r/400/pic/cover/l/aa/bb/555_x.jpg" in str(request.url) or "/r/200/" in str(request.url):
                return httpx.Response(200, content=JPEG, headers={"content-type": "image/jpeg"})
            return httpx.Response(404)
        if request.url.path == "/v0/subjects/999":
            return httpx.Response(404)
        return httpx.Response(500)

    app = create_app(token=TOKEN, db_path=tmp_path / "ani-sync.db",
                     upstream_transport=httpx.MockTransport(handler))
    with TestClient(app) as client:
        client.post("/api/sync", headers=HEADERS, json={
            "base_rev": 0, "backlog": [], "progress": [],
            "follows": [follow("bgm:555", 555, "https://lain.bgm.tv/pic/cover/l/aa/bb/555_x.jpg")],
        })
        assert client.get("/api/thumbs/bgm:555").status_code == 401

        response = client.get("/api/thumbs/bgm:555", headers=HEADERS, params={"s": 400})
        assert response.status_code == 200, response.text
        assert response.content == JPEG
        assert response.headers["content-type"].startswith("image/jpeg")
        assert "immutable" in response.headers["cache-control"]
        assert any(url == "https://lain.bgm.tv/r/400/pic/cover/l/aa/bb/555_x.jpg" for url in requests_seen)

        count = len(requests_seen)
        hit = client.get("/api/thumbs/bgm:555", headers=HEADERS, params={"s": 400})
        assert hit.status_code == 200 and hit.content == JPEG
        assert len(requests_seen) == count  # 命中磁盘，不再回源

        small = client.get("/api/thumbs/555", headers=HEADERS, params={"s": 200})
        assert small.status_code == 200
        assert any(url == "https://lain.bgm.tv/r/200/pic/cover/l/aa/bb/555_x.jpg" for url in requests_seen)

        assert client.get("/api/thumbs/bgm:555", headers=HEADERS, params={"s": 300}).status_code == 400
        assert client.get("/api/thumbs/bgm:999", headers=HEADERS).status_code == 404
        assert client.get("/api/thumbs/not-an-id", headers=HEADERS).status_code == 404


def test_thumb_cache_eviction_and_clear(tmp_path):
    payload = b"\xff\xd8\xff" + b"a" * 997  # 1000 字节
    urls = {
        f"https://lain.bgm.tv/r/400/pic/cover/l/aa/bb/{n}_x.jpg": payload for n in (1, 2, 3)
    }

    def handler(request: httpx.Request) -> httpx.Response:
        data = urls.get(str(request.url))
        if data is None:
            return httpx.Response(404)
        return httpx.Response(200, content=data, headers={"content-type": "image/jpeg"})

    app = create_app(token=TOKEN, db_path=tmp_path / "ani-sync.db",
                     upstream_transport=httpx.MockTransport(handler), thumb_limit_bytes=2500)
    with TestClient(app) as client:
        client.post("/api/sync", headers=HEADERS, json={
            "base_rev": 0, "backlog": [], "progress": [],
            "follows": [
                follow("bgm:1", 1, "https://lain.bgm.tv/pic/cover/l/aa/bb/1_x.jpg"),
                follow("bgm:2", 2, "https://lain.bgm.tv/pic/cover/l/aa/bb/2_x.jpg"),
                follow("bgm:3", 3, "https://lain.bgm.tv/pic/cover/l/aa/bb/3_x.jpg"),
            ],
        })
        for n in (1, 2):
            assert client.get(f"/api/thumbs/bgm:{n}?s=400", headers=HEADERS).status_code == 200
        stats = client.get("/api/cache/stats", headers=HEADERS).json()
        assert stats["thumbs"]["files"] == 2 and stats["thumbs"]["bytes"] == 2000

        # 第三张写进来后超过 2500 字节上限，最旧的被淘汰
        assert client.get("/api/thumbs/bgm:3?s=400", headers=HEADERS).status_code == 200
        stats = client.get("/api/cache/stats", headers=HEADERS).json()
        assert stats["thumbs"]["files"] == 2 and stats["thumbs"]["bytes"] == 2000
        assert stats["thumbs"]["limit_bytes"] == 2500

        cleared = client.delete("/api/cache/thumbs", headers=HEADERS)
        assert cleared.status_code == 200
        assert cleared.json() == {"removed_files": 2, "freed_bytes": 2000}
        stats = client.get("/api/cache/stats", headers=HEADERS).json()
        assert stats["thumbs"]["files"] == 0 and stats["thumbs"]["bytes"] == 0
