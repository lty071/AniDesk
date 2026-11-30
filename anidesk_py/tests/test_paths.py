from __future__ import annotations

import sqlite3
import sys
from contextlib import closing
from pathlib import Path

from anidesk.platform import paths
from anidesk.storage import SqliteRepository


def test_frozen_data_belongs_to_exe_not_cwd_or_extraction(monkeypatch, tmp_path: Path) -> None:
    executable = tmp_path / "portable" / "AniDesk.exe"
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(sys, "executable", str(executable))
    monkeypatch.setattr(sys, "_MEIPASS", str(tmp_path / "extracted"), raising=False)
    monkeypatch.chdir(tmp_path)

    expected = executable.parent / "data"
    assert paths.app_data_dir(create=False) == expected
    assert not expected.exists()
    assert paths.database_path() == expected / "anidesk.db"
    assert paths.cover_cache_dir() == expected / "covers"
    assert paths.backup_dir() == expected / "backups"
    assert paths.log_dir() == expected / "logs"


def test_source_data_is_next_to_launcher(monkeypatch, tmp_path: Path) -> None:
    monkeypatch.delattr(sys, "frozen", raising=False)
    monkeypatch.chdir(tmp_path)
    assert (paths.application_dir() / "run_anidesk.py").is_file()
    assert paths.app_data_dir(create=False) == paths.application_dir() / "data"


def test_legacy_migration_keeps_committed_wal_and_caches(monkeypatch, tmp_path: Path) -> None:
    local = tmp_path / "local"
    roaming = tmp_path / "roaming"
    monkeypatch.setenv("LOCALAPPDATA", str(local))
    monkeypatch.setenv("APPDATA", str(roaming))
    old = local / "AniDesk"
    old.mkdir(parents=True)
    (old / "covers").mkdir()
    (old / "covers" / "cover.jpg").write_bytes(b"cached cover")
    (old / "backups").mkdir()
    (old / "backups" / "prior.anibackup").write_bytes(b"old backup")
    source = old / "anidesk.db"
    target = tmp_path / "portable" / "data" / "anidesk.db"
    with closing(sqlite3.connect(source)) as connection:
        connection.execute("PRAGMA journal_mode=WAL")
        connection.execute("CREATE TABLE marker(value TEXT)")
        connection.execute("INSERT INTO marker VALUES('committed in WAL')")
        connection.commit()
        assert source.with_name("anidesk.db-wal").is_file()
        snapshot = paths.migrate_legacy_database(target)
        with closing(sqlite3.connect(target)) as restored:
            assert restored.execute("SELECT value FROM marker").fetchone()[0] == "committed in WAL"
        assert connection.execute("SELECT count(*) FROM marker").fetchone()[0] == 1
    assert snapshot == target.parent / "backups" / "legacy-before-portable.db"
    assert snapshot.is_file()
    assert (target.parent / "covers" / "cover.jpg").read_bytes() == b"cached cover"
    assert (target.parent / "backups" / "prior.anibackup").read_bytes() == b"old backup"
    before = target.read_bytes()
    assert paths.migrate_legacy_database(target) is None
    assert target.read_bytes() == before


def test_explicit_repository_never_imports_personal_legacy_data(monkeypatch, tmp_path: Path) -> None:
    def unexpected_migration(_target):
        raise AssertionError("Explicit repositories must remain isolated")

    monkeypatch.setattr("anidesk.storage.repository.migrate_legacy_database", unexpected_migration)
    repository = SqliteRepository(tmp_path / "test.db")
    repository.initialize()
    assert repository.get_following() == []


def test_default_repository_migrates_into_portable_data(monkeypatch, tmp_path: Path) -> None:
    monkeypatch.setenv("LOCALAPPDATA", str(tmp_path / "local"))
    monkeypatch.setenv("APPDATA", str(tmp_path / "roaming"))
    monkeypatch.setattr(paths, "application_dir", lambda: tmp_path / "portable")
    old = SqliteRepository(tmp_path / "local" / "AniDesk" / "anidesk.db")
    old.initialize()
    from anidesk.domain.models import AppSettings

    old.save_settings(AppSettings(refresh_hours=12))
    portable = SqliteRepository()
    portable.initialize()
    assert portable.database_path == tmp_path / "portable" / "data" / "anidesk.db"
    assert portable.get_settings().refresh_hours == 12


def test_overlay_settings_and_icon_are_portable(monkeypatch, tmp_path: Path) -> None:
    from PySide6.QtCore import QSettings
    from anidesk.platform.windows import portable_settings, resource_path

    monkeypatch.setattr(paths, "application_dir", lambda: tmp_path)
    ini = tmp_path / "data" / "settings.ini"
    ini.parent.mkdir()
    ini.write_text("[overlay]\nside=left\ny=90\n", encoding="utf-8")
    settings = portable_settings()
    assert Path(settings.fileName()) == ini
    assert settings.format() == QSettings.Format.IniFormat
    settings.setValue("overlay/y", 140)
    settings.sync()
    assert int(portable_settings().value("overlay/y")) == 140
    assert resource_path("icon.ico").is_file()
    assert "src-tauri" not in str(resource_path("icon.ico"))
