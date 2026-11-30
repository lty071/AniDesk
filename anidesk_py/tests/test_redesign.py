from __future__ import annotations

from PySide6.QtCore import QPoint, Qt
from PySide6.QtWidgets import QMessageBox

from anidesk.domain.models import Anime, ArchiveRecord, ArchivedAnime, FollowRecord, FollowedAnime
from anidesk.services.covers import CoverCache
from anidesk.ui.controller import AppController
from anidesk.ui.main_window import MainWindow
from anidesk.ui.note_editor import NoteEditor
from anidesk.ui.pages import SeasonPage


def test_poster_action_follows_the_clicked_work_and_reflects_follow_status(qtbot, tmp_path):
    page = SeasonPage(CoverCache(tmp_path / "covers"))
    qtbot.addWidget(page)
    items = [Anime("a", None, None, "作品 A", ""), Anime("b", None, None, "作品 B", "")]
    page.set_items(items)
    page.resize(1100, 800)
    page.show()
    tile = page.gallery.cards["b"]
    with qtbot.waitSignal(page.follow_requested) as emitted:
        qtbot.mouseClick(tile, Qt.MouseButton.LeftButton, pos=QPoint(80, 325))
    assert emitted.args == ["b"]
    page.set_following([FollowedAnime(items[1], FollowRecord("b"))])
    assert not page.detail_follow.isEnabled()
    with qtbot.assertNotEmitted(page.follow_requested):
        qtbot.mouseClick(tile, Qt.MouseButton.LeftButton, pos=QPoint(80, 325))


def test_review_close_waits_for_save_and_keeps_failed_text(qtbot, monkeypatch):
    item = ArchivedAnime(Anime("a", None, None, "作品 A", ""), ArchiveRecord("a", "2026-09-08", "旧稿"))
    writer = NoteEditor(item)
    qtbot.addWidget(writer)
    writer.show()
    writer.text.setPlainText("不能丢失的长篇正文" * 2000)
    monkeypatch.setattr(QMessageBox, "question", lambda *args: QMessageBox.StandardButton.Cancel)
    assert not writer.close()
    assert writer.isVisible() and writer.dirty
    monkeypatch.setattr(QMessageBox, "question", lambda *args: QMessageBox.StandardButton.Save)
    assert not writer.close()
    assert writer.pending and writer.isVisible()
    writer.failed()
    assert writer.isVisible() and writer.dirty and writer.save_button.isEnabled()
    assert not writer.close()
    closed = []
    writer.after_save_close = lambda: closed.append(True)
    writer.saved(*writer.pending)
    assert not writer.isVisible()
    qtbot.waitUntil(lambda: closed == [True])


def test_review_save_reaches_database_and_does_not_overwrite_on_refresh(qtbot, repository, anime, tmp_path):
    repository.upsert_anime(anime)
    repository.archive_anime(ArchiveRecord(anime.id, "2026-09-08", "旧稿"))
    covers = CoverCache(tmp_path / "covers")
    window = MainWindow(covers)
    qtbot.addWidget(window)
    controller = AppController(window, repository, covers)
    page = window.archive_page
    page.set_items(repository.get_archive())
    page._open_note(anime.id)
    writer = page.writer
    text = ("第一段。\n\n第二段 🌊\n" * 1000) + "末尾保留"
    writer.text.setPlainText(text)
    writer.save()
    qtbot.waitUntil(lambda: writer.pending is None and not writer.dirty, timeout=5000)
    assert repository.get_archive()[0].archive.note == text
    page.set_items(repository.get_archive())
    assert writer.text.toPlainText() == text
    writer.close()


def test_readding_search_result_keeps_existing_long_review(qtbot, repository, anime, tmp_path):
    repository.upsert_anime(anime)
    note = "保留已有长篇记录。" * 1500
    repository.archive_anime(ArchiveRecord(anime.id, "2026-08-01", note))
    covers = CoverCache(tmp_path / "covers")
    window = MainWindow(covers)
    qtbot.addWidget(window)
    controller = AppController(window, repository, covers)
    controller.search_results = {anime.id: anime}
    controller.add_search_result(anime.id)
    qtbot.waitUntil(lambda: anime.id in window.archive_page.items, timeout=5000)
    saved = repository.get_archive()[0].archive
    assert saved.note == note and saved.finished_at == "2026-08-01"
