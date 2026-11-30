from __future__ import annotations

from PySide6.QtCore import QDate, QTimer, Qt, Signal
from PySide6.QtGui import QKeySequence, QShortcut, QTextCursor, QTextDocument
from PySide6.QtWidgets import QDateEdit, QDialog, QHBoxLayout, QMessageBox, QPushButton, QTextEdit, QVBoxLayout, QSpinBox, QLineEdit, QCheckBox, QWidget, QFileDialog
from pathlib import Path
from .plain_note import PlainNoteEdit
from anidesk.platform.windows import portable_settings

from .layouts import card, label


class NoteEditor(QDialog):
    save_requested = Signal(str, str, str)

    def __init__(self, item, parent=None, settings=None):
        super().__init__(parent)
        self.anime_id = item.anime.id
        self.settings = settings if settings is not None else portable_settings()
        self.setWindowTitle(f"{item.anime.title_cn or item.anime.title_native} · 观后感")
        self.setWindowModality(Qt.WindowModality.WindowModal)
        self.resize(1200, 820)
        self.setMinimumSize(680, 480)
        self.pending = None
        self._close_after_save = False
        self.after_save_close = None
        self._saved = (item.archive.finished_at, item.archive.note)
        self._normal_state = Qt.WindowState.WindowNoState
        outer = QVBoxLayout(self)
        outer.setContentsMargins(24, 18, 24, 14)
        header = QHBoxLayout()
        back = QPushButton("‹  返回仓库")
        back.clicked.connect(self.close)
        header.addWidget(back)
        header.addWidget(label("AniDesk / 观后感", "sectionTitle"))
        header.addStretch()
        header.addWidget(label("字号"))
        self.font_size = QSpinBox()
        self.font_size.setRange(12, 26)
        self.font_size.setSuffix(" px")
        try:
            size = int(self.settings.value("notes/fontSize", 14))
        except (ValueError, TypeError):
            size = 14
        self.font_size.setValue(max(12, min(26, size)))
        header.addWidget(self.font_size)
        self.fullscreen = QPushButton("全屏写作  F11")
        self.fullscreen.clicked.connect(self.toggle_fullscreen)
        self.save_button = QPushButton("保存感想")
        self.save_button.setObjectName("primary")
        self.save_button.clicked.connect(self.save)
        header.addWidget(self.fullscreen)
        header.addWidget(self.save_button)
        outer.addLayout(header)
        sheet, body = card()
        metadata = QHBoxLayout()
        metadata.addWidget(label(f"{item.anime.title_cn or item.anime.title_native} · 观后感", "pageTitle"), 1)
        metadata.addWidget(label("看完日期"))
        self.finished_date = QDateEdit(QDate.fromString(item.archive.finished_at, "yyyy-MM-dd"))
        self.finished_date.setDisplayFormat("yyyy-MM-dd")
        self.finished_date.setCalendarPopup(True)
        metadata.addWidget(self.finished_date)
        body.addLayout(metadata)
        self.text = PlainNoteEdit()
        self.text.setObjectName("longNote")
        self.text.setAcceptRichText(False)
        self.text.setPlaceholderText("写下让你记住的情节、角色和自己的感受……\n\n这里可以保存完整的长篇感想。")
        self.text.setPlainText(item.archive.note)
        self.text.document().setDocumentMargin(24)
        self._font_changed(self.font_size.value(), save=False)
        self.font_size.valueChanged.connect(self._font_changed)
        toolbar = QHBoxLayout()
        for title, callback in (("撤销", self.text.undo), ("重做", self.text.redo),
                                ("剪切", self.text.cut), ("复制", self.text.copy), ("粘贴", self.text.paste)):
            button = QPushButton(title)
            button.clicked.connect(callback)
            toolbar.addWidget(button)
        toolbar.addStretch()
        self.wrap = QCheckBox("自动换行")
        self.wrap.setChecked(True)
        self.wrap.toggled.connect(lambda checked: self.text.setLineWrapMode(QTextEdit.LineWrapMode.WidgetWidth if checked else QTextEdit.LineWrapMode.NoWrap))
        toolbar.addWidget(self.wrap)
        body.addLayout(toolbar)
        tools = QHBoxLayout()
        for title, callback in (("查找 / 替换", self.show_find), ("导入 TXT", self.import_text), ("导出 TXT", self.export_text)):
            button = QPushButton(title)
            button.clicked.connect(callback)
            tools.addWidget(button)
        tools.addStretch()
        body.addLayout(tools)
        self.find_panel = QWidget()
        find_row = QHBoxLayout(self.find_panel)
        find_row.setContentsMargins(0, 0, 0, 0)
        self.find_input, self.replace_input = QLineEdit(), QLineEdit()
        self.find_input.setPlaceholderText("查找文字 · Ctrl+F")
        self.replace_input.setPlaceholderText("替换为")
        find_row.addWidget(self.find_input)
        find_row.addWidget(self.replace_input)
        for title, callback in (("上一个", lambda: self.find_text(True)), ("下一个", self.find_text),
                                ("替换", self.replace_one), ("全部替换", self.replace_all),
                                ("关闭", self.find_panel.hide)):
            button = QPushButton(title)
            button.clicked.connect(callback)
            find_row.addWidget(button)
        self.find_input.returnPressed.connect(self.find_text)
        body.addWidget(self.find_panel)
        self.find_panel.hide()
        body.addWidget(self.text, 1)
        sheet.setMaximumWidth(1280)
        writing_row = QHBoxLayout()
        writing_row.addStretch()
        writing_row.addWidget(sheet, 1)
        writing_row.addStretch()
        outer.addLayout(writing_row, 1)
        footer = QHBoxLayout()
        self.status = label("已保存到本地", "muted")
        self.count = label("", "muted", wrap=False)
        footer.addWidget(self.status, 1)
        footer.addWidget(self.count)
        outer.addLayout(footer)
        self.text.textChanged.connect(self._changed)
        self.text.cursorPositionChanged.connect(self._changed)
        self.finished_date.dateChanged.connect(self._changed)
        QShortcut(QKeySequence.StandardKey.Save, self, activated=self.save)
        QShortcut(QKeySequence("F11"), self, activated=self.toggle_fullscreen)
        QShortcut(QKeySequence("Ctrl+F"), self, activated=self.show_find)
        QShortcut(QKeySequence("Ctrl+H"), self, activated=self.show_find)
        QShortcut(QKeySequence("F3"), self, activated=self.find_text)
        QShortcut(QKeySequence("Shift+F3"), self, activated=lambda: self.find_text(True))
        self._changed()

    def _font_changed(self, size, save=True):
        self.text.setStyleSheet(f"QTextEdit#longNote {{ font-size: {size}px; }}")
        if save:
            self.settings.setValue("notes/fontSize", size)
            self.settings.sync()

    def values(self):
        return self.finished_date.date().toString("yyyy-MM-dd"), self.text.toPlainText()

    @property
    def dirty(self):
        return self.values() != self._saved

    def _changed(self):
        cursor = self.text.textCursor()
        self.count.setText(f"第 {cursor.blockNumber()+1} 行，第 {cursor.positionInBlock()+1} 列 · {len(self.text.toPlainText()):,} 字符 · Tab 缩进两字 · Ctrl+S 保存")
        if self.pending:
            self.status.setText("正在保存…")
        else:
            self.status.setText("有未保存的修改" if self.dirty else "已保存到本地")

    def show_find(self):
        self.find_panel.show()
        selected = self.text.textCursor().selectedText()
        if selected and "\u2029" not in selected:
            self.find_input.setText(selected)
        self.find_input.setFocus()
        self.find_input.selectAll()

    def find_text(self, backwards=False):
        query = self.find_input.text()
        if not query:
            return False
        flags = QTextDocument.FindFlag.FindCaseSensitively
        if backwards:
            flags |= QTextDocument.FindFlag.FindBackward
        original = self.text.textCursor()
        found = self.text.find(query, flags)
        if not found:
            cursor = self.text.textCursor()
            cursor.movePosition(QTextCursor.MoveOperation.End if backwards else QTextCursor.MoveOperation.Start)
            self.text.setTextCursor(cursor)
            found = self.text.find(query, flags)
        if not found:
            self.text.setTextCursor(original)
            self.status.setText("未找到匹配文字")
        return found

    def replace_one(self):
        query = self.find_input.text()
        if not query:
            return
        cursor = self.text.textCursor()
        if cursor.selectedText() != query:
            if not self.find_text():
                return
            cursor = self.text.textCursor()
        cursor.insertText(self.replace_input.text())
        self.find_text()

    def replace_all(self):
        query = self.find_input.text()
        if not query:
            return
        cursor = QTextCursor(self.text.document())
        cursor.beginEditBlock()
        count = 0
        while True:
            found = self.text.document().find(query, cursor, QTextDocument.FindFlag.FindCaseSensitively)
            if found.isNull():
                break
            found.insertText(self.replace_input.text())
            cursor.setPosition(found.position())
            count += 1
        cursor.endEditBlock()
        self.status.setText(f"已替换 {count} 处 · Ctrl+S 保存")

    def import_text(self):
        path, _ = QFileDialog.getOpenFileName(self, "导入感想", "", "文本文件 (*.txt)")
        if not path:
            return
        if self.text.toPlainText() and QMessageBox.question(self, "导入感想", "用文件内容替换当前正文？替换后可撤销。") != QMessageBox.StandardButton.Yes:
            return
        try:
            content = Path(path).read_text(encoding="utf-8-sig")
        except (OSError, UnicodeError) as error:
            QMessageBox.warning(self, "导入失败", f"请使用 UTF-8 文本文件。\n{error}")
            return
        cursor = self.text.textCursor()
        cursor.beginEditBlock()
        cursor.select(QTextCursor.SelectionType.Document)
        cursor.insertText(content)
        cursor.endEditBlock()

    def export_text(self):
        path, _ = QFileDialog.getSaveFileName(self, "导出感想", "感想.txt", "文本文件 (*.txt)")
        if path:
            try:
                Path(path).write_text(self.text.toPlainText(), encoding="utf-8-sig")
            except OSError as error:
                QMessageBox.warning(self, "导出失败", str(error))

    def save(self):
        if self.pending is not None:
            return
        self.pending = self.values()
        self.save_button.setEnabled(False)
        self._changed()
        self.save_requested.emit(self.anime_id, *self.pending)

    def saved(self, finished, note):
        self._saved = (finished, note)
        self.pending = None
        self.save_button.setEnabled(True)
        self._changed()
        close, self._close_after_save = self._close_after_save, False
        callback, self.after_save_close = self.after_save_close, None
        if close and not self.dirty:
            if self.close() and callback:
                QTimer.singleShot(0, callback)

    def failed(self):
        self.pending = None
        self._close_after_save = False
        self.after_save_close = None
        self.save_button.setEnabled(True)
        self.status.setText("保存失败，正文仍保留在这里，请重试。")

    def toggle_fullscreen(self):
        if self.isFullScreen():
            self.setWindowState(self._normal_state)
            self.fullscreen.setText("全屏写作  F11")
        else:
            self._normal_state = self.windowState()
            self.showFullScreen()
            self.fullscreen.setText("退出全屏  F11")

    def reject(self):
        if self.isFullScreen():
            self.toggle_fullscreen()
        else:
            self.close()

    def closeEvent(self, event):
        if self.pending:
            self._close_after_save = True
            event.ignore()
            return
        if self.dirty:
            choice = QMessageBox.question(self, "保存感想", "这篇感想有未保存的修改，是否保存后返回？",
                QMessageBox.StandardButton.Save | QMessageBox.StandardButton.Discard | QMessageBox.StandardButton.Cancel,
                QMessageBox.StandardButton.Save)
            if choice == QMessageBox.StandardButton.Save:
                self._close_after_save = True
                self.save()
                event.ignore()
                return
            if choice != QMessageBox.StandardButton.Discard:
                event.ignore()
                return
        event.accept()
