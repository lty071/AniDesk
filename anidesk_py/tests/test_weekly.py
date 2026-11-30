from dataclasses import replace
from datetime import UTC, date, datetime, timedelta, timezone
from pathlib import Path
from types import SimpleNamespace

import pytest
from PySide6.QtCore import Qt
from PySide6.QtGui import QColor, QImage
from PySide6.QtWidgets import QPushButton

from anidesk.domain.models import Anime, EpisodeSchedule, FollowedAnime, FollowRecord, PlaybackLink
from anidesk.services.appearance import Appearance, AppearanceStore, SIDEBAR_IMAGES
from anidesk.services.covers import CoverCache
from anidesk.services.weekly import calendar_entries, week_start
from anidesk.ui.main_window import MainWindow
from anidesk.ui.pages import FollowingPage
from anidesk.ui.theme import ThemeManager


def followed(anime_id="a", times=()):
    return FollowedAnime(Anime(anime_id, None, None, "作品 " + anime_id, "", start_date="2026-07-06"),
                         FollowRecord(anime_id), [EpisodeSchedule(str(i), anime_id, i + 1, instant)
                                                 for i, instant in enumerate(times)])


def test_week_boundaries_local_timezone_and_multiple_episodes():
    item = followed(times=("2026-09-06T16:00:00Z", "2026-09-13T15:59:00Z", "2026-09-13T16:00:00Z"))
    local = timezone(timedelta(hours=8))
    events = calendar_entries([item], date(2026, 9, 7), local)
    assert [entry.episode for entry in events] == [1, 2]
    assert events[0].air_at.date() == date(2026, 9, 7)
    assert events[-1].air_at.date() == date(2026, 9, 13)
    assert week_start(date(2027, 1, 1)) == date(2026, 12, 28)


def test_duplicates_and_bad_dates_do_not_create_false_events():
    item = followed(times=("invalid", "2026-09-07T12:00:00Z"))
    item.schedules.append(EpisodeSchedule("duplicate", "a", 2, "2026-09-07T12:00:00+00:00"))
    assert len(calendar_entries([item], date(2026, 9, 7), UTC)) == 1
    assert calendar_entries([followed("missing")], date(2026, 9, 7), UTC) == []


def test_manual_override_is_one_event_and_never_invents_episode_number():
    item = followed(times=("2026-09-07T12:00:00Z", "2026-09-08T12:00:00Z"))
    item.follow.manual_air_at = "2026-09-09T15:00:00Z"
    events = calendar_entries([item], date(2026, 9, 7), UTC)
    assert len(events) == 1 and events[0].manual and events[0].episode == 0
    assert events[0].air_at.day == 9
    item.follow.manual_air_at = "invalid"
    assert calendar_entries([item], date(2026, 9, 7), UTC) == []


def test_calendar_selection_opens_selected_address_and_survives_refresh(qtbot, tmp_path):
    page = FollowingPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    page._tracking_current_week = False
    page.week_start = date(2026, 9, 7)
    item = followed(times=("2026-09-07T12:00:00Z", "2026-09-09T12:00:00Z"))
    item.links = [PlaybackLink("first", "a", "默认", "https://example.test/one", is_default=True),
                  PlaybackLink("second", "a", "备用", "https://example.test/two")]
    page.set_items([item])
    entry = page.board.entries[-1]
    page.board.cards[entry.key].click()
    assert page._selected() is item
    assert page._entry.episode == 2
    assert "第 2 集" in page.detail_time.text()
    page.links_combo.setCurrentIndex(page.links_combo.findData("second"))
    with qtbot.waitSignal(page.open_requested) as result:
        page.open_button.click()
    assert result.args == ["https://example.test/two"]
    page.set_items([followed("b"), item])
    assert page._selected() is item and page._entry.key == entry.key
    page._schedule_timer.timeout.emit()
    assert page.board.cards[entry.key].isChecked()
    page.set_items([])
    assert page._selected() is None and not page.open_button.isEnabled()


def test_unscheduled_items_remain_manageable_in_full_list(qtbot, tmp_path):
    page = FollowingPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    page.set_items([followed()])
    assert not page.board.entries
    page.list_button.click()
    assert page.views.currentWidget() is page.table
    page.table.selectRow(0)
    assert page._selected().anime.id == "a"
    assert all(button.isEnabled() for button in page.action_buttons)
    assert not page.open_button.isEnabled()


def test_calendar_advances_current_week_but_retains_explicit_browsing(qtbot, tmp_path, monkeypatch):
    now = datetime(2026, 9, 7, 12, tzinfo=UTC)
    monkeypatch.setattr("anidesk.ui.pages.datetime", SimpleNamespace(now=lambda *args: now))
    page = FollowingPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    page._current_week()
    assert page.week_start == week_start(now.astimezone().date())
    now += timedelta(days=7)
    page._schedule_timer.timeout.emit()
    assert page.week_start == week_start(now.astimezone().date())
    page._move_week(-2)
    chosen = page.week_start
    now += timedelta(days=7)
    page._schedule_timer.timeout.emit()
    assert page.week_start == chosen


def test_sidebar_controls_only_in_settings_and_images_are_bundled(qtbot, qapp, tmp_path):
    previous = qapp.styleSheet(), qapp.palette(), qapp.property("anideskColors")
    theme = ThemeManager(qapp, AppearanceStore(tmp_path / "data"))
    window = MainWindow(CoverCache(tmp_path / "covers"), theme)
    qtbot.addWidget(window)
    try:
        assert all(not theme.sidebar_image(replace(theme.current, sidebar_builtin=key)).isNull() for key in SIDEBAR_IMAGES)
        assert [button.text() for button in window.sidebar.findChildren(QPushButton)] == ["本季番剧", "我的追更", "补番列表", "已看仓库", "设置"]
        panel = window.settings_page.appearance_panel
        assert panel.sections.tabText(1) == "侧栏图片"
        panel.sidebar_settings.buttons["stars"].click()
        assert theme.current.sidebar_builtin == "stars" and not theme.store.path.exists()
        panel._revert()
        assert theme.current.sidebar_builtin == "sea"
        original = tmp_path / "自己的图.png"
        picture = QImage(200, 600, QImage.Format.Format_RGB32)
        picture.fill(QColor("#8cccee"))
        picture.save(str(original))
        relative = theme.import_sidebar(original)
        original.unlink()
        panel.sidebar_settings.zoom.setValue(145)
        panel._apply()
        saved = AppearanceStore(theme.store.directory).load()
        assert saved.sidebar_custom == relative and saved.sidebar_source == "custom"
        assert saved.sidebar_zoom == 145
        restarted = ThemeManager(qapp, AppearanceStore(theme.store.directory))
        assert not restarted.sidebar_image().isNull()
        assert restarted.current.background == ""
        restarted.deleteLater()
    finally:
        window.allow_close = True
        window.close()
        qapp.setStyleSheet(previous[0])
        qapp.setPalette(previous[1])
        qapp.setProperty("anideskColors", previous[2])
        theme.deleteLater()


def test_sidebar_settings_reject_malformed_values():
    actual = Appearance.from_dict({"sidebar_source": [], "sidebar_builtin": "../escape", "sidebar_position": None,
                                   "sidebar_zoom": 9999, "sidebar_fade": "false"})
    assert actual.sidebar_source == "builtin" and actual.sidebar_builtin == "sea"
    assert actual.sidebar_position == "bottom" and actual.sidebar_zoom == 180 and actual.sidebar_fade


def test_missing_custom_sidebar_falls_back_without_losing_saved_path(qapp, tmp_path):
    store = AppearanceStore(tmp_path)
    store.save(Appearance(sidebar_source="custom", sidebar_custom="themes/backgrounds/missing.png"))
    theme = ThemeManager(qapp, store)
    assert theme.store.warning
    assert not theme.sidebar_image().isNull()
    assert theme.current.sidebar_custom == "themes/backgrounds/missing.png"
    theme.deleteLater()


def test_offline_diagnostics_validate_weekly_and_sidebar_resources(qapp, tmp_path, monkeypatch):
    import json
    from anidesk import diagnostics
    monkeypatch.setattr(diagnostics, "app_data_dir", lambda: tmp_path)
    assert diagnostics.run_self_test() == 0
    result = json.loads((tmp_path / "self-test.json").read_text(encoding="utf-8"))
    assert result["success"] and result["weekly_calendar"]
    assert result["sidebar_images"] == list(SIDEBAR_IMAGES)
