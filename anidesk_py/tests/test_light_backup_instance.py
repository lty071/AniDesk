import base64
import io
import json
import zipfile
from uuid import uuid4

from anidesk.domain.models import BackupKind, ArchiveRecord
from anidesk.services.backup import BackupService
from anidesk.storage import SqliteRepository
from anidesk.platform.windows import SingleInstance


def test_light_export_no_images_or_network_and_legacy_import(repository, anime, tmp_path):
    anime.cover_data = 'data:image/png;base64,' + base64.b64encode(b'image' * 10000).decode()
    repository.upsert_anime(anime)
    repository.archive_anime(ArchiveRecord(anime.id, '2026-09-21', '全文\n\u3000\u3000感想', rating=9.3))
    class NoNetwork:
        def get(self, url):
            raise AssertionError('export must not download images')
    backup = BackupService(repository, NoNetwork(), tmp_path / 'snapshots')
    payload = backup.create(BackupKind.ARCHIVE)
    with zipfile.ZipFile(io.BytesIO(payload)) as archive:
        assert archive.namelist() == ['manifest.json']
        record = json.loads(archive.read('manifest.json'))['records'][0]
        assert record['anime']['coverData'] == '' and record['anime']['summary'] == ''
        assert record['anime']['bgmId'] == anime.bgm_id
    target = SqliteRepository(tmp_path / 'restored.db')
    target.initialize()
    importer = BackupService(target, snapshots=tmp_path / 'restore-snapshots')
    importer.import_bytes(payload)
    item = target.get_archive()[0]
    assert item.archive.note == '全文\n\u3000\u3000感想' and item.archive.rating == 9.3
    assert item.anime.cover_data == ''
    importer.import_bytes(backup.create(BackupKind.ARCHIVE, include_covers=True))
    assert target.get_archive()[0].anime.cover_data == anime.cover_data


def test_single_instance_notifies_existing_and_releases_lock(qtbot):
    name = 'anidesk-test-' + uuid4().hex
    first, second = SingleInstance(name), SingleInstance(name)
    calls = []
    try:
        assert first.acquire(lambda: calls.append(True))
        assert not second.acquire(lambda: calls.append(False))
        qtbot.waitUntil(lambda: calls == [True])
        first.close()
        assert second.acquire(lambda: None)
    finally:
        first.close()
        second.close()


def test_single_instance_between_real_processes(qtbot, tmp_path):
    import os
    import subprocess
    import sys
    script = tmp_path / 'instance_probe.py'
    ready, activated = tmp_path / 'ready', tmp_path / 'activated'
    script.write_text('''
import sys
from pathlib import Path
from PySide6.QtCore import QCoreApplication, QTimer
from anidesk.platform.windows import SingleInstance
app = QCoreApplication([])
instance = SingleInstance(sys.argv[1])
def activate():
    Path(sys.argv[3]).write_text('activated')
    app.quit()
if instance.acquire(activate):
    Path(sys.argv[2]).write_text('ready')
    QTimer.singleShot(15000, app.quit)
    app.exec()
    instance.close()
    sys.exit(0)
sys.exit(7)
''', encoding='utf-8')
    args = [sys.executable, str(script), 'anidesk-test-' + uuid4().hex, str(ready), str(activated)]
    options = {'creationflags': subprocess.CREATE_NO_WINDOW} if os.name == 'nt' else {}
    first = subprocess.Popen(args, **options)
    try:
        qtbot.waitUntil(ready.exists, timeout=10000)
        second = subprocess.run(args, timeout=10, **options)
        assert second.returncode == 7
        assert first.wait(timeout=10) == 0
        assert activated.exists()
    finally:
        if first.poll() is None:
            first.terminate()
            first.wait(timeout=5)


def test_restore_details_preserves_personal_data_and_retries(qtbot, repository, anime, tmp_path):
    from dataclasses import replace
    from anidesk.services.covers import CoverCache
    from anidesk.ui.main_window import MainWindow
    from anidesk.ui.controller import AppController
    repository.upsert_anime(replace(anime, summary='', cover_url=''))
    repository.archive_anime(ArchiveRecord(anime.id, '2026-09-21', '个人感想', rating=8.5))
    window = MainWindow(CoverCache(tmp_path / 'covers'))
    qtbot.addWidget(window)
    controller = AppController(window, repository, window.season_page.covers)
    class Immediate:
        def submit(self, work, **callbacks):
            callbacks.get('on_result', lambda value: None)(work())
    controller.runner = Immediate()
    controller._reload_collections = lambda: None
    controller._cache_covers = lambda *args: None
    class Catalog:
        fail = True
        def get_subject(self, identifier):
            assert identifier == anime.bgm_id
            if self.fail:
                raise RuntimeError('offline')
            return anime
    controller.catalog = Catalog()
    controller._restore_public_details()
    assert repository.get_archive()[0].archive.note == '个人感想'
    controller.catalog.fail = False
    controller._restore_public_details()
    item = repository.get_archive()[0]
    assert item.anime.summary == anime.summary and item.anime.cover_url == anime.cover_url
    assert item.archive.rating == 8.5 and item.archive.note == '个人感想'
