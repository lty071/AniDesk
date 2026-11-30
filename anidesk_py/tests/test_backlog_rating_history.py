import sqlite3
from pathlib import Path
from datetime import UTC, date, datetime
from dataclasses import replace

import pytest
from PySide6.QtCore import QSettings

from anidesk.domain.models import (AiringInfo, Anime, ArchiveRecord, ArchivedAnime, BacklogAnime,
                                  BackupKind, EpisodeSchedule, FollowedAnime, FollowRecord)
from anidesk.storage import SqliteRepository
from anidesk.services.backup import BackupService
from anidesk.services.fallback import FallbackSchedules
from anidesk.services.weekly import calendar_entries, display_entries
from anidesk.services.covers import CoverCache
from anidesk.ui.backlog_page import BacklogPage
from anidesk.ui.archive_page import ArchivePage
from anidesk.ui.note_editor import NoteEditor


def test_old_database_migration_preserves_records_and_creates_snapshot(tmp_path):
    database = tmp_path / "anidesk.db"
    initial = Path(__file__).parents[1] / "src/anidesk/storage/migrations/001_initial.sql"
    with sqlite3.connect(database) as connection:
        connection.executescript(initial.read_text())
        connection.execute("INSERT INTO anime(id,title_cn,title_native,season_year,season,updated_at) VALUES('old','老作品','',2026,'SUMMER','')")
        connection.execute("INSERT INTO archive_records VALUES('old','2026-09-09','完整感想','manual','')")
    repository = SqliteRepository(database)
    repository.initialize()
    repository.initialize()
    item = repository.get_archive()[0]
    assert item.archive.note == "完整感想" and item.archive.rating is None
    assert (tmp_path / "backups/before-schema-v2.db").exists()
    assert repository.get_backlog() == []


def test_backlog_persists_progress_and_archives_only_when_requested(repository, anime):
    repository.upsert_anime(anime)
    repository.add_backlog(anime.id)
    repository.update_backlog(anime.id, 8)
    repository.add_backlog(anime.id)
    assert SqliteRepository(repository.database_path).get_backlog()[0].watched_episode == 8
    assert repository.get_archive() == []
    repository.archive_backlog(anime.id, "2026-09-20")
    assert repository.get_backlog() == []
    assert repository.get_archive()[0].archive.finished_at == "2026-09-20"


def test_rating_updates_clear_and_do_not_get_overwritten_by_note_save(repository, anime):
    repository.upsert_anime(anime)
    record = ArchiveRecord(anime.id, "2026-09-20", "原感想")
    repository.archive_anime(record)
    repository.update_archive_rating(anime.id, 8.7)
    repository.archive_anime(replace(record, note="新感想"))
    assert repository.get_archive()[0].archive.rating == 8.7
    repository.update_archive_rating(anime.id, 0.0)
    assert repository.get_archive()[0].archive.rating == 0.0
    repository.update_archive_rating(anime.id, None)
    assert repository.get_archive()[0].archive.rating is None
    for bad in (-1, 10.1, 8.75, float("nan")):
        with pytest.raises(ValueError):
            repository.update_archive_rating(anime.id, bad)


def test_rating_and_backlog_backup_roundtrip(repository, anime, tmp_path):
    repository.upsert_anime(anime)
    repository.add_backlog(anime.id)
    repository.update_backlog(anime.id, 17)
    backup = BackupService(repository, snapshots=tmp_path / "snapshots")
    payload = backup.create(BackupKind.BACKLOG)
    repository.delete_backlog(anime.id)
    backup.import_bytes(payload)
    assert repository.get_backlog()[0].watched_episode == 17
    repository.archive_backlog(anime.id, "2026-09-20")
    repository.update_archive_rating(anime.id, 9.2)
    payload = backup.create(BackupKind.ARCHIVE)
    repository.delete_archive(anime.id)
    backup.import_bytes(payload)
    assert repository.get_archive()[0].archive.rating == 9.2


def test_sync_preserves_past_and_replaces_upcoming_and_corrects_episode(repository, anime):
    repository.upsert_anime(anime)
    repository.follow_anime(anime.id)
    old = EpisodeSchedule("old", anime.id, 1, "2026-07-01T12:00:00Z")
    future = EpisodeSchedule("future", anime.id, 12, "2026-09-27T12:00:00Z")
    repository.replace_schedules(anime.id, [old, future])
    now = datetime(2026, 9, 20, tzinfo=UTC)
    repository.merge_schedules(anime.id, [replace(future, air_at="2026-09-28T12:00:00Z")], now)
    item = repository.get_following()[0]
    assert len(item.schedules) == 2
    assert len(calendar_entries([item], date(2026, 6, 29), UTC)) == 1
    repository.merge_schedules(anime.id, [], now)
    assert repository.get_following()[0].schedules == [old]


def test_known_final_episode_and_completion_stop_projection(tmp_path, anime):
    fallback = FallbackSchedules(tmp_path)
    fallback.cache["bangumi-data"] = {"updated": "2026-09-20T00:00:00Z", "data": {"items": [
        {"broadcast": "R/2026-07-05T12:00:00Z/P7D", "sites": [{"site": "bangumi", "id": str(anime.bgm_id)}]}]}}
    fallback.cache["Bangumi"] = {"updated": "2026-09-20T00:00:00Z", "data": [{"weekday": {"id": 7}, "items": [{"id": anime.bgm_id}]}]}
    final = EpisodeSchedule("final", anime.id, 12, "2026-09-27T12:00:00Z")
    item = FollowedAnime(anime, FollowRecord(anime.id), [final], airing_info=AiringInfo("RELEASING", 12))
    decorated = fallback.decorate([item], datetime(2026, 9, 28, tzinfo=UTC))[0]
    assert not display_entries([decorated], date(2026, 9, 28), UTC)
    assert len(calendar_entries([decorated], date(2026, 9, 21), UTC)) == 1
    item.airing_info = AiringInfo("FINISHED", 12)
    assert not display_entries(fallback.decorate([item]), date(2026, 10, 5), UTC)


def test_backlog_ui_progress_signal_and_empty_cover(qtbot, tmp_path, anime):
    page = BacklogPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    page.set_items([BacklogAnime(anime, 3)])
    with qtbot.waitSignal(page.progress_requested) as signal:
        page.next.click()
    assert signal.args == [anime.id, 4]
    assert not page.next.isEnabled()
    page.set_items([BacklogAnime(anime, 4)])
    assert page.progress.value() == 4
    assert page.gallery.cards[anime.id].metadata == "已看至第 4 集"


def test_rating_card_and_font_preference(qtbot, tmp_path, anime):
    item = ArchivedAnime(anime, ArchiveRecord(anime.id, "2026-09-20", "感想正文", rating=8.6))
    page = ArchivePage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    page.set_items([item])
    assert page.gallery.cards[anime.id].score == 8.6
    page.rating.setValue(-0.1)
    with qtbot.waitSignal(page.rating_requested) as signal:
        page.save_rating.click()
    assert signal.args == [anime.id, None]
    settings = QSettings(str(tmp_path / "editor.ini"), QSettings.Format.IniFormat)
    editor = NoteEditor(item, settings=settings)
    qtbot.addWidget(editor)
    editor.font_size.setValue(12)
    assert editor.text.toPlainText() == "感想正文" and not editor.dirty
    second = NoteEditor(item, settings=settings)
    qtbot.addWidget(second)
    assert second.font_size.value() == 12


def test_provider_metadata_and_explicit_history_query(anime, monkeypatch):
    import httpx
    import json
    from anidesk.providers.anilist import AniListScheduleProvider
    monkeypatch.setattr("anidesk.providers.anilist.time.sleep", lambda _: None)
    start = datetime(2026, 7, 1, tzinfo=UTC)
    def request(req):
        body = json.loads(req.content)
        if "query AiringInfo" in body["query"]:
            return httpx.Response(200, json={"data": {"Media": {"status": "RELEASING", "episodes": 12,
                "endDate": {"year": 2026, "month": 9, "day": 27}}}})
        assert body["variables"]["since"] == int(start.timestamp()) - 1
        return httpx.Response(200, json={"data": {"Page": {"pageInfo": {"hasNextPage": False},
            "airingSchedules": [{"episode": 1, "airingAt": int(start.timestamp())}]}}})
    provider = AniListScheduleProvider(httpx.Client(transport=httpx.MockTransport(request)))
    info = provider.get_airing_info(9)
    assert info.total_episodes == 12 and info.end_date == "2026-09-27"
    assert provider.get_schedule(anime.id, 9, since=start)[0].episode == 1


def test_incomplete_schedule_response_is_not_treated_as_empty_history(anime):
    import httpx
    from anidesk.providers.anilist import AniListScheduleProvider
    from anidesk.providers.http import ProviderError
    provider = AniListScheduleProvider(httpx.Client(transport=httpx.MockTransport(
        lambda request: httpx.Response(200, json={"data": {"Page": {}}}))))
    with pytest.raises(ProviderError, match="不完整"):
        provider.get_schedule(anime.id, 9)


def test_controller_backfills_once_and_keeps_history_on_incremental_sync(qtbot, tmp_path, repository, anime):
    from anidesk.ui.main_window import MainWindow
    from anidesk.ui.controller import AppController
    repository.upsert_anime(replace(anime, anilist_id=9))
    repository.follow_anime(anime.id)
    window = MainWindow(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(window)
    controller = AppController(window, repository, window.season_page.covers)
    calls = []
    class Provider:
        def get_airing_info(self, identifier):
            return AiringInfo("FINISHED", 12, "2026-09-27", "2026-09-28T00:00:00Z")
        def get_schedule(self, identifier, external, since=None):
            calls.append(since)
            return [EpisodeSchedule("one", anime.id, 1, "2026-07-01T00:00:00Z")] if since else []
    controller.schedule = Provider()
    current = repository.get_anime(anime.id)
    controller._fetch_schedules(current, 9)
    controller._fetch_schedules(current, 9)
    assert calls[0] is not None and calls[1] is None
    assert repository.get_following()[0].schedules[0].episode == 1
