from __future__ import annotations

from PySide6.QtCore import QRectF, Qt, Signal
from PySide6.QtGui import QColor, QFont, QPainter, QPen
from PySide6.QtWidgets import QAbstractButton, QGridLayout, QScrollArea, QSizePolicy, QWidget

from .common import anime_pixmap
from .layouts import label
from .week_board import active_colors, draw_cover


class PosterCard(QAbstractButton):
    action_requested = Signal(str)

    def __init__(self, anime, covers, metadata: str, description: str, action: str, score=None):
        super().__init__()
        self.anime = anime
        self.score = score
        self.picture = anime_pixmap(anime, covers)
        self.metadata, self.description, self.action = metadata, description, action
        self.setCheckable(True)
        self.setFocusPolicy(Qt.FocusPolicy.StrongFocus)
        self.setCursor(Qt.CursorShape.PointingHandCursor)
        self.setMinimumWidth(180)
        self.setFixedHeight(354)
        self.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Fixed)
        self.setAccessibleName(f"{anime.title_cn or anime.title_native}，{metadata}，{action}")
        self.setToolTip(f"{anime.title_cn or anime.title_native}\n{metadata}\n{description[:180]}\n点击查看详情；双击{action}")

    def paintEvent(self, event):
        c = active_colors()
        p = QPainter(self)
        p.setRenderHints(QPainter.RenderHint.Antialiasing | QPainter.RenderHint.SmoothPixmapTransform)
        selected = self.isChecked() or self.hasFocus()
        p.setPen(QPen(QColor(c["primary"] if selected else c["border"]), 2 if selected else 1))
        p.setBrush(QColor(c["surface"]))
        p.drawRoundedRect(QRectF(self.rect()).adjusted(1, 1, -1, -1), 12, 12)
        draw_cover(p, QRectF(9, 9, self.width() - 18, 192), self.picture)
        if self.score is not None:
            p.setPen(Qt.PenStyle.NoPen)
            p.setBrush(QColor(c["surface"]))
            p.drawRoundedRect(QRectF(self.width() - 70, 18, 50, 34), 9, 9)
            score_font = QFont(self.font())
            score_font.setPixelSize(20)
            score_font.setBold(True)
            p.setFont(score_font)
            p.setPen(QColor(c["text"]))
            p.drawText(QRectF(self.width() - 70, 18, 50, 34), Qt.AlignmentFlag.AlignCenter, f"{self.score:.1f}")
        font = QFont(self.font())
        font.setPixelSize(max(14, self.font().pixelSize()) + 1)
        font.setBold(True)
        p.setFont(font)
        p.setPen(QColor(c["text"]))
        title = p.fontMetrics().elidedText(self.anime.title_cn or self.anime.title_native, Qt.TextElideMode.ElideRight, self.width() - 28)
        p.drawText(QRectF(14, 207, self.width() - 28, 27), Qt.AlignmentFlag.AlignVCenter, title)
        font.setBold(False)
        font.setPixelSize(max(12, self.font().pixelSize() - 1))
        p.setFont(font)
        p.setPen(QColor(c["muted"]))
        p.drawText(QRectF(14, 240, self.width() - 28, 23), Qt.AlignmentFlag.AlignVCenter,
                   p.fontMetrics().elidedText(self.metadata, Qt.TextElideMode.ElideRight, self.width() - 28))
        p.drawText(QRectF(14, 270, self.width() - 28, 23), Qt.AlignmentFlag.AlignVCenter,
                   p.fontMetrics().elidedText(" ".join(self.description.split()), Qt.TextElideMode.ElideRight, self.width() - 28))
        p.setPen(Qt.PenStyle.NoPen)
        p.setBrush(QColor(c["soft"]))
        p.drawRoundedRect(QRectF(12, 307, self.width() - 24, 34), 7, 7)
        p.setPen(QColor(c["text"]))
        p.drawText(QRectF(12, 307, self.width() - 24, 34), Qt.AlignmentFlag.AlignCenter, self.action)

    def mouseReleaseEvent(self, event):
        activate = event.button() == Qt.MouseButton.LeftButton and self.rect().contains(event.position().toPoint()) and event.position().y() >= 307
        super().mouseReleaseEvent(event)
        if activate:
            self.action_requested.emit(self.anime.id)

    def mouseDoubleClickEvent(self, event):
        if event.button() == Qt.MouseButton.LeftButton:
            self.action_requested.emit(self.anime.id)
        super().mouseDoubleClickEvent(event)


class PosterGallery(QScrollArea):
    selected = Signal(str)
    activated = Signal(str)

    def __init__(self):
        super().__init__()
        self.setWidgetResizable(True)
        self.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        self.content = QWidget()
        self.grid = QGridLayout(self.content)
        self.grid.setContentsMargins(0, 0, 8, 8)
        self.grid.setSpacing(14)
        self.grid.setAlignment(Qt.AlignmentFlag.AlignTop)
        self.setWidget(self.content)
        self.cards = {}
        self.groups = []
        self._columns = 0

    def set_groups(self, groups, reuse=False):
        offset = self.verticalScrollBar().value()
        while self.grid.count():
            widget = self.grid.takeAt(0).widget()
            if widget:
                widget.hide()
                if not reuse or not isinstance(widget, PosterCard):
                    widget.deleteLater()
        self.cards = {}
        self.groups = []
        for title, cards in groups:
            heading = label(title, "sectionTitle") if title else None
            self.groups.append((heading, cards))
            for item in cards:
                self.cards[item.anime.id] = item
                if not item.property("galleryConnected"):
                    item.clicked.connect(lambda checked=False, value=item.anime.id: self.selected.emit(value))
                    item.action_requested.connect(self.activated)
                    item.setProperty("galleryConnected", True)
        if not self.cards:
            self.groups = [(label("这里还没有作品。添加作品后，就能在这里浏览和记录。", "muted"), [])]
        self._reflow(force=True)
        self.verticalScrollBar().setValue(offset)

    def select(self, anime_id):
        for key, item in self.cards.items():
            item.setChecked(key == anime_id)

    def _reflow(self, force=False):
        columns = max(1, min(4, self.viewport().width() // 225))
        if columns == self._columns and not force:
            return
        for column in range(max(columns, self._columns)):
            self.grid.setColumnStretch(column, 0)
        self._columns = columns
        while self.grid.count():
            self.grid.takeAt(0)
        row = 0
        for heading, cards in self.groups:
            if heading:
                self.grid.addWidget(heading, row, 0, 1, columns)
                row += 1
            for i, item in enumerate(cards):
                self.grid.addWidget(item, row + i // columns, i % columns)
                item.show()
            row += (len(cards) + columns - 1) // columns
        for column in range(columns):
            self.grid.setColumnStretch(column, 1)

    def resizeEvent(self, event):
        super().resizeEvent(event)
        self._reflow()
