"""Plain-text editing with persistent two-CJK-character indentation."""
from PySide6.QtCore import Qt
from PySide6.QtGui import QTextCursor
from PySide6.QtWidgets import QTextEdit


class PlainNoteEdit(QTextEdit):
    def keyPressEvent(self, event):
        if event.key() in (Qt.Key.Key_Tab, Qt.Key.Key_Backtab) and not event.modifiers() & (Qt.KeyboardModifier.ControlModifier | Qt.KeyboardModifier.AltModifier):
            self.indent(event.key() == Qt.Key.Key_Backtab or bool(event.modifiers() & Qt.KeyboardModifier.ShiftModifier))
            event.accept()
            return
        super().keyPressEvent(event)

    def indent(self, remove=False):
        cursor = self.textCursor()
        if not cursor.hasSelection() and not remove:
            cursor.insertText("\u3000\u3000")
            return
        start, end = cursor.selectionStart(), cursor.selectionEnd()
        first = self.document().findBlock(start)
        last = self.document().findBlock(max(start, end - 1))
        positions = []
        block = first
        while block.isValid() and block.position() <= last.position():
            positions.append(block.position())
            block = block.next()
        cursor.beginEditBlock()
        for position in reversed(positions):
            cursor.setPosition(position)
            if remove:
                text = cursor.block().text()
                count = 2 if text.startswith("\u3000\u3000") else 1 if text.startswith("\t") else min(len(text) - len(text.lstrip(" ")), 4)
                for _ in range(count):
                    cursor.deleteChar()
            else:
                cursor.insertText("\u3000\u3000")
        cursor.endEditBlock()
