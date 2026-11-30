from dataclasses import replace
from pathlib import Path

import pytest
from PySide6.QtCore import QSettings, Qt
from PySide6.QtGui import QColor, QImage, QPalette
from PySide6.QtWidgets import QDialog, QLabel, QVBoxLayout

from anidesk.domain.models import Anime
from anidesk.services.appearance import Appearance, AppearanceStore, THEMES
from anidesk.services.covers import CoverCache
from anidesk.ui.appearance import AppearancePanel
from anidesk.ui.main_window import MainWindow
from anidesk.ui.overlay import ReminderOverlay
from anidesk.ui.theme import ThemeBackground, ThemeManager, contrasting_text


@pytest.fixture
def theme(qapp, tmp_path):
    original_style, palette = qapp.styleSheet(), qapp.palette()
    manager = ThemeManager(qapp, AppearanceStore(tmp_path / "data"))
    yield manager
    qapp.setStyleSheet(original_style)
    qapp.setPalette(palette)
    manager.deleteLater()


def test_defaults_do_not_create_files(tmp_path):
    store = AppearanceStore(tmp_path / "data")
    assert store.load() == Appearance()
    assert not store.directory.exists()


@pytest.mark.parametrize("content", ["{broken", "[]", "null"])
def test_corrupt_preferences_fall_back_without_overwriting(tmp_path, content):
    store = AppearanceStore(tmp_path)
    store.path.write_text(content, encoding="utf-8")
    assert store.load() == Appearance()
    assert store.warning
    assert store.path.read_text(encoding="utf-8") == content


def test_invalid_values_are_sanitized():
    assert Appearance.from_dict({"theme": [], "font_size": True, "accent": "red; color:white",
                                 "decorations": "yes", "brightness": "50", "softness": -30,
                                 "panel_opacity": 200}) == replace(Appearance(), panel_opacity=100)


def test_save_is_portable_and_failed_write_preserves_previous(tmp_path, monkeypatch):
    store = AppearanceStore(tmp_path)
    saved = Appearance(theme="soda", font_size=16, accent="#aaccff", decorations=False)
    store.save(saved)
    assert AppearanceStore(tmp_path).load() == saved
    original = store.path.read_bytes()

    def deny_replace(*args):
        raise PermissionError("read only")

    monkeypatch.setattr(Path, "replace", deny_replace)
    with pytest.raises(PermissionError):
        store.save(Appearance(theme="starlight"))
    assert store.path.read_bytes() == original
    assert list(tmp_path.glob("appearance-*.tmp")) == []


@pytest.mark.parametrize("relative", ["../private.png", "themes/backgrounds/../../../private.png", "\x00", "C:/private.png"])
def test_background_path_cannot_escape_asset_directory(tmp_path, relative):
    assert AppearanceStore(tmp_path).background_path(relative) is None


def make_picture(path):
    picture = QImage(640, 400, QImage.Format.Format_RGB32)
    picture.fill(QColor("#e594aa"))
    assert picture.save(str(path))


def test_import_background_survives_original_removal_and_restart(theme, tmp_path, qtbot, qapp):
    original = tmp_path / "壁纸.png"
    make_picture(original)
    widget = ThemeBackground(theme)
    qtbot.addWidget(widget)
    relative = theme.import_background(original)
    assert theme.store.background_path(relative).is_file()
    assert not theme.store.path.exists()
    original.unlink()
    theme.apply()
    restarted = ThemeManager(qapp, AppearanceStore(theme.store.directory))
    assert restarted.current.background == relative
    assert not restarted.background_image().isNull()
    restarted.deleteLater()


def test_broken_background_falls_back_and_can_be_reimported(theme, tmp_path, qtbot):
    original = tmp_path / "wallpaper.png"
    make_picture(original)
    relative = theme.import_background(original)
    theme.apply()
    theme.store.background_path(relative).unlink()
    loaded = AppearanceStore(theme.store.directory)
    assert loaded.load().background == relative
    assert loaded.warning
    other = ThemeManager(theme.app, loaded)
    widget = ThemeBackground(other)
    qtbot.addWidget(widget)
    assert widget._picture.isNull()
    other.import_background(original)
    assert not widget._picture.isNull()
    assert not other.store.warning
    other.deleteLater()


def test_invalid_image_keeps_current_appearance(theme, tmp_path):
    original = tmp_path / "invalid.png"
    original.write_text("not an image")
    with pytest.raises(ValueError):
        theme.import_background(original)
    assert theme.current == Appearance()
    assert not theme.store.directory.exists()


def test_preview_save_revert_and_defaults(theme, qtbot):
    panel = AppearancePanel(theme)
    qtbot.addWidget(panel)
    panel.preset_buttons["starlight"].click()
    assert theme.current.theme == "starlight"
    assert not theme.store.path.exists()
    # Apply must flush pending slider input before writing preferences.
    panel.sliders["panel_opacity"].setValue(76)
    panel.apply_button.click()
    saved = theme.store.load()
    assert saved.theme == "starlight" and saved.panel_opacity == 76
    panel._defaults()
    assert theme.current == Appearance()
    assert theme.store.load() == saved
    panel._revert()
    assert theme.current == saved
    panel.sliders["panel_opacity"].setValue(81)
    panel._revert()
    qtbot.wait(130)
    assert theme.current == saved


def test_all_themes_update_existing_windows_without_losing_selection(theme, qtbot, tmp_path, qapp):
    window = MainWindow(CoverCache(tmp_path / "covers"), theme)
    overlay = ReminderOverlay(QSettings(str(tmp_path / "overlay.ini"), QSettings.Format.IniFormat), theme)
    dialog = QDialog(window)
    label = QLabel("主题对话框", dialog)
    QVBoxLayout(dialog).addWidget(label)
    for widget in (window, overlay, dialog):
        qtbot.addWidget(widget)
    window.season_page.set_items([Anime("a", None, None, "作品 A", "Anime A")])
    table = window.season_page.table
    table.selectRow(0)
    overlay.set_enabled(False)
    window.show()
    dialog.show()
    for key, colors in THEMES.items():
        theme.preview(replace(theme.current, theme=key, font_size=16))
        qapp.processEvents()
        assert "$" not in qapp.styleSheet()
        assert label.palette().color(QPalette.ColorRole.WindowText) == QColor(colors["text"])
        assert table.selectionModel().selectedRows()[0].row() == 0
        assert table.item(0, 0).data(Qt.ItemDataRole.UserRole) == "a"
        assert not overlay.isVisible()
        assert overlay.width() == 420
        assert overlay.styleSheet() == ""
    assert window.settings_page.tabs.count() == 2
    window.allow_close = True


def test_accent_text_uses_contrasting_foreground():
    assert contrasting_text("#ffffff") == "#000000"
    assert contrasting_text("#080818") == "#ffffff"


def test_white_accent_keeps_labels_readable(theme, qtbot, tmp_path):
    window = MainWindow(CoverCache(tmp_path / "covers"), theme)
    qtbot.addWidget(window)
    theme.preview(replace(theme.current, accent="#ffffff"))
    window.show()
    theme.app.processEvents()
    brand = window.findChild(QLabel, "brand")
    assert brand.palette().color(QPalette.ColorRole.WindowText) == QColor(THEMES[theme.current.theme]["text"])
    window.allow_close = True
