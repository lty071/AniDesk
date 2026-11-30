from __future__ import annotations

from PySide6.QtCore import QRectF, QSize, Qt
from PySide6.QtGui import QColor, QPainter
from PySide6.QtWidgets import QBoxLayout, QCheckBox, QFrame, QHBoxLayout, QLabel, QVBoxLayout, QWidget

from .week_board import active_colors


def label(text: str, role: str = "", wrap: bool = True) -> QLabel:
    widget = QLabel(text)
    widget.setTextFormat(Qt.TextFormat.PlainText)
    widget.setWordWrap(wrap)
    if role:
        widget.setObjectName(role)
    return widget


def card(title: str = "") -> tuple[QFrame, QVBoxLayout]:
    frame = QFrame()
    frame.setObjectName("settingsCard")
    layout = QVBoxLayout(frame)
    layout.setContentsMargins(18, 18, 18, 18)
    layout.setSpacing(14)
    if title:
        layout.addWidget(label(title, "sectionTitle"))
    return frame, layout


def preference(title: str, description: str, control: QWidget, compact: bool = False) -> QWidget:
    row = QWidget()
    layout = QHBoxLayout(row)
    layout.setContentsMargins(0, 0 if compact else 7, 0, 0 if compact else 7)
    text = QVBoxLayout()
    text.setSpacing(5)
    text.addWidget(label(title, "sectionTitle"))
    if description:
        text.addWidget(label(description, "muted"))
    layout.addLayout(text, 1)
    layout.addSpacing(14)
    layout.addWidget(control)
    return row


class Switch(QCheckBox):
    def __init__(self, name: str = "") -> None:
        super().__init__()
        self.setAccessibleName(name)
        self.setCursor(Qt.CursorShape.PointingHandCursor)
        self.setFixedSize(54, 34)

    def sizeHint(self):
        return QSize(54, 34)

    def hitButton(self, point):
        return self.rect().contains(point)

    def paintEvent(self, event):
        colors = active_colors()
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        p.setPen(Qt.PenStyle.NoPen)
        p.setBrush(QColor(colors["primary"] if self.isChecked() else colors["border"]))
        p.drawRoundedRect(QRectF(3, 4, 48, 26), 13, 13)
        p.setBrush(QColor("#ffffff"))
        p.drawEllipse(QRectF(28 if self.isChecked() else 6, 7, 20, 20))
        if self.hasFocus():
            p.setPen(QColor(colors["text"]))
            p.setBrush(Qt.BrushStyle.NoBrush)
            p.drawRoundedRect(QRectF(1, 1, 52, 32), 15, 15)


class ResponsiveColumns(QWidget):
    """Stack cards vertically when a narrow window cannot fit two columns."""

    def __init__(self, left: QWidget, right: QWidget, breakpoint: int = 920, ratio=(3, 2)):
        super().__init__()
        self.breakpoint = breakpoint
        self.columns = QBoxLayout(QBoxLayout.Direction.LeftToRight, self)
        self.columns.setContentsMargins(0, 0, 0, 0)
        self.columns.setSpacing(16)
        self.columns.addWidget(left, ratio[0])
        self.columns.addWidget(right, ratio[1])

    def resizeEvent(self, event):
        self.columns.setDirection(QBoxLayout.Direction.TopToBottom if self.width() < self.breakpoint
                                  else QBoxLayout.Direction.LeftToRight)
        super().resizeEvent(event)
