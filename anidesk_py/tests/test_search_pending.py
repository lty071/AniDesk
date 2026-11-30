from dataclasses import replace
from datetime import UTC, date, datetime

from anidesk.domain.models import Anime, EpisodeSchedule, FollowedAnime, FollowRecord, PlaybackLink
from anidesk.services.covers import CoverCache
from anidesk.services.fallback import FallbackSchedules
from anidesk.services.reminder import daily_updates, due_reminders
from anidesk.domain.models import AppSettings
from anidesk.services.weekly import display_entries
from anidesk.ui.pages import SeasonPage, FollowingPage


def test_search_is_local_matches_titles_and_requires_follow_action(qtbot, tmp_path):
    page = SeasonPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    items = [Anime("a", 1, None, "夏日故事", "Summer Story"), Anime("b", 2, None, "星空物语", "Stars")]
    page.set_items(items)
    with qtbot.assertNotEmitted(page.follow_requested), qtbot.assertNotEmitted(page.refresh_requested):
        page.search.setText("  SUMMER  ")
    assert page.table.rowCount() == 1
    assert set(page.gallery.cards) == {"a"}
    assert len(page.items) == 2
    with qtbot.waitSignal(page.follow_requested) as signal:
        page.detail_follow.click()
    assert signal.args == ["a"]
    page.set_following([FollowedAnime(items[0], FollowRecord("a"))])
    assert not page.detail_follow.isEnabled()
    assert page.gallery.cards["a"].action == "已追更"
    page.search.setText("星空")
    assert set(page.gallery.cards) == {"b"}
    page.search.setText("不存在")
    assert page.table.rowCount() == 0 and not page.gallery.cards
    assert "未找到" in page.search_count.text()
    assert not page.follow_button.isEnabled()
    page.search.clear()
    assert page.table.rowCount() == 2


def test_quarter_switch_clears_search_and_old_results(qtbot, tmp_path):
    page = SeasonPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    page.set_items([Anime("old", 1, None, "旧季度", "Old")])
    page.search.setText("旧")
    with qtbot.waitSignal(page.refresh_requested):
        page.year.setValue(page.year.value() - 1)
    assert not page.search.text() and not page.items and not page.gallery.cards
    page.set_items([Anime("new", 2, None, "新季度", "New")])
    page.search.setText("旧")
    assert page.table.rowCount() == 0


def test_search_reuses_posters_and_icons_when_deleting_keyword(qtbot, tmp_path, monkeypatch):
    page = SeasonPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    page.set_items([Anime(str(i), i, None, f"测试番剧{i}", f"Title {i}") for i in range(300)])
    posters = dict(page.gallery.cards)

    def unexpected(*args, **kwargs):
        raise AssertionError("Typing must not recreate poster images or table icons")

    monkeypatch.setattr("anidesk.ui.gallery.anime_pixmap", unexpected)
    monkeypatch.setattr("anidesk.ui.pages.id_item", unexpected)
    monkeypatch.setattr("anidesk.ui.pages.anime_icon", unexpected)
    for query in ("测试番剧299", "测", "", "不存在", "测", ""):
        page.search.setText(query)
        assert all(card is posters[key] for key, card in page.gallery.cards.items())
    assert len(page.gallery.cards) == 300
    assert page.table.rowCount() == 300
    # Reusing widgets must not reconnect their signals on every filter pass.
    emitted = []
    page.follow_requested.connect(emitted.append)
    page.gallery.cards["299"].action_requested.emit("299")
    assert emitted == ["299"]


def test_bangumi_weekday_cards_have_no_time_and_real_schedule_replaces_them(qtbot, tmp_path):
    fallback = FallbackSchedules(tmp_path / "cache")
    fallback.cache["Bangumi"] = {"updated": "2026-09-09T00:00:00Z", "data": [
        {"weekday": {"id": 3}, "items": [{"id": 1}]}]}
    item = FollowedAnime(Anime("a", 1, None, "星期三作品", ""), FollowRecord("a"),
                         links=[PlaybackLink("link", "a", "播放", "https://example.test")])
    item = fallback.decorate([item], datetime(2026, 9, 9, tzinfo=UTC))[0]
    assert item.broadcast_weekday == 3 and not item.schedules
    entries = display_entries([item], date(2026, 9, 7), UTC)
    assert len(entries) == 1 and entries[0].air_at is None
    assert entries[0].day == date(2026, 9, 9) and entries[0].episode == 0
    assert display_entries([item], date(2026, 9, 14), UTC)[0].day == date(2026, 9, 16)
    assert not daily_updates([item]) and not due_reminders([item], AppSettings())
    page = FollowingPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    page._tracking_current_week = False
    page.week_start = date(2026, 9, 7)
    page.set_items([item])
    page.resize(1200, 750)
    page.show()
    qtbot.wait(10)
    card = page.board.cards[entries[0].key]
    assert "时间待定" in card.toolTip()
    card.click()
    assert "时间待定" in page.detail_time.text()
    assert page._selected().anime.id == "a"
    with qtbot.waitSignal(page.open_requested) as signal:
        page.open_button.click()
    assert signal.args == ["https://example.test"]
    item = replace(item, schedules=[EpisodeSchedule("real", "a", 3, "2026-09-09T12:00:00Z")])
    page.set_items([item])
    assert len(page.board.entries) == 1 and page.board.entries[0].air_at is not None
    assert entries[0].key not in page.board.cards
    page.resize(1200, 750)
    page.show()
    qtbot.wait(10)


def test_pending_respects_manual_override_and_invalid_weekday():
    item = FollowedAnime(Anime("a", 1, None, "A", ""), FollowRecord("a"), broadcast_weekday=3)
    item.follow.manual_air_at = "2026-09-10T12:00:00Z"
    entries = display_entries([item], date(2026, 9, 7), UTC)
    assert len(entries) == 1 and entries[0].manual
    item.follow.manual_air_at = None
    item.broadcast_weekday = None
    assert not display_entries([item], date(2026, 9, 7), UTC)


def test_late_previous_quarter_response_is_ignored(qtbot, tmp_path, repository):
    from anidesk.ui.controller import AppController
    from anidesk.ui.main_window import MainWindow
    covers = CoverCache(tmp_path / "covers")
    window = MainWindow(covers)
    qtbot.addWidget(window)
    controller = AppController(window, repository, covers)
    queued = []

    class Queue:
        def submit(self, function, **callbacks):
            queued.append(callbacks)

    controller.runner = Queue()
    controller._cache_covers = lambda *args: None
    page = window.season_page
    controller.refresh_season(page.year.value(), page.selected_season())
    page.year.setValue(page.year.value() - 1)
    queued[1]["on_result"](([Anime("new", 2, None, "新季度", "")], None))
    queued[0]["on_result"](([Anime("old", 1, None, "旧季度", "")], None))
    assert set(page.items) == {"new"}
