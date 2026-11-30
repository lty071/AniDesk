from __future__ import annotations

import hashlib
from dataclasses import asdict, replace
from importlib import resources
from pathlib import Path
from string import Template

from PySide6.QtCore import QBuffer, QByteArray, QIODevice, QObject, QRectF, QSaveFile, Qt, Signal
from PySide6.QtGui import QColor, QImage, QImageReader, QLinearGradient, QPainter, QPalette, QPen
from PySide6.QtWidgets import QApplication, QWidget

from anidesk.services.appearance import Appearance, AppearanceStore, THEMES


def _luminance(color: str) -> float:
    channels = [int(color[i:i + 2], 16) / 255 for i in (1, 3, 5)]
    linear = [c / 12.92 if c <= .04045 else ((c + .055) / 1.055) ** 2.4 for c in channels]
    return sum(c * weight for c, weight in zip(linear, (.2126, .7152, .0722)))


def contrasting_text(color: str) -> str:
    return "#000000" if _luminance(color) > .179 else "#ffffff"


def stylesheet(settings: Appearance) -> str:
    colors = dict(THEMES[settings.theme])
    colors["primary"] = settings.accent or colors["primary"]
    colors["accent_text"] = colors["primary"]
    if settings.accent:
        foreground = _luminance(settings.accent)
        for background in ("base", "soft", "sidebar"):
            luminance = _luminance(colors[background])
            if (max(foreground, luminance) + .05) / (min(foreground, luminance) + .05) < 4.5:
                colors["accent_text"] = colors["text"]
                break

    def rgba(color: str, opacity: int) -> str:
        rgb = ", ".join(str(int(color[i:i + 2], 16)) for i in (1, 3, 5))
        return f"rgba({rgb}, {round(opacity * 255 / 100)})"

    colors.update(primary_text=contrasting_text(colors["primary"]), font=settings.font_size,
                  title=settings.font_size + 12, subtitle=settings.font_size - 1,
                  nav=settings.font_size + 1, overlay_title=settings.font_size + 2,
                  surface_alpha=rgba(colors["surface"], settings.panel_opacity),
                  alternate_alpha=rgba(colors["alternate"], settings.panel_opacity),
                  sidebar_alpha=rgba(colors["sidebar"], max(88, settings.panel_opacity)))
    colors.update(header_background=rgba(colors["surface"], max(90, settings.panel_opacity))
                  if settings.background else "transparent", header_padding=6 if settings.background else 0)
    icon_theme = "dark" if colors["dark"] else "light"
    for direction in ("up", "down"):
        colors[f"arrow_{direction}"] = Path(str(resources.files("anidesk.resources").joinpath(
            f"chevron-{direction}-{icon_theme}.png"))).as_posix()
    source = resources.files("anidesk.resources").joinpath("style.qss").read_text(encoding="utf-8")
    return Template(source).substitute(colors)


class ThemeManager(QObject):
    changed = Signal(object)
    saved = Signal()

    def __init__(self, app: QApplication, store: AppearanceStore | None = None) -> None:
        super().__init__(app)
        self.app = app
        self.store = store or AppearanceStore()
        self.committed = self.store.load()
        self.current = self.committed
        self._background_key = ""
        self._image = QImage()
        self._sidebar_cache: dict[str, QImage] = {}
        app.setStyle("Fusion")
        self.preview(self.current)

    def preview(self, settings: Appearance) -> None:
        if (settings.background, settings.sidebar_source, settings.sidebar_builtin, settings.sidebar_custom) != (
                self.current.background, self.current.sidebar_source, self.current.sidebar_builtin, self.current.sidebar_custom):
            self.store.warning = ""
        self.current = Appearance.from_dict(asdict(settings))
        colors = dict(THEMES[self.current.theme])
        accent = self.current.accent or colors["primary"]
        colors["primary"] = accent
        palette = QPalette()
        for role, color in {
            QPalette.ColorRole.Window: colors["base"], QPalette.ColorRole.WindowText: colors["text"],
            QPalette.ColorRole.Base: colors["surface"], QPalette.ColorRole.AlternateBase: colors["alternate"],
            QPalette.ColorRole.Text: colors["text"], QPalette.ColorRole.Button: colors["surface"],
            QPalette.ColorRole.ButtonText: colors["text"], QPalette.ColorRole.ToolTipBase: colors["surface"],
            QPalette.ColorRole.ToolTipText: colors["text"], QPalette.ColorRole.Highlight: accent,
            QPalette.ColorRole.HighlightedText: contrasting_text(accent),
            QPalette.ColorRole.PlaceholderText: colors["muted"],
        }.items():
            palette.setColor(role, QColor(color))
        palette.setColor(QPalette.ColorGroup.Disabled, QPalette.ColorRole.Text, QColor(colors["muted"]))
        palette.setColor(QPalette.ColorGroup.Disabled, QPalette.ColorRole.ButtonText, QColor(colors["muted"]))
        self.app.setPalette(palette)
        self.app.setProperty("anideskColors", colors)
        self.app.setStyleSheet(stylesheet(self.current))
        self.changed.emit(self.current)

    def apply(self) -> None:
        self.store.save(self.current)
        self.committed = self.current
        self.saved.emit()

    def revert(self) -> None:
        self.preview(self.committed)

    @staticmethod
    def read_image(path: Path) -> QImage:
        if path.stat().st_size > 30 * 1024 * 1024:
            raise ValueError("请选择小于 30 MB 的图片。")
        reader = QImageReader(str(path))
        reader.setAutoTransform(True)
        if bytes(reader.format()).lower() not in (b"png", b"jpg", b"jpeg", b"webp"):
            raise ValueError("请选择有效的 PNG、JPG 或 WebP 图片。")
        size = reader.size()
        if not size.isValid() or size.width() * size.height() > 40_000_000:
            raise ValueError("图片尺寸过大或无法读取，请使用不超过 4000 万像素的图片。")
        if max(size.width(), size.height()) > 2560:
            size.scale(2560, 2560, Qt.AspectRatioMode.KeepAspectRatio)
            reader.setScaledSize(size)
        result = reader.read()
        if result.isNull():
            raise ValueError("无法读取这张图片，请换一张试试。")
        return result

    def _copy_image(self, source: Path) -> tuple[str, QImage]:
        picture = self.read_image(source)
        data = QByteArray()
        buffer = QBuffer(data)
        buffer.open(QIODevice.OpenModeFlag.WriteOnly)
        if not picture.save(buffer, "PNG"):
            raise ValueError("无法转换背景图片。")
        payload = bytes(data)
        relative = f"themes/backgrounds/{hashlib.sha256(payload).hexdigest()}.png"
        target = self.store.directory / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        output = QSaveFile(str(target))
        if not output.open(QIODevice.OpenModeFlag.WriteOnly):
            raise OSError(output.errorString())
        if output.write(payload) != len(payload) or not output.commit():
            raise OSError(output.errorString())
        return relative, picture

    def import_background(self, source: Path) -> str:
        relative, picture = self._copy_image(source)
        self._background_key, self._image = relative, picture
        self.store.warning = ""
        self.preview(replace(self.current, background=relative))
        return relative

    def import_sidebar(self, source: Path) -> str:
        relative, picture = self._copy_image(source)
        self._sidebar_cache = {key: value for key, value in self._sidebar_cache.items() if key.startswith("builtin:")}
        self._sidebar_cache[relative] = picture
        self.store.warning = ""
        self.preview(replace(self.current, sidebar_source="custom", sidebar_custom=relative))
        return relative

    def sidebar_image(self, settings: Appearance | None = None) -> QImage:
        value = settings or self.current
        if value.sidebar_source == "none":
            return QImage()
        key = value.sidebar_custom if value.sidebar_source == "custom" else "builtin:" + value.sidebar_builtin
        if key in self._sidebar_cache:
            return self._sidebar_cache[key]
        if value.sidebar_source == "custom":
            path = self.store.background_path(value.sidebar_custom)
        else:
            path = Path(str(resources.files("anidesk.resources").joinpath("sidebar", value.sidebar_builtin + ".png")))
        try:
            picture = self.read_image(path) if path else QImage()
        except (OSError, ValueError):
            picture = QImage()
        if picture.isNull() and value.sidebar_source == "custom":
            self.store.warning = "侧栏图片无法读取，暂时使用系统内置插画。"
            return self.sidebar_image(replace(value, sidebar_source="builtin"))
        self._sidebar_cache[key] = picture
        return picture

    def background_image(self) -> QImage:
        if self.current.background != self._background_key:
            self._background_key = self.current.background
            path = self.store.background_path(self._background_key)
            try:
                self._image = self.read_image(path) if path else QImage()
            except (OSError, ValueError):
                self._image = QImage()
                self.store.warning = "背景图片无法读取，暂时显示主题底色。请重新选择图片。"
        return self._image


class ThemeBackground(QWidget):
    def __init__(self, theme: ThemeManager | None = None) -> None:
        super().__init__()
        self.setObjectName("themeBackground")
        self.theme = theme
        self._cache_key: tuple | None = None
        self._picture = QImage()
        if theme:
            theme.changed.connect(self._changed)
            self._changed(theme.current)

    def _changed(self, settings: Appearance) -> None:
        picture = self.theme.background_image()
        key = (settings.background, settings.softness, picture.cacheKey())
        if key != self._cache_key:
            self._cache_key = key
            self._picture = picture
            if settings.softness and not self._picture.isNull():
                original_size = self._picture.size()
                small = max(24, 800 // settings.softness)
                self._picture = self._picture.scaled(small, small, Qt.AspectRatioMode.KeepAspectRatio,
                                                     Qt.TransformationMode.SmoothTransformation)
                self._picture = self._picture.scaled(original_size, Qt.AspectRatioMode.IgnoreAspectRatio,
                                                     Qt.TransformationMode.SmoothTransformation)
        self.update()

    def paintEvent(self, event) -> None:
        settings = self.theme.current if self.theme else Appearance()
        colors = THEMES[settings.theme]
        painter = QPainter(self)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing)
        painter.fillRect(self.rect(), QColor(colors["base"]))
        if not self._picture.isNull():
            painter.setRenderHint(QPainter.RenderHint.SmoothPixmapTransform)
            factor = max(self.width() / self._picture.width(), self.height() / self._picture.height())
            width, height = self.width() / factor, self.height() / factor
            source = QRectF((self._picture.width() - width) / 2, (self._picture.height() - height) / 2, width, height)
            painter.drawImage(QRectF(self.rect()), self._picture, source)
            painter.fillRect(self.rect(), QColor(0, 0, 0, round(255 * (100 - settings.brightness) / 100)))
            tint = QColor(colors["base"])
            tint.setAlpha(70)
            painter.fillRect(self.rect(), tint)
        elif settings.decorations:
            gradient = QLinearGradient(0, 0, self.width(), self.height())
            gradient.setColorAt(0, QColor(colors["base"]))
            gradient.setColorAt(1, QColor(colors["soft"]))
            painter.fillRect(self.rect(), gradient)
        if settings.decorations:
            color = QColor(colors["secondary"])
            color.setAlpha(20)
            painter.setPen(Qt.PenStyle.NoPen)
            painter.setBrush(color)
            painter.drawEllipse(QRectF(self.width() - 255, -100, 380, 380))
            painter.drawEllipse(QRectF(150, self.height() - 150, 290, 290))
            color.setAlpha(55)
            for i in range(13):
                x, y = 210 + ((i * 137) % max(1, self.width() - 230)), 25 + ((i * 89) % max(1, self.height() - 50))
                painter.save()
                painter.translate(x, y)
                if settings.theme == "starlight":
                    painter.setPen(QPen(color, 1.5))
                    painter.drawLine(-4, 0, 4, 0)
                    painter.drawLine(0, -4, 0, 4)
                elif settings.theme == "sakura":
                    painter.setBrush(color)
                    painter.rotate(i * 37)
                    painter.drawEllipse(QRectF(-3, -7, 6, 14))
                else:
                    painter.setBrush(Qt.BrushStyle.NoBrush)
                    painter.setPen(QPen(color, 1.5))
                    painter.drawEllipse(QRectF(-5, -5, 10, 10))
                painter.restore()
