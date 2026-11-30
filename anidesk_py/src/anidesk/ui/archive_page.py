from __future__ import annotations

from datetime import date
from itertools import groupby

from PySide6.QtCore import QDate, Qt, Signal
from PySide6.QtWidgets import (QDateEdit, QDialog, QDoubleSpinBox, QFileDialog, QHBoxLayout, QInputDialog, QLineEdit,
    QMenu, QMessageBox, QPushButton, QScrollArea, QTableWidget, QTableWidgetItem, QVBoxLayout, QWidget)

from .common import anime_pixmap, configure_table, id_item, selected_id
from .gallery import PosterCard, PosterGallery
from .layouts import card, label
from .note_editor import NoteEditor
from .week_board import CoverView


class ArchivePage(QWidget):
    search_requested = Signal(str)
    search_add_requested = Signal(str)
    manual_add_requested = Signal(object)
    edit_requested = Signal(str, str, str)
    rating_requested = Signal(str, object)
    restore_requested = Signal(str)
    delete_requested = Signal(str)
    def __init__(self, covers):
        super().__init__()
        self.covers = covers
        self.items, self.search_items = {}, {}
        self.editor_anime_id = None
        self.writer = None
        self._date_baseline = ""
        self._date_pending = None
        self._rating_pending = None
        outer = QVBoxLayout(self)
        top = QHBoxLayout()
        headings = QVBoxLayout()
        headings.addWidget(label("已看仓库", "pageTitle"))
        headings.addWidget(label("看过的故事，留下一页回忆。", "pageDescription"))
        top.addLayout(headings, 1)
        search = QPushButton("搜索添加")
        search.clicked.connect(self._show_search)
        manual = QPushButton("＋ 手动添加")
        manual.setObjectName("primary")
        manual.clicked.connect(self._manual)
        top.addWidget(search)
        top.addWidget(manual)
        outer.addLayout(top)
        self.gallery = PosterGallery()
        self.gallery.selected.connect(self._select)
        self.gallery.activated.connect(self._open_note)
        self.detail, detail = card()
        self.detail.setFixedWidth(300)
        self.cover = CoverView()
        self.cover.setMaximumHeight(185)
        detail.addWidget(self.cover)
        self.editor_title = label("选择一部作品", "sectionTitle")
        detail.addWidget(self.editor_title)
        detail.addWidget(label("看完日期", "sectionTitle"))
        self.finished_editor = QDateEdit(QDate.currentDate())
        self.finished_editor.setCalendarPopup(True)
        self.finished_editor.setDisplayFormat("yyyy-MM-dd")
        detail.addWidget(self.finished_editor)
        self.save_editor = QPushButton("保存日期")
        self.save_editor.clicked.connect(self._save_editor)
        detail.addWidget(self.save_editor)
        detail.addWidget(label("我的评分 · 10 分制", "sectionTitle"))
        rating_row = QHBoxLayout()
        self.rating = QDoubleSpinBox()
        self.rating.setRange(-0.1, 10.0)
        self.rating.setDecimals(1)
        self.rating.setSingleStep(0.1)
        self.rating.setSpecialValueText("未评分")
        self.rating.setValue(-0.1)
        clear_rating = QPushButton("清空")
        clear_rating.clicked.connect(lambda: self.rating.setValue(-0.1))
        self.save_rating = QPushButton("保存评分")
        self.save_rating.clicked.connect(self._save_rating)
        rating_row.addWidget(self.rating, 1)
        rating_row.addWidget(clear_rating)
        rating_row.addWidget(self.save_rating)
        detail.addLayout(rating_row)
        detail.addWidget(label("观后感", "sectionTitle"))
        self.note_summary = label("在独立页面写下完整的感想。", "muted")
        detail.addWidget(self.note_summary)
        self.write_button = QPushButton("写长篇感想")
        self.write_button.setObjectName("primary")
        self.write_button.clicked.connect(lambda: self._open_note(self.editor_anime_id))
        detail.addWidget(self.write_button)
        detail.addWidget(label("支持全屏写作 · 不限短评字数", "muted"))
        detail.addSpacing(12)
        actions = QHBoxLayout()
        self.menu_actions = []
        for title, callback in (("恢复追更", self._restore), ("删除记录", self._delete)):
            button = QPushButton(title)
            button.clicked.connect(callback)
            self.menu_actions.append(button)
            actions.addWidget(button)
        detail.addLayout(actions)
        detail.addStretch()
        self.detail_scroll = QScrollArea()
        self.detail_scroll.setFixedWidth(310)
        self.detail_scroll.setWidgetResizable(True)
        self.detail_scroll.setWidget(self.detail)
        self.detail_scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        content = QHBoxLayout()
        content.setSpacing(16)
        content.addWidget(self.gallery, 1)
        content.addWidget(self.detail_scroll)
        outer.addLayout(content, 1)
        self._build_search()
        self._load_editor()

    def _build_search(self):
        self.search_dialog = QDialog(self)
        self.search_dialog.setWindowTitle("搜索并加入已看仓库")
        self.search_dialog.resize(800, 580)
        layout = QVBoxLayout(self.search_dialog)
        layout.addWidget(label("找回看过的故事", "pageTitle"))
        row = QHBoxLayout()
        self.query = QLineEdit()
        self.query.setPlaceholderText("输入番剧名称，搜索 Bangumi")
        search = QPushButton("搜索")
        search.setObjectName("primary")
        search.clicked.connect(self._search)
        self.query.returnPressed.connect(self._search)
        row.addWidget(self.query, 1)
        row.addWidget(search)
        layout.addLayout(row)
        self.search_status = label("输入名称后搜索，选择结果加入仓库。", "muted")
        layout.addWidget(self.search_status)
        self.search_table = QTableWidget(0, 3)
        self.search_table.setHorizontalHeaderLabels(["搜索结果", "原名", "首播日期"])
        configure_table(self.search_table)
        layout.addWidget(self.search_table, 1)
        add = QPushButton("将选中作品加入仓库")
        add.setObjectName("primary")
        add.clicked.connect(self._add_search)
        layout.addWidget(add)

    def _show_search(self):
        self.search_dialog.show()
        self.search_dialog.raise_()
        self.query.setFocus()

    def _search(self):
        query = self.query.text().strip()
        if query:
            self.search_status.setText("正在搜索…")
            self.search_requested.emit(query)

    def set_search_results(self, items):
        self.search_items = {item.id: item for item in items}
        self.search_table.setRowCount(len(items))
        for row, anime in enumerate(items):
            self.search_table.setRowHeight(row, 68)
            self.search_table.setItem(row, 0, id_item(anime, self.covers))
            self.search_table.setItem(row, 1, QTableWidgetItem(anime.title_native))
            self.search_table.setItem(row, 2, QTableWidgetItem(anime.start_date or "未知"))
        self.search_status.setText(f"找到 {len(items)} 部作品" if items else "没有找到匹配作品，可以换个名称或手动添加。")

    def _add_search(self):
        anime_id = selected_id(self.search_table)
        if anime_id:
            if anime_id in self.items:
                QMessageBox.information(self, "已在仓库", "这部作品已经在仓库中，可直接编辑感想。")
                return
            self.search_add_requested.emit(anime_id)
            self.search_dialog.hide()

    def set_items(self, items):
        retained = self.editor_anime_id
        current_date = self.finished_editor.date().toString("yyyy-MM-dd")
        unsaved_date = current_date != self._date_baseline
        self.items = {item.anime.id: item for item in items}
        ordered = sorted(items, key=lambda item: (item.archive.finished_at, item.anime.id), reverse=True)
        groups = []
        for month, records in groupby(ordered, key=lambda item: item.archive.finished_at[:7]):
            title = f"{month[:4]}年 {month[5:]}月" if len(month) == 7 else "未填写日期"
            tiles = [PosterCard(item.anime, self.covers, f"看完 {item.archive.finished_at}",
                               item.archive.note[:180] or "还没有写下感想", "阅读全文 / 编辑" if item.archive.note else "写长篇感想", score=item.archive.rating) for item in records]
            groups.append((title, tiles))
        self.gallery.set_groups(groups)
        self.editor_anime_id = retained if retained in self.items else (ordered[0].anime.id if ordered else None)
        self._load_editor()
        if unsaved_date and retained == self.editor_anime_id:
            self.finished_editor.setDate(QDate.fromString(current_date, "yyyy-MM-dd"))

    def _selected(self):
        return self.items.get(self.editor_anime_id)

    def _select(self, anime_id):
        if anime_id == self.editor_anime_id:
            self.gallery.select(anime_id)
            return
        if self._selected() and self.finished_editor.date().toString("yyyy-MM-dd") != self._date_baseline:
            choice = QMessageBox.question(self, "日期未保存", "当前看完日期尚未保存，放弃日期修改并切换作品？")
            if choice != QMessageBox.StandardButton.Yes:
                self.gallery.select(self.editor_anime_id)
                return
        self.editor_anime_id = anime_id
        self._load_editor()

    def _load_editor(self):
        item = self._selected()
        self.gallery.select(self.editor_anime_id)
        self.save_editor.setEnabled(bool(item) and self._date_pending is None)
        self.rating.setEnabled(bool(item))
        self.save_rating.setEnabled(bool(item) and self._rating_pending is None)
        self.rating.setValue(item.archive.rating if item and item.archive.rating is not None else -0.1)
        self.write_button.setEnabled(bool(item))
        for action in self.menu_actions:
            action.setEnabled(bool(item))
        if not item:
            self.editor_title.setText("选择一部作品")
            self.note_summary.setText("添加作品后，在这里打开完整感想。")
            self.cover.picture = type(self.cover.picture)()
            self.cover.update()
            self._date_baseline = self.finished_editor.date().toString("yyyy-MM-dd")
            return
        self.editor_title.setText(item.anime.title_cn or item.anime.title_native)
        self.cover.set_picture(anime_pixmap(item.anime, self.covers))
        self._date_baseline = item.archive.finished_at
        self.finished_editor.setDate(QDate.fromString(item.archive.finished_at, "yyyy-MM-dd"))
        summary = " ".join(item.archive.note[:70].split())
        self.note_summary.setText((summary + ("…" if len(item.archive.note) > 70 else "")) or "还没有感想。把喜欢的情节和自己的感受完整记下来。")
        self.write_button.setText("阅读全文 / 编辑感想" if item.archive.note else "写长篇感想")

    def _open_note(self, anime_id):
        if anime_id not in self.items:
            return
        self._select(anime_id)
        if self.editor_anime_id != anime_id:
            return
        if self.writer and self.writer.isVisible():
            self.writer.raise_()
            return
        if self.writer:
            self.writer.deleteLater()
        self.writer = NoteEditor(self.items[anime_id], self.window())
        self.writer.finished_date.setDate(self.finished_editor.date())
        self.writer.save_requested.connect(self.edit_requested)
        self.writer.showMaximized()

    def _save_editor(self):
        item = self._selected()
        if item and self._date_pending is None:
            self._date_pending = item.anime.id
            self.save_editor.setEnabled(False)
            self.edit_requested.emit(item.anime.id, self.finished_editor.date().toString("yyyy-MM-dd"), item.archive.note)

    def _save_rating(self):
        if self.editor_anime_id and self._rating_pending is None:
            self._rating_pending = self.editor_anime_id
            self.save_rating.setEnabled(False)
            self.rating_requested.emit(self.editor_anime_id, None if self.rating.value() < 0 else self.rating.value())

    def rating_result(self):
        self._rating_pending = None
        self.save_rating.setEnabled(self._selected() is not None)

    def save_result(self, anime_id, finished, note, success):
        if self._date_pending == anime_id:
            self._date_pending = None
            self.save_editor.setEnabled(self._selected() is not None)
        if success and self.editor_anime_id == anime_id:
            self._date_baseline = finished
        if self.writer and self.writer.anime_id == anime_id and self.writer.pending is not None:
            if success:
                self.writer.saved(finished, note)
            else:
                self.writer.failed()

    def _manual(self):
        title, ok = QInputDialog.getText(self, "手动添加", "中文名")
        if not ok or not title.strip(): return
        native, ok = QInputDialog.getText(self, "手动添加", "原名（可留空）")
        if not ok: return
        finished, ok = QInputDialog.getText(self, "手动添加", "看完日期 YYYY-MM-DD", text=date.today().isoformat())
        if not ok: return
        cover_path, _ = QFileDialog.getOpenFileName(self, "选择本地封面（可取消）", "", "图片 (*.png *.jpg *.jpeg *.webp)")
        self.manual_add_requested.emit({"title_cn": title.strip(), "title_native": native.strip(), "finished_at": finished.strip(), "note": "", "cover_path": cover_path})

    def _restore(self):
        item = self._selected()
        if not item:
            return
        if QMessageBox.question(self, "恢复追更", "恢复追更会移除这条仓库记录，包括看完日期和感想。确定继续？") == QMessageBox.StandardButton.Yes:
            self.restore_requested.emit(self.editor_anime_id)

    def _delete(self):
        item = self._selected()
        if item and QMessageBox.question(self, "删除仓库记录", f"确定删除《{item.anime.title_cn}》的仓库记录及完整感想？") == QMessageBox.StandardButton.Yes:
            self.delete_requested.emit(item.anime.id)

    def resizeEvent(self, event):
        self.detail_scroll.setFixedWidth(245 if self.width() < 960 else 310)
        self.detail.setFixedWidth(self.detail_scroll.width() - 10)
        super().resizeEvent(event)
