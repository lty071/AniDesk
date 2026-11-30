from __future__ import annotations

import threading
import time
from datetime import UTC, datetime, timedelta
from pathlib import Path
from types import SimpleNamespace

from PySide6.QtCore import QDate, QPoint, QSettings, Qt
from PySide6.QtWidgets import QLabel, QPushButton, QSpinBox

from anidesk.domain.models import (
    Anime,
    AppSettings,
    ArchiveRecord,
    ArchivedAnime,
    EpisodeSchedule,
    FollowedAnime,
    FollowRecord,
    ReminderItem,
    Season,
)
from anidesk.services.covers import CoverCache
from anidesk.ui.controller import AppController
from anidesk.ui.main_window import MainWindow
from anidesk.ui.overlay import ReminderOverlay
from anidesk.ui.pages import FollowingPage, SeasonPage, SettingsPage


def test_main_window_has_four_pages_and_hides_to_tray(qtbot, tmp_path: Path) -> None:
    window = MainWindow(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(window)
    window.show()
    assert window.stack.count() == 5
    window.close()
    assert not window.isVisible()


def test_season_combo_returns_season_enum(qtbot, tmp_path: Path) -> None:
    window = MainWindow(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(window)
    fall_index = list(Season).index(Season.FALL)
    window.season_page.season.setCurrentIndex(fall_index)

    selected = window.season_page.selected_season()

    assert selected is Season.FALL


def test_season_weekday_is_after_status_and_labels_premiere_estimate(qtbot, tmp_path: Path) -> None:
    page = SeasonPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    page.set_items([Anime("a", None, None, "作品 A", "Anime A", start_date="2026-09-07")])

    assert [page.table.horizontalHeaderItem(column).text() for column in range(page.table.columnCount())] == [
        "作品", "原名", "首播日期", "状态", "每周播出",
    ]
    assert page.table.item(0, 4).text() == "周一（首播推算）"


def test_season_uses_synced_schedule_and_manual_time_from_following(qtbot, tmp_path: Path, monkeypatch, repository) -> None:
    now = datetime(2026, 9, 7, 12, tzinfo=UTC)
    monkeypatch.setattr("anidesk.ui.pages.datetime", SimpleNamespace(now=lambda _tz: now))
    covers = CoverCache(tmp_path / "covers")
    window = MainWindow(covers)
    qtbot.addWidget(window)
    controller = AppController(window, repository, covers)
    anime = Anime("a", None, None, "作品 A", "Anime A", start_date="2026-09-07")
    page = window.season_page
    page.set_items([anime])
    item = FollowedAnime(anime, FollowRecord(anime.id), [
        EpisodeSchedule("2", anime.id, 2, "2026-09-08T13:00:00Z"),
        EpisodeSchedule("3", anime.id, 3, "2026-09-16T13:00:00Z"),
    ])

    controller._set_following_items([item])
    weekday = "一二三四五六日"[datetime(2026, 9, 8, 13, tzinfo=UTC).astimezone().weekday()]
    assert page.table.item(0, 4).text() == f"周{weekday}"
    assert window.following_page.items[anime.id].anime is item.anime
    assert window.following_page.items[anime.id].schedules == item.schedules
    page.table.selectRow(0)

    now = datetime(2026, 9, 9, 12, tzinfo=UTC)
    page._schedule_timer.timeout.emit()
    weekday = "一二三四五六日"[datetime(2026, 9, 16, 13, tzinfo=UTC).astimezone().weekday()]
    assert page.table.item(0, 4).text() == f"周{weekday}"
    assert page.table.selectionModel().selectedRows()[0].row() == 0

    item.follow.manual_air_at = "2026-09-17T13:00:00Z"
    controller._set_following_items([item])
    weekday = "一二三四五六日"[datetime(2026, 9, 17, 13, tzinfo=UTC).astimezone().weekday()]
    assert page.table.item(0, 4).text() == f"周{weekday}"

    controller._set_following_items([])
    assert page.table.item(0, 4).text() == "周一（首播推算）"


def test_following_advances_to_next_future_episode_and_retains_selection(qtbot, tmp_path: Path, monkeypatch) -> None:
    now = datetime(2026, 9, 7, 12, tzinfo=UTC)
    monkeypatch.setattr("anidesk.ui.pages.datetime", SimpleNamespace(now=lambda _tz: now))
    page = FollowingPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    anime = Anime("a", None, None, "作品 A", "Anime A")
    item = FollowedAnime(anime, FollowRecord(anime.id), [
        EpisodeSchedule("3", anime.id, 3, "2026-09-14T13:00:00Z"),
        EpisodeSchedule("bad", anime.id, 4, "invalid"),
        EpisodeSchedule("1", anime.id, 1, "2026-08-31T13:00:00Z"),
        EpisodeSchedule("2", anime.id, 2, "2026-09-07T13:00:00Z"),
    ])
    page.set_items([item])
    page.table.selectRow(0)

    assert page.table.item(0, 1).text() == (
        "第 2 集 · " + datetime(2026, 9, 7, 13, tzinfo=UTC).astimezone().strftime("%Y-%m-%d %H:%M")
    )
    weekday = "一二三四五六日"[datetime(2026, 9, 7, 13, tzinfo=UTC).astimezone().weekday()]
    assert page.table.item(0, 2).text() == f"周{weekday}"
    assert page._schedule_timer.isActive()
    assert page._schedule_timer.interval() == 60_000

    now = datetime(2026, 9, 7, 13, 0, 1, tzinfo=UTC)
    page._schedule_timer.timeout.emit()

    assert page.table.item(0, 1).text().startswith("第 3 集 · ")
    assert page._selected() is item

    now = datetime(2026, 9, 15, tzinfo=UTC)
    page._schedule_timer.timeout.emit()
    assert page.table.item(0, 1).text() == "暂无后续日程"
    assert page._selected() is item


def test_following_refresh_preserves_selected_identity_and_does_not_select_unrequested_row(qtbot, tmp_path: Path) -> None:
    page = FollowingPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    first = FollowedAnime(Anime("a", None, None, "作品 A", "Anime A"), FollowRecord("a"))
    second = FollowedAnime(Anime("b", None, None, "作品 B", "Anime B"), FollowRecord("b"))
    page.set_items([first, second])
    page._schedule_timer.timeout.emit()
    assert page._selected() is None
    page.table.selectRow(1)

    page.set_items([second, first])
    assert page._selected() is second

    page.set_items([first])
    assert page._selected() is None
    page._schedule_timer.timeout.emit()
    assert page._selected() is None
    page.set_items([])
    page._schedule_timer.timeout.emit()
    assert page._selected() is None


def test_following_keeps_manual_time_and_removes_per_anime_reminder_settings(qtbot, tmp_path: Path, monkeypatch) -> None:
    page = FollowingPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    anime = Anime("a", None, None, "作品 A", "Anime A")
    page.set_items([FollowedAnime(anime, FollowRecord(anime.id))])
    buttons = {button.text(): button for button in page.findChildren(QPushButton)}
    assert "提醒设置" not in buttons
    assert page.table.horizontalHeaderItem(2).text() == "每周播出"

    def get_time(*args, **kwargs):
        return "2026-09-08T12:00:00Z", True

    monkeypatch.setattr("anidesk.ui.pages.QInputDialog.getText", get_time)
    page.table.selectRow(0)
    with qtbot.waitSignal(page.follow_changed) as emitted:
        buttons["手动时间"].click()
    assert emitted.args == [anime.id, {"manual_air_at": "2026-09-08T12:00:00Z", "last_reminded_schedule_id": None}]

    page.table.clearSelection()
    with qtbot.assertNotEmitted(page.follow_changed):
        buttons["手动时间"].click()


def test_settings_remove_lead_time_and_preserve_notification_controls(qtbot) -> None:
    page = SettingsPage()
    qtbot.addWidget(page)
    page.set_values(AppSettings(
        reminder_minutes=45,
        notifications_enabled=False,
        floating_window_enabled=True,
        refresh_hours=12,
    ), autostart=True)

    assert page.findChildren(QSpinBox) == [page.refresh]
    assert all("提前" not in label.text() for label in page.findChildren(QLabel))
    page.notifications.setChecked(True)
    page.floating.setChecked(False)
    with qtbot.waitSignal(page.save_requested) as emitted:
        page._save()

    settings, autostart = emitted.args
    assert settings.reminder_minutes == 0
    assert settings.notifications_enabled
    assert not settings.floating_window_enabled
    assert settings.refresh_hours == 12
    assert autostart


def test_overlay_keeps_updates_and_uses_reliable_edge_auto_hide(qtbot, tmp_path: Path) -> None:
    settings = QSettings(str(tmp_path / "overlay.ini"), QSettings.Format.IniFormat)
    overlay = ReminderOverlay(settings)
    qtbot.addWidget(overlay)
    now = datetime.now(UTC)
    yesterday = (now - timedelta(days=1)).isoformat().replace("+00:00", "Z")
    today = now.isoformat().replace("+00:00", "Z")
    first = ReminderItem("1", "a", "作品 A", "", 1, yesterday, None, [], True)
    second = ReminderItem("2", "b", "作品 B", "", 2, today, None, [], False)
    overlay.show_items([first, second])
    assert overlay.current is second
    # Today is shown first; headers must not act as selectable reminders.
    assert not overlay.update_list.item(0).flags() & Qt.ItemFlag.ItemIsSelectable
    overlay.update_list.setCurrentRow(3)
    assert overlay.current is first
    assert len(overlay.items) == 2
    assert not overlay.isVisible()
    assert overlay.edge_hot_zone.isValid()
    assert overlay.edge_hot_zone.width() == overlay.HOT_ZONE_WIDTH
    assert overlay._hover_timer.isActive()
    assert overlay._hover_timer.interval() == overlay.HOVER_POLL_MS
    assert overlay.collapsed

    pinned_screen = overlay.pinned_screen_name
    overlay._check_edge_hover(overlay.edge_hot_zone.center())
    assert not overlay.collapsed
    assert overlay.isVisible()
    expanded_position = overlay.pos()

    drag_start = expanded_position + QPoint(30, 15)
    overlay._start_drag(drag_start)
    overlay._drag_to(drag_start + QPoint(-80, 35))
    assert overlay.pos() == expanded_position + QPoint(-80, 35)
    overlay._finish_drag(drag_start + QPoint(-80, 35))
    assert overlay.pinned_screen_name == pinned_screen
    assert settings.value("overlay/screen") == pinned_screen

    overlay._collapse(animate=False)
    assert overlay.collapsed
    assert not overlay.isVisible()
    assert overlay.edge_hot_zone.isValid()
    assert overlay.current is first
    assert overlay._animation.duration() == overlay.ANIMATION_MS

    overlay.set_enabled(False)
    assert not overlay._hover_timer.isActive()
    overlay._check_edge_hover(overlay.edge_hot_zone.center())
    assert not overlay.isVisible()


def test_archive_long_note_opens_full_page_and_survives_collection_refresh(qtbot, tmp_path: Path) -> None:
    window = MainWindow(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(window)
    anime = Anime("anime:1", None, None, "作品 A", "作品 A")
    archived = ArchivedAnime(anime, ArchiveRecord(anime.id, "2026-08-15", "旧感想"))
    page = window.archive_page
    page.set_items([archived])

    assert page.editor_anime_id == anime.id
    page._open_note(anime.id)
    writer = page.writer
    assert writer.text.toPlainText() == "旧感想"
    writer.finished_date.setDate(QDate(2026, 8, 16))
    long_note = ("这是一段完整的长篇感想。\n\n" * 1200) + "最后一句。"
    writer.text.setPlainText(long_note)
    page.set_items([archived])
    assert writer.text.toPlainText() == long_note
    writer.toggle_fullscreen()
    assert writer.isFullScreen()
    writer.toggle_fullscreen()
    assert not writer.isFullScreen()

    with qtbot.waitSignal(page.edit_requested) as emitted:
        writer.save_button.click()

    assert emitted.args == [anime.id, "2026-08-16", long_note]
    # Typing during a save must remain dirty when the older snapshot completes.
    writer.text.insertPlainText("保存期间的新内容")
    changed = writer.text.toPlainText()
    page.save_result(anime.id, "2026-08-16", long_note, True)
    assert writer.dirty and writer.text.toPlainText() == changed
    writer.save()
    page.save_result(anime.id, "2026-08-16", changed, False)
    assert writer.dirty and writer.text.toPlainText() == changed
    assert writer.save_button.isEnabled()
    writer.save()
    page.save_result(anime.id, "2026-08-16", changed, True)
    assert not writer.dirty
    writer.close()


def test_cover_loader_downloads_every_item_in_progressive_bounded_batches(qtbot, repository) -> None:
    class FakeCoverCache:
        def __init__(self) -> None:
            self.downloaded: set[str] = set()
            self.active = 0
            self.max_active = 0
            self.lock = threading.Lock()

        def cached(self, _url: str):
            return None

        def get(self, url: str):
            with self.lock:
                self.active += 1
                self.max_active = max(self.max_active, self.active)
            time.sleep(0.002)
            with self.lock:
                self.downloaded.add(url)
                self.active -= 1
            return Path(url.rsplit("/", 1)[-1])

    covers = FakeCoverCache()
    window = MainWindow(covers)  # type: ignore[arg-type]
    qtbot.addWidget(window)
    controller = AppController(window, repository, covers)  # type: ignore[arg-type]
    items = [
        Anime(f"anime:{index}", None, None, f"作品 {index}", f"Anime {index}", cover_url=f"https://example.test/{index}.jpg")
        for index in range(85)
    ]
    updated: list[str] = []

    controller._cache_covers(items, updated.extend)
    qtbot.waitUntil(lambda: len(updated) == len(items), timeout=5000)

    assert len(covers.downloaded) == 85
    assert set(updated) == {item.id for item in items}
    assert 1 < covers.max_active <= 4


def test_reminders_do_not_query_database_before_initialization(qtbot, tmp_path: Path) -> None:
    class UninitializedRepository:
        def get_following(self):
            raise AssertionError("database was queried during initialization")

    window = MainWindow(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(window)
    controller = AppController(window, UninitializedRepository(), CoverCache(tmp_path / "other-covers"))  # type: ignore[arg-type]

    controller.check_reminders()

    assert not controller._initialized
