from dataclasses import replace
from datetime import UTC, date, datetime, timedelta

import httpx
from PySide6.QtCore import QSettings, Qt
from PySide6.QtGui import QTextCursor

from anidesk.domain.models import ArchivedAnime, ArchiveRecord, BackupKind, FollowedAnime, FollowRecord, PlaybackLink
from anidesk.services.bangumi_bounds import fetch_bound
from anidesk.services.fallback import FallbackSchedules
from anidesk.services.weekly import display_entries
from anidesk.services.backup import BackupService
from anidesk.services.covers import CoverCache
from anidesk.storage import SqliteRepository
from anidesk.ui.note_editor import NoteEditor
from anidesk.ui.main_window import MainWindow
from anidesk.ui.controller import AppController

NOW = datetime(2026, 9, 20, tzinfo=UTC)


def client_for(subject, episodes, calls=None):
    def respond(request):
        if calls is not None:
            calls.append(request.url)
        if request.url.path == '/v0/subjects/1':
            payload = subject
        elif request.url.path == '/v0/episodes':
            assert request.url.params['type'] == '0'
            payload = {'data': episodes, 'total': len(episodes)}
        elif request.url.path == '/calendar':
            payload = [{'weekday': {'id': 7}, 'items': [{'id': 1}]}]
        else:
            payload = {'items': []}
        return httpx.Response(200, json=payload)
    return httpx.Client(transport=httpx.MockTransport(respond))


def test_unmatched_weekday_stops_after_bangumi_final_and_cache_survives_restart(tmp_path, anime):
    calls = []
    client = client_for({'eps': 12, 'platform': 'TV', 'date': '2026-07-05'},
                        [{'type': 0, 'sort': 12, 'airdate': '2026-09-27'}], calls)
    fallback = FallbackSchedules(tmp_path, client)
    item = FollowedAnime(anime, FollowRecord(anime.id))
    fallback.refresh(now=NOW, items=[item])
    assert len(calls) == 4
    fallback.refresh(now=NOW + timedelta(hours=1), items=[item])
    assert len(calls) == 4
    fallback = FallbackSchedules(tmp_path, client)
    decorated = fallback.decorate([item], NOW)
    assert len(display_entries(decorated, date(2026, 9, 21), UTC)) == 1
    assert display_entries(decorated, date(2026, 9, 28), UTC) == []
    assert display_entries(decorated, date(2026, 6, 1), UTC) == []
    client.close()


def test_bangumi_declared_total_is_not_database_row_count_and_delays_shift_estimate():
    unknown = client_for({'eps': 0, 'total_episodes': 10}, [])
    assert fetch_bound(unknown, 1)['end'] == ''
    known = client_for({'eps': 12, 'total_episodes': 14, 'platform': 'TV', 'date': '2026-07-01'},
                       [{'type': 0, 'sort': 10, 'airdate': '2026-09-20'},
                        {'type': 1, 'sort': 12, 'airdate': '2026-09-21'}])
    bound = fetch_bound(known, 1)
    assert bound['end'] == '2026-10-04' and bound['note'].startswith('预计')


def test_bangumi_data_end_also_stops_pending_weekday(tmp_path, anime):
    fallback = FallbackSchedules(tmp_path)
    fallback.cache['bangumi-data'] = {'updated': NOW.isoformat(), 'data': {'items': [
        {'sites': [{'site': 'bangumi', 'id': '1'}], 'end': '2026-09-27T12:00:00Z'}]}}
    fallback.cache['Bangumi'] = {'updated': NOW.isoformat(), 'data': [
        {'weekday': {'id': 7}, 'items': [{'id': 1}]}]}
    item = FollowedAnime(anime, FollowRecord(anime.id))
    assert display_entries(fallback.decorate([item], NOW), date(2026, 9, 28), UTC) == []


def test_failed_bound_refresh_preserves_valid_end(tmp_path, anime):
    fallback = FallbackSchedules(tmp_path, httpx.Client(transport=httpx.MockTransport(
        lambda req: httpx.Response(503))))
    fallback.bounds['1'] = {'updated': NOW.isoformat(), 'end': '2026-09-27', 'note': 'Bangumi 末集日期'}
    fallback.refresh(now=NOW + timedelta(days=2), items=[FollowedAnime(anime, FollowRecord(anime.id))])
    assert fallback.bounds['1']['end'] == '2026-09-27'


def test_missing_completion_data_does_not_repeat_stale_calendar_forever(tmp_path, anime):
    fallback = FallbackSchedules(tmp_path)
    fallback.cache['Bangumi'] = {'updated': NOW.isoformat(), 'data': [
        {'weekday': {'id': 7}, 'items': [{'id': 1}]}]}
    item = FollowedAnime(replace(anime, start_date=''), FollowRecord(anime.id))
    decorated = fallback.decorate([item], NOW)
    assert display_entries(decorated, date(2026, 9, 21), UTC)
    assert not display_entries(decorated, date(2026, 11, 2), UTC)


def test_bangumi_final_on_second_page():
    offsets = []
    def respond(request):
        if request.url.path.endswith('/subjects/1'):
            return httpx.Response(200, json={'eps': 101, 'platform': 'TV', 'date': '2025-01-01'})
        offset = int(request.url.params['offset'])
        offsets.append(offset)
        rows = [{'type': 0, 'sort': n, 'airdate': ''} for n in range(1, 101)] if offset == 0 else [
            {'type': 0, 'sort': 101, 'airdate': '2026-12-01'}]
        return httpx.Response(200, json={'data': rows, 'total': 101})
    assert fetch_bound(httpx.Client(transport=httpx.MockTransport(respond)), 1)['end'] == '2026-12-01'
    assert offsets == [0, 100]


def test_backlog_links_persist_backup_and_controller_management(qtbot, tmp_path, repository, anime):
    repository.upsert_anime(anime)
    repository.add_backlog(anime.id)
    window = MainWindow(CoverCache(tmp_path / 'covers'))
    qtbot.addWidget(window)
    controller = AppController(window, repository, window.season_page.covers)
    class Immediate:
        def submit(self, work, **callbacks):
            callbacks.get('on_result', lambda value: None)(work())
    controller.runner = Immediate()
    controller._cache_covers = lambda *args: None
    controller.save_link(anime.id, '站点一', 'https://example.test/one', True)
    controller.save_link(anime.id, '站点二', 'https://example.test/two', False)
    controller.save_link(anime.id, '改名', 'https://example.test/two', False)
    links = repository.get_backlog()[0].links
    assert len(links) == 2 and window.backlog_page.open_button.isEnabled()
    controller.set_default_link(links[1])
    assert window.backlog_page.link_caption.text() == '改名'
    controller.move_link(links[1].id, -1)
    assert repository.get_backlog()[0].links[0].name == '改名'
    backup = BackupService(repository, snapshots=tmp_path / 'snapshots')
    data = backup.create(BackupKind.BACKLOG)
    target = SqliteRepository(tmp_path / 'restored.db')
    target.initialize()
    BackupService(target, snapshots=tmp_path / 'restore-snapshots').import_bytes(data)
    assert len(target.get_backlog()[0].links) == 2
    controller.delete_link(links[1].id)
    assert len(repository.get_backlog()[0].links) == 1
    repository.archive_backlog(anime.id, '2026-09-20')
    window.archive_page.set_items(repository.get_archive())
    assert not hasattr(window.archive_page, 'open_button')
    assert repository.get_archive()[0].links  # Hide controls; don't erase user data.


def test_editor_tab_find_replace_undo_and_plain_text(qtbot, tmp_path, anime):
    editor = NoteEditor(ArchivedAnime(anime, ArchiveRecord(anime.id, '2026-09-20', '第一段\n第二段')),
                        settings=QSettings(str(tmp_path / 'note.ini'), QSettings.Format.IniFormat))
    qtbot.addWidget(editor)
    qtbot.keyClick(editor.text, Qt.Key.Key_Tab)
    assert editor.text.toPlainText().startswith('\u3000\u3000第一段')
    editor.text.undo()
    assert editor.text.toPlainText() == '第一段\n第二段'
    editor.text.selectAll()
    qtbot.keyClick(editor.text, Qt.Key.Key_Tab)
    assert editor.text.toPlainText() == '\u3000\u3000第一段\n\u3000\u3000第二段'
    editor.text.selectAll()
    qtbot.keyClick(editor.text, Qt.Key.Key_Backtab)
    assert editor.text.toPlainText() == '第一段\n第二段'
    editor.text.undo()
    assert editor.text.toPlainText() == '\u3000\u3000第一段\n\u3000\u3000第二段'
    editor.text.undo()
    assert editor.text.toPlainText() == '第一段\n第二段'
    editor.find_input.setText('段')
    editor.replace_input.setText('段落')
    editor.replace_all()
    assert editor.text.toPlainText() == '第一段落\n第二段落'
    editor.text.undo()
    assert editor.text.toPlainText() == '第一段\n第二段'
    editor.find_input.setText('第二')
    assert editor.find_text() and editor.text.textCursor().selectedText() == '第二'
    assert editor.find_text()  # wrap around
    editor.find_input.setText('不存在')
    assert not editor.find_text()
    editor.saved(*editor.values())
