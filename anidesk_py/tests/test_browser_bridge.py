from datetime import UTC, datetime, timedelta
from uuid import uuid4
import httpx
import pytest

from anidesk.domain.models import BackupKind, PlaybackLink
from anidesk.services.browser_bridge import BrowserBridge, parse_episode_url
from anidesk.services.backup import BackupService
from anidesk.storage import SqliteRepository


def completion(anime, episode=13, seconds=0):
    return dict(anime_id=anime.id, episode=episode,
        url=f'https://www.agedm.io/play/20260066/1/{episode}',
        completed_at=(datetime.now(UTC) + timedelta(seconds=seconds)).isoformat(), event_id=uuid4().hex)


def test_completion_dedup_resume_preserves_original_link_and_manual_progress(repository, anime):
    repository.upsert_anime(anime)
    repository.add_backlog(anime.id)
    repository.save_playback_link(PlaybackLink('entry', anime.id, '看番入口', 'https://www.agedm.io/play/20260066/1/1'))
    event = completion(anime)
    assert repository.record_browser_completion(**event)
    item = repository.get_backlog()[0]
    assert item.watched_episode == 13 and item.last_watched_episode == 13
    assert item.last_watched_url.endswith('/13') and item.links[0].url.endswith('/1')
    repository.update_backlog(anime.id, 8)
    assert not repository.record_browser_completion(**event)
    assert repository.get_backlog()[0].watched_episode == 8
    assert repository.record_browser_completion(**completion(anime, 14, 1))
    repository.record_browser_completion(**completion(anime, 12, -20))
    assert repository.get_backlog()[0].last_watched_url.endswith('/14')
    repository.record_browser_completion(**completion(anime, 10, 2))
    assert repository.get_backlog()[0].watched_episode == 14
    assert repository.get_backlog()[0].last_watched_episode == 10
    repository.archive_backlog(anime.id, '2026-11-30')
    with pytest.raises(KeyError):
        repository.record_browser_completion(**completion(anime, 15))


@pytest.mark.parametrize('url', ['https://evil.test/play/20260066/1/13',
    'https://agedm.io.evil.test/play/20260066/1/13', 'https://user:pw@agedm.io/play/1/1/13',
    'javascript:alert(13)', 'https://agedm.io/play/1/1/0', 'https://agedm.io/play/1/1/999999'])
def test_untrusted_urls_rejected(url):
    with pytest.raises(ValueError):
        parse_episode_url(url)


def test_bridge_auth_origin_and_roundtrip(repository, anime, tmp_path):
    repository.upsert_anime(anime)
    repository.add_backlog(anime.id)
    called = []
    bridge = BrowserBridge(repository, tmp_path / 'bridge', called.append, port=0)
    bridge.start()
    try:
        with httpx.Client(base_url=f'http://127.0.0.1:{bridge.server.server_port}', trust_env=False) as client:
            assert client.get('/v1/backlog').status_code == 401
            headers = {'Authorization': 'Bearer ' + bridge.token, 'Origin': 'chrome-extension://' + 'a'*32}
            assert client.get('/v1/backlog', headers=headers).json()['items'][0]['id'] == anime.id
            assert client.post('/v1/complete', headers={**headers, 'Origin': 'https://www.agedm.io'}, json=completion(anime)).status_code == 403
            assert client.get('/v1/backlog', headers={**headers, 'Host': 'attacker.test'}).status_code == 403
            event = completion(anime)
            assert client.post('/v1/complete', headers=headers, json={**event, 'episode': 12}).status_code == 400
            assert client.post('/v1/complete', headers=headers, json=event).json()['changed']
            assert not client.post('/v1/complete', headers=headers, json=event).json()['changed']
            assert called == [anime.id]
            repository.delete_backlog(anime.id)
            assert client.post('/v1/complete', headers=headers, json=completion(anime)).status_code == 409
    finally:
        bridge.close()
    restarted = BrowserBridge(repository, tmp_path / 'bridge', port=0)
    restarted.start()
    try:
        assert restarted.token == bridge.token
    finally:
        restarted.close()


def test_watch_resume_light_backup_roundtrip(repository, anime, tmp_path):
    repository.upsert_anime(anime)
    repository.add_backlog(anime.id)
    repository.record_browser_completion(**completion(anime))
    payload = BackupService(repository, snapshots=tmp_path / 'snapshots').create(BackupKind.BACKLOG)
    target = SqliteRepository(tmp_path / 'restored.db')
    target.initialize()
    BackupService(target, snapshots=tmp_path / 'restored-snapshots').import_bytes(payload)
    item = target.get_backlog()[0]
    assert item.watched_episode == 13 and item.last_watched_url.endswith('/13')
    assert item.last_watched_at and item.last_watched_episode == 13


def test_resume_button_opens_recorded_url(qtbot, tmp_path, repository, anime):
    from anidesk.ui.backlog_page import BacklogPage
    from anidesk.services.covers import CoverCache
    repository.upsert_anime(anime)
    repository.add_backlog(anime.id)
    repository.record_browser_completion(**completion(anime))
    page = BacklogPage(CoverCache(tmp_path / 'covers'))
    qtbot.addWidget(page)
    page.set_items(repository.get_backlog())
    assert '13' in page.last_watch.text()
    with qtbot.waitSignal(page.open_requested) as signal:
        page.resume.click()
    assert signal.args[0].endswith('/13')


def test_partial_progress_does_not_mark_complete_and_late_completion_survives(repository, anime, tmp_path):
    repository.upsert_anime(anime)
    repository.add_backlog(anime.id)
    repository.update_backlog(anime.id, 12)
    event = completion(anime, 13, 1)
    repository.record_browser_completion(**event, is_completed=False, position_seconds=125)
    item = repository.get_backlog()[0]
    assert item.watched_episode == 12 and not item.last_watch_completed
    assert item.last_watched_episode == 13 and item.last_position_seconds == 125
    # Playback finished just before the tab moved on; its callback arrives late.
    repository.record_browser_completion(**completion(anime, 13, 0))
    assert repository.get_backlog()[0].watched_episode == 13
    repository.record_browser_completion(**completion(anime, 13, 2), position_seconds=1440)
    repository.record_browser_completion(**completion(anime, 13, 3), is_completed=False, position_seconds=1440)
    assert repository.get_backlog()[0].last_watch_completed
    repository.record_browser_completion(**completion(anime, 14, 4), is_completed=False, position_seconds=50)
    item = repository.get_backlog()[0]
    assert item.watched_episode == 13 and not item.last_watch_completed
    payload = BackupService(repository, snapshots=tmp_path / 'snapshots').create(BackupKind.BACKLOG)
    restored = SqliteRepository(tmp_path / 'restored-resume.db')
    restored.initialize()
    BackupService(restored, snapshots=tmp_path / 'snapshots2').import_bytes(payload)
    item = restored.get_backlog()[0]
    assert item.last_position_seconds == 50 and not item.last_watch_completed and item.watched_episode == 13


def test_launch_ticket_one_use_expiry_and_http_handoff(repository, anime, tmp_path):
    repository.upsert_anime(anime)
    repository.add_backlog(anime.id)
    bridge = BrowserBridge(repository, tmp_path / 'launch', port=0)
    launch = bridge.launch_url(anime.id, 'https://www.agedm.io/play/20260066/1/13')
    ticket = launch.split('#')[1]
    try:
        with httpx.Client(base_url=f'http://127.0.0.1:{bridge.server.server_port}', trust_env=False) as client:
            page = client.get('/launch')
            assert page.status_code == 200 and bridge.token not in page.text and ticket not in page.text
            assert client.post('/v1/claim', headers={'Origin': 'https://www.agedm.io'}, json={'ticket': ticket}).status_code == 403
            claimed = client.post('/v1/claim', headers={'Origin': 'chrome-extension://' + 'a'*32}, json={'ticket': ticket})
            assert claimed.status_code == 200 and claimed.json()['anime_id'] == anime.id
            assert claimed.json()['token'] == bridge.token
            assert client.post('/v1/claim', json={'ticket': ticket}).status_code == 400
            expired = bridge.launch_url(anime.id, 'https://www.agedm.io/play/20260066/1/14').split('#')[1]
            bridge.tickets[expired]['expires'] = 0
            assert client.post('/v1/claim', json={'ticket': expired}).status_code == 400
            headers = {'Authorization': 'Bearer ' + bridge.token}
            assert client.get('/v1/ping', headers=headers).json()['protocol'] == 2
            assert client.post('/v1/progress', headers=headers, json={**completion(anime), 'position_seconds': 95}).status_code == 200
            assert repository.get_backlog()[0].watched_episode == 0
    finally:
        bridge.close()


def test_backlog_open_uses_local_handoff(qtbot, tmp_path, repository, anime, monkeypatch):
    from anidesk.ui.main_window import MainWindow
    from anidesk.ui.controller import AppController
    from anidesk.services.covers import CoverCache
    repository.upsert_anime(anime)
    repository.add_backlog(anime.id)
    covers = CoverCache(tmp_path / 'covers')
    window = MainWindow(covers)
    qtbot.addWidget(window)
    controller = AppController(window, repository, covers)
    window.backlog_page.set_items(repository.get_backlog())
    calls = []
    controller.open_url = calls.append
    controller.browser_bridge = BrowserBridge(repository, tmp_path / 'controller', port=0)
    try:
        controller.open_backlog_url('https://www.agedm.io/play/20260066/1/13')
        assert '/launch#' in calls[0] and controller.browser_bridge.token not in calls[0]
        controller.open_backlog_url('https://www.bilibili.com/')
        assert calls[1] == 'https://www.bilibili.com/'
    finally:
        controller.close_browser_bridge()


def test_following_browser_watch_is_shared_and_restores_from_backup(repository, anime, tmp_path):
    repository.upsert_anime(anime)
    repository.follow_anime(anime.id)
    assert repository.is_browser_watchable(anime.id)
    repository.record_browser_completion(**completion(anime, 12))
    repository.record_browser_completion(**completion(anime, 13, 1), is_completed=False, position_seconds=125)
    watch = repository.get_following()[0].browser_watch
    assert (watch.watched_episode, watch.episode, watch.position_seconds, watch.completed) == (12, 13, 125, False)
    payload = BackupService(repository, snapshots=tmp_path / 'snapshots').create(BackupKind.FOLLOWING)
    target = SqliteRepository(tmp_path / 'restored-following.db')
    target.initialize()
    BackupService(target, snapshots=tmp_path / 'restore').import_bytes(payload)
    assert target.get_following()[0].browser_watch == watch

    repository.add_backlog(anime.id)
    backlog = repository.get_backlog()[0]
    assert (backlog.watched_episode, backlog.last_watched_url) == (12, watch.url)
    repository.unfollow_anime(anime.id)
    assert repository.get_browser_watch(anime.id) == watch
    repository.delete_backlog(anime.id)
    assert repository.get_browser_watch(anime.id) is None
    with pytest.raises(KeyError):
        repository.record_browser_completion(**completion(anime, 14))


def test_following_progress_handoff_http_and_episode_detail(qtbot, repository, anime, tmp_path):
    from anidesk.services.covers import CoverCache
    from anidesk.ui.pages import FollowingPage

    repository.upsert_anime(anime)
    repository.follow_anime(anime.id)
    bridge = BrowserBridge(repository, tmp_path / 'follow-bridge', port=0)
    event = completion(anime)
    launch = bridge.launch_url(anime.id, event['url'])
    try:
        with httpx.Client(base_url=launch.split('/launch')[0], trust_env=False) as client:
            claim = client.post('/v1/claim', json={'ticket': launch.split('#')[1]})
            assert claim.json()['anime_id'] == anime.id
            headers = {'Authorization': f'Bearer {claim.json()["token"]}'}
            assert client.get('/v1/backlog', headers=headers).json()['items'] == []
            assert client.get('/v1/library', headers=headers).json()['items'][0]['collection'] == '追更'
            response = client.post('/v1/progress', headers=headers, json={**event, 'position_seconds': 95})
            assert response.json()['changed']
    finally:
        bridge.close()

    page = FollowingPage(CoverCache(tmp_path / 'covers'))
    qtbot.addWidget(page)
    page.set_items(repository.get_following())
    page.table.selectRow(0)
    assert page.watch_status.text() == '上次观看第 13 集 · 看到 01:35'
    with qtbot.waitSignal(page.open_requested) as opened:
        page.resume_button.click()
    assert opened.args == [event['url']]
