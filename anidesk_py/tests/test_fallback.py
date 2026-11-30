from dataclasses import replace
from datetime import UTC, datetime, timedelta

import httpx

from anidesk.domain.models import AppSettings, EpisodeSchedule, FollowRecord, FollowedAnime
from anidesk.services.fallback import FallbackSchedules
from anidesk.services.reminder import daily_updates, due_reminders
from anidesk.services.weekly import calendar_entries

NOW = datetime(2026, 9, 9, 12, tzinfo=UTC)


def payload(end=""):
    return {"items": [{"broadcast": "R/2026-09-02T12:00:00Z/P7D", "end": end,
                       "sites": [{"site": "bangumi", "id": "1"}]}]}


def cache(tmp_path, data=None):
    value = FallbackSchedules(tmp_path)
    value.cache["bangumi-data"] = {"updated": NOW.isoformat(), "data": data or payload()}
    return value


def test_estimates_offline_no_fake_episode_or_notification(tmp_path, anime):
    fallback = cache(tmp_path)
    item = FollowedAnime(anime, FollowRecord(anime.id))
    decorated = fallback.decorate([item], NOW)[0]
    assert not item.schedules
    assert decorated.schedules and all(s.episode == 0 for s in decorated.schedules)
    entries = calendar_entries([decorated], NOW.date() - timedelta(days=2), UTC)
    assert len(entries) == 1 and entries[0].estimated
    assert due_reminders([decorated], AppSettings(), NOW) == []
    assert daily_updates([decorated], NOW, UTC)[0].estimated


def test_confirmed_future_and_manual_override_win(tmp_path, anime):
    fallback = cache(tmp_path)
    schedule = EpisodeSchedule("real", anime.id, 3, (NOW + timedelta(days=1)).isoformat())
    item = FollowedAnime(anime, FollowRecord(anime.id), [schedule])
    assert fallback.decorate([item], NOW)[0] is item
    manual = replace(item, schedules=[], follow=FollowRecord(anime.id, manual_air_at=NOW.isoformat()))
    assert fallback.decorate([manual], NOW)[0] is manual


def test_end_date_and_old_open_ended_rule_stop_projection(tmp_path, anime):
    fallback = cache(tmp_path, payload("2026-09-03T00:00:00Z"))
    item = FollowedAnime(anime, FollowRecord(anime.id))
    schedules = fallback.decorate([item], NOW)[0].schedules
    assert all(s.air_at < "2026-09-03" for s in schedules)
    assert fallback.decorate([item], NOW + timedelta(days=200))[0].schedules == []
    fallback = cache(tmp_path)
    assert fallback.decorate([item], NOW + timedelta(days=200))[0].schedules == []


def test_weekday_only_never_creates_timestamp(tmp_path, anime):
    fallback = FallbackSchedules(tmp_path)
    fallback.cache["Bangumi"] = {"updated": (NOW - timedelta(days=8)).isoformat(),
        "data": [{"weekday": {"id": 3}, "items": [{"id": 1}]}]}
    item = fallback.decorate([FollowedAnime(anime, FollowRecord(anime.id))], NOW)[0]
    assert not item.schedules
    assert "周三" in item.schedule_note and "过期" in item.schedule_note


def test_cache_refresh_daily_and_failure_preserves_disk(tmp_path):
    calls = []
    failing = False

    def request(req):
        calls.append(req.url)
        return httpx.Response(503 if failing else 200,
                              json=[] if req.url.path == "/calendar" else payload())

    client = httpx.Client(transport=httpx.MockTransport(request))
    fallback = FallbackSchedules(tmp_path, client)
    fallback.refresh(now=NOW)
    assert len(calls) == 2
    fallback.refresh(now=NOW + timedelta(hours=23))
    assert len(calls) == 2
    restarted = FallbackSchedules(tmp_path, client)
    assert restarted.cache == fallback.cache
    failing = True
    restarted.refresh(now=NOW + timedelta(hours=25))
    assert len(calls) == 4 and restarted.cache == fallback.cache
    restarted.refresh(now=NOW + timedelta(hours=25, minutes=1))
    assert len(calls) == 4
    restarted.refresh(force=True, now=NOW + timedelta(hours=25, minutes=6))
    assert len(calls) == 6


def test_catalog_refresh_preserves_anilist_id(repository, anime):
    repository.upsert_anime(replace(anime, anilist_id=123))
    repository.upsert_anime(anime)
    assert repository.get_anime(anime.id).anilist_id == 123


def test_follow_commits_and_updates_ui_before_network(qtbot, tmp_path, repository, anime):
    from anidesk.services.covers import CoverCache
    from anidesk.ui.main_window import MainWindow
    from anidesk.ui.controller import AppController
    covers = CoverCache(tmp_path / "covers")
    window = MainWindow(covers)
    qtbot.addWidget(window)
    controller = AppController(window, repository, covers)
    window.season_page.set_items([anime])
    queued = []

    class Queue:
        def submit(self, function, **callbacks):
            queued.append((function, callbacks))

    controller.runner = Queue()
    controller.follow(anime.id)
    work, callbacks = queued.pop(0)
    result = work()
    assert len(repository.get_following()) == 1
    controller._cache_covers = lambda *args: None
    callbacks["on_result"](result)
    assert anime.id in window.following_page.items
    assert len(queued) == 2  # Independent AniList and shared fallback jobs.
    queued[0][1]["on_error"](RuntimeError("offline"))
    assert anime.id in window.following_page.items
    assert len(repository.get_following()) == 1
