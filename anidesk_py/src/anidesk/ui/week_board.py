from __future__ import annotations

from datetime import datetime, timedelta

from PySide6.QtCore import QRectF, QSize, Qt, Signal
from PySide6.QtGui import QColor, QFont, QPainter, QPainterPath, QPen, QPixmap
from PySide6.QtWidgets import QApplication, QAbstractButton, QFrame, QHBoxLayout, QLabel, QScrollArea, QSizePolicy, QVBoxLayout, QWidget

from anidesk.services.appearance import Appearance, THEMES
from anidesk.services.weekly import WeekEntry
from .common import anime_pixmap


def active_colors():
    app = QApplication.instance()
    return (app.property("anideskColors") if app else None) or THEMES[Appearance().theme]


def draw_cover(painter: QPainter, rect: QRectF, picture: QPixmap, title: str = "") -> None:
    colors = active_colors()
    painter.save()
    path = QPainterPath()
    path.addRoundedRect(rect, 8, 8)
    painter.setClipPath(path)
    painter.fillRect(rect, QColor(colors["soft"]))
    if not picture.isNull():
        factor = max(rect.width() / picture.width(), rect.height() / picture.height())
        width, height = rect.width() / factor, rect.height() / factor
        source = QRectF((picture.width() - width) / 2, (picture.height() - height) / 2, width, height)
        painter.drawPixmap(rect, picture, source)
    else:
        painter.setPen(QColor(colors["muted"]))
        font = QFont(painter.font())
        font.setPixelSize(12)
        painter.setFont(font)
        painter.drawText(rect, Qt.AlignmentFlag.AlignCenter, "暂无封面")
    painter.restore()


class CoverView(QWidget):
    def __init__(self) -> None:
        super().__init__()
        self.picture = QPixmap()
        self.setMinimumHeight(150)
        self.setMaximumHeight(230)

    def set_picture(self, picture: QPixmap) -> None:
        self.picture = picture
        self.update()

    def paintEvent(self, event) -> None:
        painter = QPainter(self)
        painter.setRenderHints(QPainter.RenderHint.Antialiasing | QPainter.RenderHint.SmoothPixmapTransform)
        draw_cover(painter, QRectF(self.rect()), self.picture)


class EpisodeCard(QAbstractButton):
    def __init__(self, entry: WeekEntry, item, covers, now: datetime) -> None:
        super().__init__()
        self.entry = entry
        self.title = item.anime.title_cn or item.anime.title_native
        self.picture = anime_pixmap(item.anime, covers)
        self.now = now
        self.setCheckable(True)
        self.setCursor(Qt.CursorShape.PointingHandCursor)
        self.setFocusPolicy(Qt.FocusPolicy.StrongFocus)
        self.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Fixed)
        self.setMinimumWidth(112)
        self.setFixedHeight(244)
        episode = "预计 · bangumi-data" if entry.estimated else f"第 {entry.episode} 集" if entry.episode else "手动时间"
        timing = f"{entry.air_at:%Y-%m-%d %H:%M} · {episode}" if entry.air_at else "时间待定 · Bangumi 星期参考（不代表本周一定更新）"
        self.setToolTip(f"{self.title}\n{timing}")
        self.setAccessibleName(f"{self.title}，{timing}")

    def paintEvent(self, event) -> None:
        colors = active_colors()
        painter = QPainter(self)
        painter.setRenderHints(QPainter.RenderHint.Antialiasing | QPainter.RenderHint.SmoothPixmapTransform)
        highlight = self.isChecked() or self.hasFocus()
        painter.setPen(QPen(QColor(colors["primary"] if highlight else colors["border"]), 2 if highlight else 1))
        painter.setBrush(QColor(colors["surface"]))
        painter.drawRoundedRect(QRectF(self.rect()).adjusted(1, 1, -1, -1), 10, 10)
        draw_cover(painter, QRectF(8, 8, self.width() - 16, 110), self.picture, self.title)
        font = QFont(self.font())
        font.setPixelSize(max(12, self.font().pixelSize()))
        painter.setFont(font)
        painter.setPen(QColor(colors["text"]))
        painter.drawText(QRectF(10, 123, self.width() - 20, 23), Qt.AlignmentFlag.AlignVCenter, self.entry.air_at.strftime("%H:%M") if self.entry.air_at else "时间待定")
        font.setBold(True)
        painter.setFont(font)
        painter.drawText(QRectF(10, 150, self.width() - 20, 44), Qt.TextFlag.TextWordWrap, self.title)
        font.setBold(False)
        font.setPixelSize(12)
        painter.setFont(font)
        painter.setPen(QColor(colors["muted"]))
        episode = "预计 · bangumi-data" if self.entry.estimated else f"第 {self.entry.episode} 集" if self.entry.episode else "手动时间"
        if self.entry.air_at is None:
            episode = "Bangumi 星期参考"
        painter.drawText(QRectF(10, 194, self.width() - 20, 20), Qt.AlignmentFlag.AlignVCenter, episode)
        painter.setPen(QColor(colors["primary"] if colors["dark"] else colors["text"]))
        state = "仅供参考" if self.entry.air_at is None else "时间已到" if self.entry.air_at <= self.now else "预计更新"
        painter.drawText(QRectF(10, 216, self.width() - 20, 18), Qt.AlignmentFlag.AlignVCenter, state)


class WeekBoard(QWidget):
    entry_selected = Signal(object)

    def __init__(self, covers) -> None:
        super().__init__()
        self.covers = covers
        self.entries: list[WeekEntry] = []
        self.cards: dict[str, EpisodeCard] = {}
        self._signature = None
        self.selected_key: str | None = None
        self.scroll = QScrollArea()
        self.scroll.setWidgetResizable(True)
        self.columns = QWidget()
        self.columns.setMinimumWidth(868)
        self.columns_layout = QHBoxLayout(self.columns)
        self.columns_layout.setContentsMargins(0, 0, 4, 4)
        self.columns_layout.setSpacing(8)
        self.scroll.setWidget(self.columns)
        layout = QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.addWidget(self.scroll)

    def set_entries(self, entries, items, start, now) -> None:
        self.entries = entries
        signature = (start, now.date(), tuple((entry.key, items[entry.anime_id].anime.title_cn,
                                             items[entry.anime_id].anime.title_native,
                                             items[entry.anime_id].anime.cover_url,
                                             items[entry.anime_id].anime.cover_data) for entry in entries))
        if signature == self._signature:
            for card in self.cards.values():
                card.now = now
                card.update()
            return
        self._signature = signature
        offset = self.scroll.verticalScrollBar().value()
        while self.columns_layout.count():
            old = self.columns_layout.takeAt(0).widget()
            if old:
                old.hide()
                old.deleteLater()
        self.cards = {}
        for index in range(7):
            day = start + timedelta(days=index)
            column = QFrame()
            column.setObjectName("dayColumn")
            column.setMinimumWidth(112)
            column_layout = QVBoxLayout(column)
            column_layout.setContentsMargins(5, 10, 5, 8)
            column_layout.setSpacing(9)
            header = QLabel(f"周{'一二三四五六日'[index]}\n{day:%d}" + (" · 今天" if day == now.date() else ""))
            header.setMinimumHeight(56)
            header.setAlignment(Qt.AlignmentFlag.AlignCenter)
            header.setObjectName("todayHeading" if day == now.date() else "dayHeading")
            column_layout.addWidget(header)
            daily = [entry for entry in entries if entry.day == day]
            for entry in daily:
                card = EpisodeCard(entry, items[entry.anime_id], self.covers, now)
                card.clicked.connect(lambda checked=False, value=entry: self.entry_selected.emit(value))
                card.setChecked(entry.key == self.selected_key)
                self.cards[entry.key] = card
                column_layout.addWidget(card)
            if not daily:
                empty = QLabel("暂无日程")
                empty.setObjectName("muted")
                empty.setAlignment(Qt.AlignmentFlag.AlignCenter)
                empty.setMinimumHeight(64)
                column_layout.addWidget(empty)
            column_layout.addStretch()
            self.columns_layout.addWidget(column, 1)
        self.scroll.verticalScrollBar().setValue(offset)

    def select_entry(self, key: str | None) -> None:
        self.selected_key = key
        for current, card in self.cards.items():
            card.setChecked(current == key)
            card.update()

    def refresh_covers(self, items, anime_ids) -> None:
        for card in self.cards.values():
            if card.entry.anime_id in anime_ids:
                card.picture = anime_pixmap(items[card.entry.anime_id].anime, self.covers)
                card.update()
