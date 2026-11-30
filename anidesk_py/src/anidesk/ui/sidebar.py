from __future__ import annotations

from dataclasses import replace
from pathlib import Path

from PySide6.QtCore import QRectF, QSize, Qt
from PySide6.QtGui import QColor, QIcon, QImage, QLinearGradient, QPainter, QPixmap
from PySide6.QtWidgets import (QButtonGroup, QCheckBox, QComboBox, QFileDialog, QFormLayout,
                               QFrame, QHBoxLayout, QLabel, QMessageBox, QPushButton, QSlider,
                               QToolButton, QVBoxLayout, QWidget)

from anidesk.services.appearance import Appearance, SIDEBAR_IMAGES, THEMES
from .layouts import card, label, preference, ResponsiveColumns, Switch
from .theme import ThemeManager


class SidebarFrame(QFrame):
    """Sidebar artwork is decorative; all navigation remains real child controls."""
    def __init__(self, theme: ThemeManager | None, preview: bool = False) -> None:
        super().__init__()
        self.theme = theme
        self.preview_mode = preview
        self.settings = theme.current if theme else Appearance()
        self.picture = QImage()
        self.setObjectName("sidebarPreview" if preview else "sidebar")
        if theme:
            theme.changed.connect(self._changed)
            self._changed(theme.current)

    def _changed(self, settings: Appearance) -> None:
        self.settings = settings
        self.picture = self.theme.sidebar_image(settings)
        self.update()

    def paintEvent(self, event) -> None:
        colors = THEMES[self.settings.theme]
        painter = QPainter(self)
        painter.setRenderHints(QPainter.RenderHint.Antialiasing | QPainter.RenderHint.SmoothPixmapTransform)
        painter.fillRect(self.rect(), QColor(colors["sidebar"]))
        top = 122 if self.preview_mode else 258
        footer = 30 if self.preview_mode else 88
        area = QRectF(0, top, self.width(), max(1, self.height() - top - footer))
        if not self.picture.isNull():
            factor = max(area.width() / self.picture.width(), area.height() / self.picture.height()) * self.settings.sidebar_zoom / 100
            width, height = area.width() / factor, area.height() / factor
            position = {"top": 0, "center": .5, "bottom": 1}[self.settings.sidebar_position]
            source = QRectF((self.picture.width() - width) / 2, (self.picture.height() - height) * position, width, height)
            painter.drawImage(area, self.picture, source)
            if self.settings.sidebar_fade:
                gradient = QLinearGradient(0, top, 0, top + min(110, area.height() / 3))
                solid = QColor(colors["sidebar"])
                clear = QColor(solid)
                clear.setAlpha(0)
                gradient.setColorAt(0, solid)
                gradient.setColorAt(1, clear)
                painter.fillRect(area, gradient)
        if self.preview_mode:
            painter.setPen(QColor(colors["text"]))
            font = painter.font()
            font.setPixelSize(13)
            font.setBold(True)
            painter.setFont(font)
            painter.drawText(14, 26, "AniDesk")
            font.setPixelSize(11)
            font.setBold(False)
            painter.setFont(font)
            for index, name in enumerate(("本季番剧", "我的追更", "已看仓库")):
                if index == 1:
                    painter.fillRect(7, 62, self.width() - 14, 24, QColor(colors["soft"]))
                painter.drawText(18, 54 + index * 27, name)
            painter.drawText(18, self.height() - 11, "设置")


class SidebarSettings(QWidget):
    def __init__(self, theme: ThemeManager, change, flush) -> None:
        super().__init__()
        self.theme, self.change, self.flush = theme, change, flush
        self._syncing = False
        outer = QVBoxLayout(self)
        outer.setContentsMargins(0, 0, 0, 0)
        left = QWidget()
        body = QVBoxLayout(left)
        body.setContentsMargins(0, 0, 0, 0)
        body.setSpacing(16)
        gallery_card, controls = card("选择侧栏图片")
        controls.setContentsMargins(14, 12, 14, 12)
        controls.setSpacing(8)
        self.source = QComboBox()
        for title, value in (("系统内置", "builtin"), ("我的图片", "custom"), ("不显示图片", "none")):
            self.source.addItem(title, value)
        self.source.currentIndexChanged.connect(lambda: self._change(sidebar_source=self.source.currentData()))
        controls.addWidget(self.source)
        gallery = QHBoxLayout()
        self.buttons = {}
        group = QButtonGroup(self)
        self._gallery_group = group
        for key, title in SIDEBAR_IMAGES.items():
            button = QToolButton()
            button.setObjectName("sidebarChoice")
            button.setText(title)
            button.setCheckable(True)
            button.setToolButtonStyle(Qt.ToolButtonStyle.ToolButtonTextUnderIcon)
            picture = theme.sidebar_image(replace(theme.current, sidebar_source="builtin", sidebar_builtin=key))
            thumbnail = QPixmap(110, 154)
            thumbnail.fill(Qt.GlobalColor.transparent)
            if not picture.isNull():
                painter = QPainter(thumbnail)
                painter.setRenderHint(QPainter.RenderHint.SmoothPixmapTransform)
                height = min(picture.height(), picture.width() * 1.4)
                painter.drawImage(QRectF(0, 0, 110, 154), picture,
                                  QRectF(0, picture.height() - height, picture.width(), height))
                painter.end()
            button.setIcon(QIcon(thumbnail))
            button.setIconSize(QSize(110, 138))
            button.clicked.connect(lambda checked=False, name=key: self._change(sidebar_source="builtin", sidebar_builtin=name))
            group.addButton(button)
            self.buttons[key] = button
            gallery.addWidget(button, 1)
        controls.addLayout(gallery)
        self.add_button = QPushButton("添加本地图片")
        self.add_button.clicked.connect(self._import)
        controls.addWidget(preference("使用自己的图片", "支持 PNG / JPG / WebP", self.add_button, compact=True))
        self.image_info = label("", "muted")
        controls.addWidget(self.image_info)
        body.addWidget(gallery_card)
        adjustment, controls = card("画面调整")
        controls.setContentsMargins(14, 12, 14, 12)
        controls.setSpacing(8)
        self.position = QComboBox()
        for title, value in (("顶部", "top"), ("居中", "center"), ("底部", "bottom")):
            self.position.addItem(title, value)
        self.position.currentIndexChanged.connect(lambda: self._change(sidebar_position=self.position.currentData()))
        controls.addWidget(preference("画面位置", "", self.position, compact=True))
        zoom_row = QHBoxLayout()
        zoom_row.addWidget(label("缩放"))
        self.zoom = QSlider(Qt.Orientation.Horizontal)
        self.zoom.setRange(100, 180)
        self.zoom.setAccessibleName("侧栏图片缩放")
        self.zoom_value = label("")
        self.zoom_value.setMinimumWidth(48)
        self.zoom.valueChanged.connect(lambda value: self._change(delayed=True, sidebar_zoom=value))
        self.zoom.valueChanged.connect(lambda value: self.zoom_value.setText(f"{value}%"))
        zoom_row.addWidget(self.zoom, 1)
        zoom_row.addWidget(self.zoom_value)
        controls.addLayout(zoom_row)
        self.fade = Switch("顶部渐隐")
        self.fade.toggled.connect(lambda value: self._change(sidebar_fade=value))
        controls.addWidget(preference("顶部渐隐", "让插画自然融入侧栏", self.fade, compact=True))
        reset = QPushButton("恢复默认侧栏")
        reset.clicked.connect(lambda: self._change(sidebar_source="builtin", sidebar_builtin="sea", sidebar_position="bottom", sidebar_zoom=100, sidebar_fade=True))
        controls.addWidget(reset, alignment=Qt.AlignmentFlag.AlignLeft)
        body.addWidget(adjustment)
        body.addStretch()
        preview_card, preview_layout = card("侧栏效果预览")
        self.preview = SidebarFrame(theme, preview=True)
        self.preview.setFixedSize(154, 454)
        preview_layout.addWidget(self.preview, alignment=Qt.AlignmentFlag.AlignHCenter)
        preview_layout.addWidget(label("图片随窗口自动裁切。", "muted"))
        preview_layout.addWidget(label("修改即时预览，点击“应用外观”保存。", "muted"))
        preview_layout.addStretch()
        outer.addWidget(ResponsiveColumns(left, preview_card, breakpoint=900))
        theme.changed.connect(self._sync)
        self._sync(theme.current)

    def _change(self, **values) -> None:
        if not self._syncing:
            self.change(**values)

    def _sync(self, value: Appearance) -> None:
        self._syncing = True
        try:
            self.source.setCurrentIndex(self.source.findData(value.sidebar_source))
            self._gallery_group.setExclusive(False)
            for key, button in self.buttons.items():
                button.setChecked(value.sidebar_source == "builtin" and value.sidebar_builtin == key)
            self._gallery_group.setExclusive(True)
            self.position.setCurrentIndex(self.position.findData(value.sidebar_position))
            self.zoom.setValue(value.sidebar_zoom)
            self.zoom_value.setText(f"{value.sidebar_zoom}%")
            self.fade.setChecked(value.sidebar_fade)
            self.image_info.setText("已添加本地图片，可在上方切换到“我的图片”。" if value.sidebar_custom else "尚未添加自己的图片。")
        finally:
            self._syncing = False

    def _import(self) -> None:
        filename, _ = QFileDialog.getOpenFileName(self, "添加侧栏图片", "", "图片 (*.png *.jpg *.jpeg *.webp)")
        if filename:
            self.flush()
            try:
                self.theme.import_sidebar(Path(filename))
            except (OSError, ValueError) as error:
                QMessageBox.warning(self, "无法使用侧栏图片", str(error))
