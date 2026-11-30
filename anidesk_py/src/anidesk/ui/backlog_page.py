from datetime import date

from PySide6.QtCore import Qt, Signal
from PySide6.QtWidgets import (QWidget, QVBoxLayout, QHBoxLayout, QPushButton, QSpinBox,
    QDialog, QLineEdit, QFormLayout, QFileDialog, QDialogButtonBox, QTableWidget,
    QTableWidgetItem, QInputDialog, QMessageBox, QScrollArea, QMenu)

from .common import anime_pixmap, configure_table, id_item, selected_id
from .gallery import PosterCard, PosterGallery
from .layouts import card, label
from .week_board import CoverView


class BacklogPage(QWidget):
    search_requested = Signal(str)
    add_requested = Signal(object)
    manual_requested = Signal(object)
    progress_requested = Signal(str, int)
    archive_requested = Signal(str, str)
    remove_requested = Signal(str)
    browser_requested = Signal()

    open_requested = Signal(str)
    open_direct_requested = Signal(str)
    link_requested = Signal(str, str, str, bool)
    link_default_requested = Signal(object)
    link_delete_requested = Signal(str)
    link_move_requested = Signal(str, int)

    def __init__(self, covers):
        super().__init__()
        self.covers = covers
        self.items = {}
        self.selected_id = None
        self.pending = False
        outer = QVBoxLayout(self)
        top = QHBoxLayout()
        headings = QVBoxLayout()
        headings.addWidget(label("补番列表", "pageTitle"))
        headings.addWidget(label("不赶放送，按自己的节奏继续。", "pageDescription"))
        top.addLayout(headings, 1)
        browser = QPushButton("连接浏览器")
        browser.clicked.connect(self.browser_requested)
        top.addWidget(browser)
        search = QPushButton("搜索老番")
        search.clicked.connect(self._show_search)
        manual = QPushButton("＋ 手动添加")
        manual.setObjectName("primary")
        manual.clicked.connect(self._manual)
        top.addWidget(search)
        top.addWidget(manual)
        outer.addLayout(top)
        self.caption = label("从想看的故事开始，观看进度保存在本机。", "muted")
        outer.addWidget(self.caption)
        self.gallery = PosterGallery()
        self.gallery.selected.connect(self._select)
        self.gallery.activated.connect(self._select)
        detail, body = card()
        detail.setMinimumWidth(255)
        self.cover = CoverView()
        body.addWidget(self.cover)
        self.title = label("选择一部作品", "sectionTitle")
        body.addWidget(self.title)
        body.addWidget(label("已看至", "sectionTitle"))
        self.progress = QSpinBox()
        self.progress.setRange(0, 100000)
        self.progress.setPrefix("第 ")
        self.progress.setSuffix(" 集")
        self.progress.setSpecialValueText("尚未开始")
        body.addWidget(self.progress)
        actions = QHBoxLayout()
        self.save = QPushButton("保存进度")
        self.save.clicked.connect(lambda: self._save_progress(self.progress.value()))
        self.next = QPushButton("看完下一集 +1")
        self.next.setObjectName("primary")
        self.next.clicked.connect(lambda: self._save_progress(min(100000, self.progress.value() + 1)))
        actions.addWidget(self.save)
        actions.addWidget(self.next)
        body.addLayout(actions)
        body.addWidget(label("0 表示尚未开始。进度可随时向前或向后调整。", "muted"))
        self.last_watch = label("尚无浏览器观看记录", "muted")
        body.addWidget(self.last_watch)
        self.resume = QPushButton("打开上次观看地址")
        self.resume.clicked.connect(lambda: self.open_requested.emit(self._selected().last_watched_url) if self._selected() else None)
        body.addWidget(self.resume)
        body.addWidget(label("播放地址", "sectionTitle"))
        self.link_caption = label("尚未添加地址", "muted")
        body.addWidget(self.link_caption)
        actions = QHBoxLayout()
        self.open_button = QPushButton("打开地址")
        self.open_button.clicked.connect(self._open)
        actions.addWidget(self.open_button, 1)
        more = QPushButton("更多")
        menu = QMenu(more)
        self.menu_actions = []
        for title, callback in (("直接打开地址", self._open_direct), ("添加地址", self._add_link), ("设为默认", self._default_link),
                                ("地址上移", self._move_link), ("删除地址", self._delete_link)):
            action = menu.addAction(title)
            action.triggered.connect(callback)
            self.menu_actions.append(action)
        more.setMenu(menu)
        actions.addWidget(more)
        body.addLayout(actions)
        body.addStretch()
        self.finish = QPushButton("已看完，移入已看仓库")
        self.finish.clicked.connect(self._archive)
        body.addWidget(self.finish)
        body.addWidget(label("由你确认看完，再记录评分和感想。", "muted"))
        self.remove = QPushButton("从补番列表移除")
        self.remove.clicked.connect(self._remove)
        body.addWidget(self.remove)
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFixedWidth(320)
        scroll.setWidget(detail)
        content = QHBoxLayout()
        content.addWidget(self.gallery, 1)
        content.addWidget(scroll)
        outer.addLayout(content, 1)
        self._build_search()
        self._load()

    def set_items(self, items):
        previous = self._selected()
        edited = self.progress.value() if previous and not self.pending and self.progress.value() != previous.watched_episode else None
        self.items = {item.anime.id: item for item in items}
        tiles = [PosterCard(item.anime, self.covers,
            f"已看至第 {item.watched_episode} 集" if item.watched_episode else "尚未开始",
            item.anime.title_native or "按自己的节奏观看", "继续观看 / 管理进度") for item in items]
        self.gallery.set_groups([("", tiles)])
        if self.selected_id not in self.items:
            self.selected_id = next(iter(self.items), None)
        self.caption.setText(f"{len(items)} 部待续的故事 · 观看进度保存在本机")
        self.pending = False
        self._load()
        if edited is not None and self.selected_id == previous.anime.id:
            self.progress.setValue(edited)

    def _select(self, anime_id):
        if self.pending:
            return
        self.selected_id = anime_id
        self._load()

    def refresh_covers(self, anime_ids):
        for anime_id in anime_ids:
            item = self.items.get(anime_id)
            tile = self.gallery.cards.get(anime_id)
            if item and tile:
                tile.picture = anime_pixmap(item.anime, self.covers)
                tile.update()
                if anime_id == self.selected_id:
                    self.cover.set_picture(tile.picture)

    def _load(self):
        item = self.items.get(self.selected_id)
        self.gallery.select(self.selected_id)
        for control in (self.progress, self.save, self.next, self.finish, self.remove):
            control.setEnabled(bool(item) and not self.pending)
        self.open_button.setEnabled(bool(item and item.links))
        self.resume.setEnabled(bool(item and item.last_watched_url))
        if item and item.last_watched_url:
            seconds = int(item.last_position_seconds)
            state = "已看完" if item.last_watch_completed else f"看到 {seconds // 60:02d}:{seconds % 60:02d} · 未标记看完"
            self.last_watch.setText(f"上次观看第 {item.last_watched_episode} 集 · {state}")
        else:
            self.last_watch.setText("尚无浏览器观看记录")
        for action in self.menu_actions:
            action.setEnabled(bool(item))
        default = next((link for link in item.links if link.is_default), item.links[0] if item and item.links else None) if item else None
        self.link_caption.setText(default.name if default else "尚未添加地址")
        self.title.setText(item.anime.title_cn if item else "选择一部作品")
        if item:
            self.progress.setValue(item.watched_episode)
            self.cover.set_picture(anime_pixmap(item.anime, self.covers))
        else:
            self.cover.set_picture(type(self.cover.picture)())

    def _selected(self):
        return self.items.get(self.selected_id)

    def _choose_link(self, item, title):
        if not item.links:
            QMessageBox.information(self, "播放地址", "该作品尚未添加播放地址。")
            return None
        links = sorted(item.links, key=lambda link: (not link.is_default, link.sort_order))
        labels = [f"{'★ ' if link.is_default else ''}{link.name} · {link.url}" for link in links]
        choice, ok = QInputDialog.getItem(self, title, "播放地址", labels, 0, False)
        return links[labels.index(choice)] if ok else None

    def _open(self):
        item = self._selected()
        if not item: return
        link = self._choose_link(item, "打开播放地址")
        if link: self.open_requested.emit(link.url)

    def _open_direct(self):
        item = self._selected()
        if item:
            link = self._choose_link(item, "直接打开播放地址")
            if link:
                self.open_direct_requested.emit(link.url)

    def _add_link(self):
        item = self._selected()
        if not item: return
        url, ok = QInputDialog.getText(self, "添加播放地址", "HTTP/HTTPS 地址")
        if not ok or not url.strip(): return
        name, ok = QInputDialog.getText(self, "地址名称", "名称", text="默认地址" if not item.links else "播放地址")
        if ok: self.link_requested.emit(item.anime.id, name.strip(), url.strip(), not item.links)

    def _default_link(self):
        item = self._selected()
        if item:
            link = self._choose_link(item, "设为默认地址")
            if link: self.link_default_requested.emit(link)

    def _move_link(self):
        item = self._selected()
        if item:
            link = self._choose_link(item, "上移播放地址")
            if link: self.link_move_requested.emit(link.id, -1)

    def _delete_link(self):
        item = self._selected()
        if item:
            link = self._choose_link(item, "删除播放地址")
            if link and QMessageBox.question(self, "删除地址", f"确定删除“{link.name}”？") == QMessageBox.StandardButton.Yes:
                self.link_delete_requested.emit(link.id)

    def failed(self):
        self.pending = False
        self._load()

    def _save_progress(self, value):
        if self.selected_id and not self.pending:
            self.pending = True
            self._load()
            self.progress_requested.emit(self.selected_id, value)

    def _archive(self):
        if not self.selected_id:
            return
        finished, ok = QInputDialog.getText(self, "移入已看仓库", "看完日期 YYYY-MM-DD", text=date.today().isoformat())
        if ok:
            self.archive_requested.emit(self.selected_id, finished.strip())

    def _remove(self):
        if self.selected_id and QMessageBox.question(self, "移除补番", "移除作品及其观看进度？") == QMessageBox.StandardButton.Yes:
            self.remove_requested.emit(self.selected_id)

    def _build_search(self):
        self.search_dialog = QDialog(self)
        self.search_dialog.setWindowTitle("搜索老番 · Bangumi")
        self.search_dialog.resize(800, 580)
        layout = QVBoxLayout(self.search_dialog)
        layout.addWidget(label("找一部想慢慢看的动画", "pageTitle"))
        row = QHBoxLayout()
        self.query = QLineEdit()
        self.query.setPlaceholderText("输入名称搜索 Bangumi，不限季度")
        button = QPushButton("搜索")
        button.clicked.connect(self._search)
        self.query.returnPressed.connect(self._search)
        row.addWidget(self.query, 1)
        row.addWidget(button)
        layout.addLayout(row)
        self.search_status = label("搜索后选择作品；找不到时可以手动添加。", "muted")
        layout.addWidget(self.search_status)
        self.search_table = QTableWidget(0, 3)
        self.search_table.setHorizontalHeaderLabels(["作品", "原名", "首播日期"])
        configure_table(self.search_table)
        layout.addWidget(self.search_table)
        add = QPushButton("加入补番列表")
        add.setObjectName("primary")
        add.clicked.connect(self._add)
        layout.addWidget(add)
        self.search_items = {}

    def _show_search(self):
        self.search_dialog.show()
        self.query.setFocus()

    def _search(self):
        if self.query.text().strip():
            self.search_status.setText("正在搜索…")
            self.search_requested.emit(self.query.text().strip())

    def set_search_results(self, items):
        self.search_items = {item.id: item for item in items}
        self.search_table.setRowCount(len(items))
        for row, anime in enumerate(items):
            self.search_table.setRowHeight(row, 68)
            for column, cell in enumerate((id_item(anime, self.covers), QTableWidgetItem(anime.title_native), QTableWidgetItem(anime.start_date))):
                self.search_table.setItem(row, column, cell)
        self.search_status.setText(f"找到 {len(items)} 部作品" if items else "没有找到作品，可以手动添加。")

    def _add(self):
        anime = self.search_items.get(selected_id(self.search_table))
        if anime:
            self.add_requested.emit(anime)
            self.search_dialog.hide()

    def _manual(self):
        dialog = QDialog(self)
        dialog.setWindowTitle("手动添加补番")
        dialog.resize(480, 260)
        form = QFormLayout(dialog)
        title, native = QLineEdit(), QLineEdit()
        form.addRow("名称（必填）", title)
        form.addRow("原名（选填）", native)
        cover = QPushButton("选择封面（不选则使用默认封面）")
        chosen = {"path": ""}
        def choose():
            path, _ = QFileDialog.getOpenFileName(dialog, "选择封面", "", "图片 (*.png *.jpg *.jpeg *.webp)")
            if path:
                chosen["path"] = path
                cover.setText("已选择封面 · 点击更换")
        cover.clicked.connect(choose)
        form.addRow("封面", cover)
        buttons = QDialogButtonBox(QDialogButtonBox.StandardButton.Ok | QDialogButtonBox.StandardButton.Cancel)
        buttons.button(QDialogButtonBox.StandardButton.Ok).setEnabled(False)
        title.textChanged.connect(lambda text: buttons.button(QDialogButtonBox.StandardButton.Ok).setEnabled(bool(text.strip())))
        buttons.accepted.connect(dialog.accept)
        buttons.rejected.connect(dialog.reject)
        form.addRow(buttons)
        if dialog.exec():
            self.manual_requested.emit({"title_cn": title.text().strip(), "title_native": native.text().strip(), "cover_path": chosen["path"]})
