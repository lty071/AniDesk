from __future__ import annotations

from PySide6.QtCore import QRectF, Qt
from PySide6.QtGui import QColor, QFont, QPainter, QPen, QPixmap

from .theme import ThemeBackground
from .week_board import draw_cover


def theme_thumbnail(colors):
    pixmap = QPixmap(170, 86)
    pixmap.fill(QColor(colors["base"]))
    p = QPainter(pixmap)
    p.setRenderHint(QPainter.RenderHint.Antialiasing)
    p.fillRect(0, 0, 36, 86, QColor(colors["sidebar"]))
    p.setPen(Qt.PenStyle.NoPen)
    for y in (15, 32, 49):
        p.setBrush(QColor(colors["primary"] if y == 32 else colors["border"]))
        p.drawRoundedRect(QRectF(6, y, 24, 7), 3, 3)
    for x in (46, 86, 126):
        p.setBrush(QColor(colors["surface"]))
        p.drawRoundedRect(QRectF(x, 12, 32, 62), 4, 4)
        p.setBrush(QColor(colors["soft"]))
        p.drawRoundedRect(QRectF(x + 4, 16, 24, 32), 3, 3)
        p.setBrush(QColor(colors["primary"]))
        p.drawRoundedRect(QRectF(x + 4, 56, 20, 4), 2, 2)
    p.end()
    return pixmap


class AppearancePreview(ThemeBackground):
    """Draw a theme sample using the same palette, image and background renderer."""

    def __init__(self, theme):
        super().__init__(theme)
        self.setMinimumSize(300, 290)
        self.setMaximumHeight(420)

    def paintEvent(self, event):
        super().paintEvent(event)
        c = self.theme.app.property("anideskColors")
        p = QPainter(self)
        p.setRenderHints(QPainter.RenderHint.Antialiasing | QPainter.RenderHint.SmoothPixmapTransform)
        # Scale a single logical preview, keeping it readable in narrow settings.
        scale = min(self.width() / 460, self.height() / 370)
        p.translate((self.width() - 460 * scale) / 2, (self.height() - 370 * scale) / 2)
        p.scale(scale, scale)
        side = QColor(c["sidebar"])
        p.fillRect(QRectF(8, 8, 86, 352), side)
        picture = QPixmap.fromImage(self.theme.sidebar_image())
        if not picture.isNull():
            draw_cover(p, QRectF(10, 150, 82, 182), picture)
        p.setPen(QColor(c["text"]))
        font = QFont("Microsoft YaHei UI")
        font.setPixelSize(12)
        p.setFont(font)
        p.drawText(QRectF(16, 20, 76, 28), "AniDesk")
        for i, text in enumerate(("本季番剧", "我的追更", "已看仓库")):
            p.drawText(QRectF(16, 58 + i * 28, 76, 24), text)
        p.drawText(QRectF(16, 334, 76, 24), "设置")
        font.setPixelSize(17)
        font.setBold(True)
        p.setFont(font)
        p.drawText(QRectF(110, 20, 300, 30), "这周，追点什么？")
        font.setPixelSize(11)
        font.setBold(False)
        p.setFont(font)
        p.drawText(QRectF(110, 52, 300, 22), "我的追更 · 外观示例")
        surface = QColor(c["surface"])
        surface.setAlpha(round(self.theme.current.panel_opacity * 2.55))
        for i in range(5):
            x = 110 + i * 67
            p.setPen(QPen(QColor(c["border"]), 1))
            p.setBrush(surface)
            p.drawRoundedRect(QRectF(x, 86, 60, 256), 7, 7)
            p.setPen(QColor(c["text"]))
            p.drawText(QRectF(x, 96, 60, 24), Qt.AlignmentFlag.AlignCenter, "周" + "一二三四五"[i])
            if not picture.isNull():
                draw_cover(p, QRectF(x + 5, 132, 50, 96), picture)
            p.drawText(QRectF(x, 244, 60, 20), Qt.AlignmentFlag.AlignCenter, "示例作品")
            p.drawText(QRectF(x, 270, 60, 20), Qt.AlignmentFlag.AlignCenter, "20:30")
            p.setBrush(QColor(c["soft"]))
            p.setPen(Qt.PenStyle.NoPen)
            p.drawRoundedRect(QRectF(x + 5, 301, 50, 25), 5, 5)
            p.setPen(QColor(c["text"]))
            p.drawText(QRectF(x + 5, 301, 50, 25), Qt.AlignmentFlag.AlignCenter, "预计更新")
