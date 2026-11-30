from __future__ import annotations

from PySide6.QtCore import Signal
from PySide6.QtGui import QCloseEvent
from PySide6.QtWidgets import QButtonGroup, QFrame, QHBoxLayout, QLabel, QMainWindow, QPushButton, QStackedWidget, QVBoxLayout

from anidesk import __version__
from anidesk.services.covers import CoverCache
from anidesk.services.appearance import THEMES
from .pages import ArchivePage, FollowingPage, SeasonPage, SettingsPage
from .theme import ThemeBackground, ThemeManager
from .sidebar import SidebarFrame
from .backlog_page import BacklogPage


class MainWindow(QMainWindow):
    hidden_to_tray = Signal()

    def __init__(self, covers: CoverCache, theme: ThemeManager | None = None) -> None:
        super().__init__()
        self.allow_close = False
        self.setWindowTitle("AniDesk · 桌面追番")
        self.resize(1440, 900)
        self.setMinimumSize(900, 620)
        root = ThemeBackground(theme)
        layout = QHBoxLayout(root)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)
        sidebar = SidebarFrame(theme)
        self.sidebar = sidebar
        sidebar.setFixedWidth(178)
        side_layout = QVBoxLayout(sidebar)
        side_layout.setContentsMargins(16, 22, 16, 18)
        brand = QLabel("AniDesk")
        brand.setObjectName("brand")
        tagline = QLabel("桌面追番")
        tagline.setObjectName("muted")
        side_layout.addWidget(brand)
        side_layout.addWidget(tagline)
        side_layout.addSpacing(24)
        self.stack = QStackedWidget()
        self.season_page = SeasonPage(covers)
        self.following_page = FollowingPage(covers)
        self.archive_page = ArchivePage(covers)
        self.backlog_page = BacklogPage(covers)
        self.settings_page = SettingsPage(theme)
        pages = (
            ("本季番剧", self.season_page),
            ("我的追更", self.following_page),
            ("补番列表", self.backlog_page),
            ("已看仓库", self.archive_page),
            ("设置", self.settings_page),
        )
        group = QButtonGroup(self)
        group.setExclusive(True)
        for index, (label, page) in enumerate(pages):
            button = QPushButton(label)
            button.setCheckable(True)
            button.clicked.connect(lambda checked=False, value=index: self.stack.setCurrentIndex(value))
            group.addButton(button)
            if label == "设置":
                side_layout.addStretch()
            side_layout.addWidget(button)
            self.stack.addWidget(page)
            if index == 1:
                button.setChecked(True)
        self.stack.setCurrentIndex(1)
        version = QLabel(f"v{__version__} · Local First")
        version.setObjectName("muted")
        side_layout.addWidget(version)
        layout.addWidget(sidebar)
        layout.addWidget(self.stack, 1)
        layout.setContentsMargins(0, 0, 0, 0)
        self.stack.setContentsMargins(20, 18, 20, 18)
        self.setCentralWidget(root)
        self.statusBar().showMessage("准备就绪")

    def show_and_activate(self) -> None:
        self.show()
        self.showNormal()
        self.raise_()
        self.activateWindow()

    def closeEvent(self, event: QCloseEvent) -> None:
        if self.allow_close:
            event.accept()
            return
        event.ignore()
        self.hide()
        self.hidden_to_tray.emit()
