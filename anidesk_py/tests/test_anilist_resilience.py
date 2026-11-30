import httpx
import pytest

from anidesk.providers.anilist import AniListScheduleProvider
from anidesk.providers.http import ProviderError


def test_rate_limit_cools_down_without_repeated_requests(monkeypatch):
    calls = []
    monkeypatch.setattr("anidesk.providers.anilist.time.monotonic", lambda: 100.0)
    monkeypatch.setattr("anidesk.providers.anilist.time.sleep", lambda _: None)

    def handler(request):
        calls.append(request)
        return httpx.Response(429, headers={"Retry-After": "120"})

    provider = AniListScheduleProvider(httpx.Client(transport=httpx.MockTransport(handler)))
    for _ in range(2):
        with pytest.raises(ProviderError):
            provider._graphql("query {}", {})
    assert len(calls) == 1
    assert provider._cooldown == 220


def test_transient_server_error_retries_once(monkeypatch):
    calls = []
    monkeypatch.setattr("anidesk.providers.anilist.time.sleep", lambda _: None)

    def handler(request):
        calls.append(request)
        return httpx.Response(503) if len(calls) == 1 else httpx.Response(200, json={"data": {"ok": True}})

    provider = AniListScheduleProvider(httpx.Client(transport=httpx.MockTransport(handler)))
    assert provider._graphql("query {}", {}) == {"ok": True}
    assert len(calls) == 2
