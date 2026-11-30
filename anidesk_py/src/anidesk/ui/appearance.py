from __future__ import annotations

from dataclasses import replace
from pathlib import Path

from PySide6.QtCore import QSize, QTimer, Qt
from PySide6.QtGui import QColor, QIcon, QPainter, QPixmap
from PySide6.QtWidgets import (
    QButtonGroup, QCheckBox, QColorDialog, QComboBox, QFileDialog, QFormLayout,
    QGroupBox, QHBoxLayout, QLabel, QMessageBox, QPushButton, QScrollArea,
    QSlider, QTabWidget, QVBoxLayout, QWidget, QToolButton,
)

from anidesk.services.appearance import Appearance, THEMES
from .theme import ThemeManager
from .sidebar import SidebarSettings
from .layouts import card, label, preference, ResponsiveColumns, Switch
from .appearance_preview import AppearancePreview, theme_thumbnail


class AppearancePanel(QWidget):
    def __init__(self, theme: ThemeManager) -> None:
        super().__init__()
        self.theme = theme
        self._syncing = False
        self._pending: Appearance | None = None
        self._preview_timer = QTimer(self)
        self._preview_timer.setSingleShot(True)
        self._preview_timer.setInterval(100)
        self._preview_timer.timeout.connect(self._flush)

        left = QWidget()
        body = QVBoxLayout(left)
        body.setContentsMargins(0, 0, 0, 0)
        body.setSpacing(14)
        presets, presets_layout = card("主题风格")
        presets_layout.setContentsMargins(14, 12, 14, 12)
        presets_layout.setSpacing(6)
        choices = QHBoxLayout()
        self.preset_buttons = {}
        group = QButtonGroup(self)
        for key in ("sakura", "starlight", "soda"):
            preset = THEMES[key]
            button = QToolButton()
            button.setText(preset["name"])
            button.setObjectName("sidebarChoice")
            button.setToolButtonStyle(Qt.ToolButtonStyle.ToolButtonTextUnderIcon)
            button.setIcon(QIcon(theme_thumbnail(preset)))
            button.setIconSize(QSize(126, 52))
            button.setCheckable(True)
            button.setToolTip(preset["description"])
            button.clicked.connect(lambda checked=False, value=key: self._change(theme=value, accent=""))
            group.addButton(button)
            choices.addWidget(button, 1)
            self.preset_buttons[key] = button
        presets_layout.addLayout(choices)
        self.description = label("", "muted")
        self.description.hide()
        body.addWidget(presets)

        basics, basics_layout = card("配色与文字")
        basics_layout.setContentsMargins(14, 12, 14, 12)
        basics_layout.setSpacing(6)
        self.font_size = QComboBox()
        for title, value in (("小 · 12 px", 12), ("标准 · 14 px", 14), ("大 · 16 px", 16)):
            self.font_size.addItem(title, value)
        self.font_size.currentIndexChanged.connect(lambda: self._change(font_size=self.font_size.currentData()))
        basics_layout.addWidget(preference("界面字号", "", self.font_size, compact=True))
        accent = QWidget()
        accent_row = QHBoxLayout(accent)
        accent_row.setContentsMargins(0, 0, 0, 0)
        self.accent_button = QPushButton("选择强调色")
        self.accent_button.clicked.connect(self._choose_accent)
        reset_accent = QPushButton("主题配色")
        reset_accent.clicked.connect(lambda: self._change(accent=""))
        accent_row.addWidget(self.accent_button)
        accent_row.addWidget(reset_accent)
        basics_layout.addWidget(preference("强调色", "", accent, compact=True))
        self.decorations = Switch("主题装饰")
        self.decorations.toggled.connect(lambda value: self._change(decorations=value))
        basics_layout.addWidget(preference("主题装饰", "", self.decorations, compact=True))
        body.addWidget(basics)

        background, background_layout = card("自定义背景")
        background_layout.setContentsMargins(14, 12, 14, 12)
        background_layout.setSpacing(6)
        buttons = QHBoxLayout()
        choose = QPushButton("选择背景图片")
        choose.clicked.connect(self._choose_background)
        self.remove_background = QPushButton("移除背景")
        self.remove_background.clicked.connect(lambda: self._change(background=""))
        buttons.addWidget(choose)
        buttons.addWidget(self.remove_background)
        buttons.addStretch()
        background_layout.addLayout(buttons)
        self.background_info = label("", "muted")
        background_layout.addWidget(self.background_info)
        sliders = QFormLayout()
        sliders.setVerticalSpacing(6)
        self.sliders, self.slider_values = {}, {}
        for key, title, low, high, suffix in (
            ("brightness", "背景亮度", 20, 100, "%"),
            ("softness", "背景柔化", 0, 24, ""),
            ("panel_opacity", "面板不透明度", 65, 100, "%"),
        ):
            slider = QSlider(Qt.Orientation.Horizontal)
            slider.setRange(low, high)
            slider.setAccessibleName(title)
            value_label = label("")
            value_label.setMinimumWidth(44)
            slider.valueChanged.connect(lambda value, name=key: self._change(delayed=True, **{name: value}))
            slider.valueChanged.connect(lambda value, widget=value_label, unit=suffix: widget.setText(f"{value}{unit}"))
            row = QHBoxLayout()
            row.addWidget(slider, 1)
            row.addWidget(value_label)
            sliders.addRow(title, row)
            self.sliders[key], self.slider_values[key] = slider, value_label
        background_layout.addLayout(sliders)
        background_layout.addWidget(label("支持 PNG / JPG / WebP，添加后保存本地副本。", "muted"))
        body.addWidget(background)
        body.addStretch()

        preview_card, preview_layout = card("效果预览")
        self.preview = AppearancePreview(theme)
        preview_layout.addWidget(self.preview, 1)
        preview_layout.addWidget(label("界面元素示例", "sectionTitle"))
        preview_layout.addWidget(label("标题文字与辅助说明", "muted"))
        examples = QHBoxLayout()
        examples.addWidget(QPushButton("普通按钮"))
        primary = QPushButton("主要按钮")
        primary.setObjectName("primary")
        examples.addWidget(primary)
        preview_layout.addLayout(examples)
        preview_layout.addWidget(label("可先预览，满意后应用。", "muted"))
        content = ResponsiveColumns(left, preview_card, breakpoint=960)
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setWidget(content)
        scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)

        self.status = label("", "pageDescription")
        self.apply_button = QPushButton("应用外观")
        self.apply_button.setObjectName("primary")
        self.apply_button.clicked.connect(self._apply)
        self.revert_button = QPushButton("撤销预览")
        self.revert_button.clicked.connect(self._revert)
        defaults = QPushButton("恢复默认")
        defaults.clicked.connect(self._defaults)
        actions = QHBoxLayout()
        actions.addWidget(defaults)
        actions.addStretch()
        actions.addWidget(self.revert_button)
        actions.addWidget(self.apply_button)
        layout = QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        self.sections = QTabWidget()
        self.sections.addTab(scroll, "主题与背景")
        self.sidebar_settings = SidebarSettings(theme, self._change, self._flush)
        sidebar_scroll = QScrollArea()
        sidebar_scroll.setWidgetResizable(True)
        sidebar_scroll.setWidget(self.sidebar_settings)
        self.sections.addTab(sidebar_scroll, "侧栏图片")
        layout.addWidget(self.sections, 1)
        layout.addWidget(self.status)
        layout.addLayout(actions)
        theme.changed.connect(self._sync)
        theme.saved.connect(lambda: self._sync(theme.current))
        self._sync(theme.current)

    def _change(self, delayed: bool = False, **changes) -> None:
        if self._syncing:
            return
        self._pending = replace(self._pending or self.theme.current, **changes)
        if delayed:
            self.revert_button.setEnabled(self._pending != self.theme.committed)
            self._preview_timer.start()
        else:
            self._flush()

    def _flush(self) -> None:
        self._preview_timer.stop()
        if self._pending is not None:
            value, self._pending = self._pending, None
            self.theme.preview(value)

    def _sync(self, settings: Appearance) -> None:
        self._syncing = True
        try:
            self.preset_buttons[settings.theme].setChecked(True)
            self.description.setText(THEMES[settings.theme]["description"])
            self.font_size.setCurrentIndex(self.font_size.findData(settings.font_size))
            self.accent_button.setText(f"强调色 {settings.accent}" if settings.accent else "选择强调色")
            self.decorations.setChecked(settings.decorations)
            has_background = bool(settings.background)
            self.remove_background.setEnabled(has_background)
            self.background_info.setText("已使用本地背景副本" if has_background else "当前使用主题背景")
            for key, slider in self.sliders.items():
                value = getattr(settings, key)
                slider.setValue(value)
                self.slider_values[key].setText(f"{value}{'' if key == 'softness' else '%'}")
                slider.setEnabled(has_background or key == "panel_opacity")
            dirty = settings != self.theme.committed
            # Keep Apply usable when a slider preview is still queued.
            self.revert_button.setEnabled(dirty)
            self.status.setText("正在预览 · 点击“应用外观”保存，重启后继续使用。" if dirty else
                                "外观已就绪 · 修改即时预览，点击“应用外观”保存。")
            if self.theme.store.warning:
                self.status.setText(self.theme.store.warning)
        finally:
            self._syncing = False

    def _apply(self) -> None:
        self._flush()
        try:
            self.theme.apply()
            self.status.setText("外观已保存，下次启动会自动恢复。")
        except OSError as error:
            QMessageBox.warning(self, "外观未保存", f"无法写入外观设置：{error}")

    def _revert(self) -> None:
        self._preview_timer.stop()
        self._pending = None
        self.theme.revert()

    def _defaults(self) -> None:
        self._preview_timer.stop()
        self._pending = None
        self.theme.preview(Appearance())

    def _choose_accent(self) -> None:
        self._flush()
        color = QColorDialog.getColor(QColor(self.theme.current.accent or THEMES[self.theme.current.theme]["primary"]),
                                      self, "选择强调色", QColorDialog.ColorDialogOption.DontUseNativeDialog)
        if color.isValid():
            self._change(accent=color.name())

    def _choose_background(self) -> None:
        filename, _ = QFileDialog.getOpenFileName(self, "选择背景图片", "", "图片 (*.png *.jpg *.jpeg *.webp)")
        if filename:
            self._flush()
            try:
                self.theme.import_background(Path(filename))
            except (OSError, ValueError) as error:
                QMessageBox.warning(self, "无法使用背景", str(error))
