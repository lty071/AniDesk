from __future__ import annotations

import json
from datetime import UTC, datetime, timedelta

import httpx
import pytest

from anidesk.domain.models import Season
from anidesk.providers import AniListScheduleProvider, BangumiCatalogProvider
from anidesk.providers.http import ProviderError


def test_bangumi_deduplicates_months() -> None:
    def handler(request: httpx.Request) -> httpx.Response:
        return httpx.Response(200, json={"data": [{"id": 1, "name": "Test", "name_cn": "测试", "date": "2026-07-01", "images": {}}]})

    provider = BangumiCatalogProvider(httpx.Client(transport=httpx.MockTransport(handler)))
    result = provider.list_season(2026, Season.SUMMER)
    assert len(result) == 1
    assert result[0].title_cn == "测试"


def test_bangumi_paginates_until_total_and_prefers_medium_cover() -> None:
    july_offsets: list[int] = []

    def subject(identifier: int) -> dict[str, object]:
        return {
            "id": identifier,
            "name": f"Anime {identifier}",
            "name_cn": f"动画 {identifier}",
            "date": "2026-07-01",
            "images": {
                "large": f"https://example.test/{identifier}/large.jpg",
                "medium": f"https://example.test/{identifier}/medium.jpg",
            },
        }

    def handler(request: httpx.Request) -> httpx.Response:
        month = int(request.url.params["month"])
        offset = int(request.url.params["offset"])
        if month != 7:
            return httpx.Response(200, json={"total": 0, "data": []})
        july_offsets.append(offset)
        data = [subject(index) for index in range(offset, min(offset + 100, 101))]
        return httpx.Response(200, json={"total": 101, "data": data})

    provider = BangumiCatalogProvider(httpx.Client(transport=httpx.MockTransport(handler)))

    result = provider.list_season(2026, Season.SUMMER)

    assert len(result) == 101
    assert july_offsets == [0, 100]
    assert result[0].cover_url.endswith("/medium.jpg")


def test_bangumi_retries_one_transient_page_timeout() -> None:
    attempts = 0

    def handler(request: httpx.Request) -> httpx.Response:
        nonlocal attempts
        attempts += 1
        if attempts == 1:
            raise httpx.ReadTimeout("slow", request=request)
        return httpx.Response(200, json={"total": 0, "data": []})

    provider = BangumiCatalogProvider(httpx.Client(transport=httpx.MockTransport(handler)))

    assert provider.list_season(2026, Season.SUMMER) == []
    assert attempts == 4


def test_anilist_maps_candidate_and_schedule(anime) -> None:
    def handler(request: httpx.Request) -> httpx.Response:
        body = json.loads(request.content)
        if "Candidates" in body["query"]:
            return httpx.Response(200, json={"data": {"Page": {"media": [{"id": 9, "title": {"native": anime.title_native, "romaji": "Test", "english": None}, "seasonYear": 2026, "season": "SUMMER", "status": "RELEASING", "startDate": {"year": 2026, "month": 7, "day": 1}, "nextAiringEpisode": {"episode": 2, "airingAt": 1786752000}}]}}})
        assert "notYetAired: true" not in body["query"]
        return httpx.Response(200, json={"data": {"Page": {"pageInfo": {"hasNextPage": False}, "airingSchedules": [{"episode": 2, "airingAt": 1786752000}]}}})

    provider = AniListScheduleProvider(httpx.Client(transport=httpx.MockTransport(handler)))
    assert provider.find_candidates(anime)[0].season is Season.SUMMER
    assert provider.get_schedule(anime.id, 9)[0].id == "anilist:9:2"


def test_anilist_fetches_recent_and_future_pages_for_long_series(anime, monkeypatch) -> None:
    now = datetime(2026, 9, 7, 4, 0, tzinfo=UTC)

    class FixedDateTime(datetime):
        @classmethod
        def now(cls, tz=None):
            return now.astimezone(tz)

    monkeypatch.setattr("anidesk.providers.anilist.datetime", FixedDateTime)
    # A long-running series has far more than 50 historical episodes. Its
    # recent and future schedule itself also needs multiple result pages.
    all_nodes = [
        {"episode": episode, "airingAt": int((now + timedelta(days=episode - 501)).timestamp())}
        for episode in range(1, 553)
    ]
    pages: list[int] = []

    def handler(request: httpx.Request) -> httpx.Response:
        body = json.loads(request.content)
        assert "airingAt_greater: $since" in body["query"]
        assert "sort: TIME" in body["query"]
        assert "notYetAired: true" not in body["query"]
        variables = body["variables"]
        assert variables["id"] == 9
        assert variables["since"] == int((now - timedelta(days=3)).timestamp()) - 1
        page = variables["page"]
        pages.append(page)
        selected = [node for node in all_nodes if node["airingAt"] > variables["since"]]
        start = (page - 1) * 50
        return httpx.Response(200, json={"data": {"Page": {
            "pageInfo": {"hasNextPage": start + 50 < len(selected)},
            "airingSchedules": selected[start:start + 50],
        }}})

    provider = AniListScheduleProvider(httpx.Client(transport=httpx.MockTransport(handler)))
    schedules = provider.get_schedule(anime.id, 9)

    assert pages == [1, 2]
    assert schedules[0].episode == 498
    assert schedules[-1].episode == 552
    assert {500, 501, 502}.issubset({schedule.episode for schedule in schedules})
    assert len({schedule.id for schedule in schedules}) == len(schedules)


def test_timeout_has_friendly_error() -> None:
    def handler(request: httpx.Request) -> httpx.Response:
        raise httpx.ConnectTimeout("timeout", request=request)

    provider = BangumiCatalogProvider(httpx.Client(transport=httpx.MockTransport(handler)))
    with pytest.raises(ProviderError, match="超时"):
        provider.list_season(2026, Season.SUMMER)
