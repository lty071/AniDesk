from __future__ import annotations

from datetime import UTC, date, datetime, timedelta
from dataclasses import replace

from PySide6.QtCore import QDate, QTimer, Qt, Signal
from PySide6.QtWidgets import (
    QCheckBox,
    QButtonGroup,
    QComboBox,
    QDateEdit,
    QFileDialog,
    QFormLayout,
    QFrame,
    QGridLayout,
    QGroupBox,
    QHBoxLayout,
    QInputDialog,
    QLabel,
    QLineEdit,
    QMessageBox,
    QMenu,
    QDialog,
    QPushButton,
    QScrollArea,
    QSpinBox,
    QStackedWidget,
    QTabWidget,
    QTableWidget,
    QTableWidgetItem,
    QTextEdit,
    QVBoxLayout,
    QWidget,
)

from anidesk.domain.models import Anime, AppSettings, ArchivedAnime, FollowedAnime, Season
from anidesk.services.covers import CoverCache
from anidesk.services.schedule import broadcast_weekday, next_airing
from anidesk.services.season import SEASON_LABELS, current_season
from .common import anime_icon, anime_pixmap, configure_table, id_item, local_time, selected_id
from .appearance import AppearancePanel
from .theme import ThemeManager
from .week_board import CoverView, WeekBoard
from anidesk.services.weekly import display_entries, week_start
from .gallery import PosterCard, PosterGallery
from .layouts import ResponsiveColumns, Switch, card, label, preference
from .note_editor import NoteEditor


def page_header(title: str, subtitle: str) -> tuple[QLabel, QLabel]:
    heading = QLabel(title)
    heading.setObjectName("pageTitle")
    description = QLabel(subtitle)
    description.setWordWrap(True)
    description.setObjectName("pageDescription")
    return heading, description


class SeasonPage(QWidget):
    refresh_requested = Signal(int, object)
    follow_requested = Signal(str)

    def __init__(self, covers: CoverCache) -> None:
        super().__init__()
        self.covers = covers
        self.items: dict[str, Anime] = {}
        self._poster_cache = {}
        self._row_cache = {}
        self.following: dict[str, FollowedAnime] = {}
        year, season = current_season()
        self.year = QSpinBox()
        self.year.setRange(1960, 2100)
        self.year.setValue(year)
        self.season = QComboBox()
        for value in Season:
            # Qt converts StrEnum user data to a plain string, so store the
            # serialized value deliberately and restore the enum on read.
            self.season.addItem(SEASON_LABELS[value], value.value)
        self.season.setCurrentIndex(list(Season).index(season))
        refresh = QPushButton("刷新目录")
        refresh.setObjectName("primary")
        refresh.clicked.connect(self._refresh)
        follow = QPushButton("追更选中作品")
        self.follow_button = follow
        follow.clicked.connect(self._follow)
        controls = QHBoxLayout()
        controls.addWidget(QLabel("年份"))
        controls.addWidget(self.year)
        controls.addWidget(QLabel("季度"))
        controls.addWidget(self.season)
        controls.addWidget(refresh)
        controls.addStretch()
        controls.addWidget(follow)
        self.table = QTableWidget(0, 5)
        self.table.setHorizontalHeaderLabels(["作品", "原名", "首播日期", "状态", "每周播出"])
        configure_table(self.table)
        self.table.doubleClicked.connect(self._follow)
        self.gallery = PosterGallery()
        self.gallery.selected.connect(self._select_card)
        self.gallery.activated.connect(self._follow_card)
        self.table.itemSelectionChanged.connect(self._update_detail)
        self.views = QStackedWidget()
        self.views.addWidget(self.gallery)
        self.views.addWidget(self.table)
        view = QPushButton("切换列表")
        view.clicked.connect(lambda: (self.views.setCurrentIndex(1 - self.views.currentIndex()),
                                     view.setText("切换海报" if self.views.currentIndex() else "切换列表")))
        controls.insertWidget(6, view)
        self.detail, detail = card()
        self.detail.setFixedWidth(285)
        self.detail_cover = CoverView()
        self.detail_title = label("选择一部作品", "pageTitle")
        self.detail_meta = label("点击海报查看作品信息。", "muted")
        self.detail_summary = label("", "muted")
        self.detail_follow = QPushButton("开始追更")
        self.detail_follow.setObjectName("primary")
        self.detail_follow.clicked.connect(self._follow)
        detail.addWidget(self.detail_cover)
        detail.addWidget(self.detail_title)
        detail.addWidget(self.detail_meta)
        detail.addWidget(self.detail_summary)
        detail.addStretch()
        detail.addWidget(self.detail_follow)
        self.detail_scroll = QScrollArea()
        self.detail_scroll.setWidgetResizable(True)
        self.detail_scroll.setFixedWidth(295)
        self.detail_scroll.setWidget(self.detail)
        self.detail_scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        content = QHBoxLayout()
        content.setSpacing(16)
        content.addWidget(self.views, 1)
        content.addWidget(self.detail_scroll)
        heading, description = page_header("本季番剧", "把这个季节，加入你的追更清单。网络失败时仍可浏览缓存。")
        layout = QVBoxLayout(self)
        layout.addWidget(heading)
        layout.addWidget(description)
        layout.addLayout(controls)
        searchbar = QHBoxLayout()
        self.search = QLineEdit()
        self.search.setPlaceholderText("搜索当前季度番剧（中文名 / 原名）")
        self.search.setAccessibleName("搜索当前季度番剧")
        self.search.setClearButtonEnabled(True)
        self.search_count = QLabel()
        searchbar.addWidget(self.search, 1)
        searchbar.addWidget(self.search_count)
        layout.addLayout(searchbar)
        layout.addLayout(content, 1)
        self.search.textChanged.connect(self._filter_items)
        self.year.valueChanged.connect(self._change_quarter)
        self.season.currentIndexChanged.connect(self._change_quarter)
        self._update_detail()
        self._schedule_timer = QTimer(self)
        self._schedule_timer.setInterval(60_000)
        self._schedule_timer.timeout.connect(self._refresh_weekdays)
        self._schedule_timer.start()

    def selected_season(self) -> Season:
        return Season(str(self.season.currentData()))

    def set_items(self, items: list[Anime]) -> None:
        for poster in self._poster_cache.values():
            poster.hide()
            poster.deleteLater()
        self.items = {item.id: item for item in items}
        self._poster_cache = {anime.id: PosterCard(anime, self.covers, f"首播 {anime.start_date or '未知'}", "", "追更") for anime in items}
        self._row_cache = {anime.id: anime_icon(anime, self.covers) for anime in items}
        self._filter_items()

    def _change_quarter(self) -> None:
        self.search.blockSignals(True)
        self.search.clear()
        self.search.blockSignals(False)
        self.set_items([])
        self._refresh()

    def _filter_items(self) -> None:
        query = self.search.text().strip().casefold()
        items = [item for item in self.items.values()
                 if not query or query in item.title_cn.casefold() or query in item.title_native.casefold()]
        self.search_count.setText(f"找到 {len(items)} 部 / 本季共 {len(self.items)} 部" if items or not query
                                  else f"当前季度未找到匹配作品 / 本季共 {len(self.items)} 部")
        retained = selected_id(self.table)
        self.table.blockSignals(True)
        self.table.setUpdatesEnabled(False)
        self.gallery.setUpdatesEnabled(False)
        self.table.clearSelection()
        self.table.setRowCount(len(items))
        for row, anime in enumerate(items):
            self.table.setRowHeight(row, 78)
            cell = QTableWidgetItem(self._row_cache[anime.id], anime.title_cn or anime.title_native)
            cell.setData(Qt.ItemDataRole.UserRole, anime.id)
            self.table.setItem(row, 0, cell)
            for column, text in enumerate((anime.title_native, anime.start_date or "未知", anime.status.value, ""), 1):
                self.table.setItem(row, column, QTableWidgetItem(text))
        self.gallery.set_groups([("", [self._poster_cache[anime.id] for anime in items])], reuse=True)
        if items:
            self.table.selectRow(next((i for i, anime in enumerate(items) if anime.id == retained), 0))
        self.table.blockSignals(False)
        self._refresh_weekdays()
        self.table.setUpdatesEnabled(True)
        self.gallery.setUpdatesEnabled(True)

    def set_following(self, items: list[FollowedAnime]) -> None:
        self.following = {item.anime.id: item for item in items}
        self._refresh_weekdays()

    def _refresh_weekdays(self) -> None:
        now = datetime.now(UTC)
        for row in range(self.table.rowCount()):
            cell = self.table.item(row, 0)
            anime_id = str(cell.data(Qt.ItemDataRole.UserRole)) if cell else ""
            anime = self.items.get(anime_id)
            if anime is None:
                continue
            followed = self.following.get(anime_id)
            weekday = broadcast_weekday(
                anime,
                followed.schedules if followed else (),
                followed.follow.manual_air_at if followed else None,
                current_time=now,
            )
            self.table.item(row, 4).setText(weekday)
            if followed and followed.schedule_note and not followed.schedules and not followed.follow.manual_air_at:
                weekday = followed.schedule_note
                self.table.item(row, 4).setText(weekday)
            tile = self.gallery.cards.get(anime_id)
            if tile:
                tile.description = weekday
                tile.action = "已追更" if followed else "+ 追更"
                tile.update()
        self._update_detail()

    def refresh_covers(self, anime_ids: list[str]) -> None:
        changed = set(anime_ids)
        if not changed:
            return
        for anime_id in changed:
            anime = self.items.get(anime_id)
            if anime is not None:
                self._row_cache[anime_id] = anime_icon(anime, self.covers)
                self._poster_cache[anime_id].picture = anime_pixmap(anime, self.covers)
        for row in range(self.table.rowCount()):
            cell = self.table.item(row, 0)
            anime_id = str(cell.data(Qt.ItemDataRole.UserRole)) if cell else ""
            anime = self.items.get(anime_id)
            if anime_id in changed and anime is not None:
                cell.setIcon(self._row_cache[anime_id])
                tile = self.gallery.cards.get(anime_id)
                if tile:
                    tile.update()
        self._update_detail()

    def _select_card(self, anime_id):
        for row in range(self.table.rowCount()):
            if self.table.item(row, 0).data(Qt.ItemDataRole.UserRole) == anime_id:
                self.table.selectRow(row)
                break

    def _follow_card(self, anime_id):
        self._select_card(anime_id)
        self._follow()

    def _update_detail(self):
        anime_id = selected_id(self.table)
        self.gallery.select(anime_id)
        anime = self.items.get(anime_id)
        self.detail_follow.setEnabled(bool(anime and anime_id not in self.following))
        self.follow_button.setEnabled(bool(anime and anime_id not in self.following))
        self.detail_follow.setText("已加入追更" if anime_id in self.following else "开始追更")
        if not anime:
            self.detail_title.setText("选择一部作品")
            self.detail_meta.setText("点击海报查看作品信息。")
            self.detail_summary.clear()
            self.detail_cover.set_picture(anime_pixmap(Anime("", None, None, "", "")))
            return
        self.detail_title.setText(anime.title_cn or anime.title_native)
        self.detail_cover.set_picture(anime_pixmap(anime, self.covers))
        followed = self.following.get(anime_id)
        weekday = broadcast_weekday(anime, followed.schedules if followed else (),
                                    followed.follow.manual_air_at if followed else None, current_time=datetime.now(UTC))
        statuses = {"upcoming": "尚未首播", "airing": "放送中（估计）", "finished": "已完结（估计）", "unknown": "未知"}
        self.detail_meta.setText(f"原名  {anime.title_native or '暂无'}\n\n首播  {anime.start_date or '未知'}\n\n每周播出  {weekday}\n\n状态  {statuses.get(anime.status.value, '未知')}")
        self.detail_summary.setText(" ".join(anime.summary.split())[:400] or "暂无作品简介。")

    def resizeEvent(self, event):
        self.detail_scroll.setFixedWidth(245 if self.width() < 960 else 295)
        self.detail.setFixedWidth(self.detail_scroll.width() - 10)
        super().resizeEvent(event)

    def _refresh(self) -> None:
        self.refresh_requested.emit(self.year.value(), self.selected_season())

    def _follow(self) -> None:
        anime_id = selected_id(self.table)
        if anime_id and anime_id not in self.following:
            self.follow_requested.emit(anime_id)


class FollowingPage(QWidget):
    sync_requested = Signal(str)
    sync_all_requested = Signal()
    candidate_requested = Signal(str)
    link_requested = Signal(str, str, str, bool)
    link_default_requested = Signal(object)
    link_delete_requested = Signal(str)
    link_move_requested = Signal(str, int)
    follow_changed = Signal(str, object)
    archive_requested = Signal(str, str, str)
    unfollow_requested = Signal(str)
    open_requested = Signal(str)
    open_direct_requested = Signal(str)

    def __init__(self, covers: CoverCache) -> None:
        super().__init__()
        self.covers = covers
        self.items: dict[str, FollowedAnime] = {}
        self._entry = None
        self._populating = False
        self.week_start = week_start(date.today())
        self._tracking_current_week = True
        self._detail_requested = None
        self.table = QTableWidget(0, 5)
        self.table.setHorizontalHeaderLabels(["作品", "下一集", "每周播出", "默认地址", "匹配"])
        configure_table(self.table)
        self.board = WeekBoard(covers)
        self.board.entry_selected.connect(self._calendar_selected)
        self.views = QStackedWidget()
        self.views.addWidget(self.board)
        self.views.addWidget(self.table)
        self.detail = QFrame()
        self.detail.setObjectName("workDetail")
        self.detail.setFixedWidth(248)
        detail_layout = QVBoxLayout(self.detail)
        detail_layout.setContentsMargins(12, 12, 12, 12)
        self.detail_cover = CoverView()
        self.detail_title = QLabel("选择一部作品")
        self.detail_title.setObjectName("sectionTitle")
        self.detail_title.setWordWrap(True)
        self.detail_time = QLabel("点击日历卡片查看播出时间和播放地址。")
        self.detail_time.setObjectName("muted")
        self.detail_time.setWordWrap(True)
        self.detail_summary = QLabel()
        self.detail_summary.setWordWrap(True)
        self.detail_summary.setObjectName("muted")
        self.links_combo = QComboBox()
        self.links_combo.setMinimumContentsLength(8)
        self.links_combo.setSizeAdjustPolicy(QComboBox.SizeAdjustPolicy.AdjustToMinimumContentsLengthWithIcon)
        detail_layout.addWidget(self.detail_cover)
        detail_layout.addWidget(self.detail_title)
        detail_layout.addWidget(self.detail_time)
        detail_layout.addWidget(self.detail_summary)
        detail_layout.addSpacing(8)
        detail_layout.addWidget(QLabel("播放地址"))
        detail_layout.addWidget(self.links_combo)
        self.open_button = QPushButton("打开地址")
        self.open_button.setObjectName("primary")
        self.open_button.clicked.connect(self._open)
        detail_layout.addWidget(self.open_button)
        self.watch_status = label("尚无浏览器观看记录", "muted")
        detail_layout.addWidget(self.watch_status)
        self.resume_button = QPushButton("打开上次观看地址")
        self.resume_button.clicked.connect(self._resume)
        detail_layout.addWidget(self.resume_button)
        buttons = QGridLayout()
        self.action_buttons = []
        for index, (button_text, callback, primary) in enumerate((
            ("同步此作品", self._sync, False),
            ("选择匹配", self._candidate, False),
            ("手动时间", self._manual_time, False),
            ("添加地址", self._add_link, False),
            ("设为默认", self._default_link, False),
            ("地址上移", self._move_link, False),
            ("删除地址", self._delete_link, False),
            ("移入仓库", self._archive, False),
            ("取消追更", self._unfollow, False),
            ("直接打开地址", self._open_direct, False),
        )):
            button = QPushButton(button_text)
            if primary:
                button.setObjectName("primary")
            button.clicked.connect(callback)
            buttons.addWidget(button, index // 2, index % 2)
            self.action_buttons.append(button)
        detail_layout.addLayout(buttons)
        detail_layout.addStretch()
        self.detail_scroll = QScrollArea()
        self.detail_scroll.setWidgetResizable(True)
        self.detail_scroll.setFixedWidth(260)
        self.detail_scroll.setWidget(self.detail)
        self.detail_scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        heading, description = page_header("这周，追点什么？", "我的追更 · 按本机时区显示已获取的日程")
        toolbar = QHBoxLayout()
        self.calendar_button = QPushButton("每周放送")
        self.list_button = QPushButton("全部追更")
        group = QButtonGroup(self)
        for index, button in enumerate((self.calendar_button, self.list_button)):
            button.setCheckable(True)
            group.addButton(button)
            button.clicked.connect(lambda checked=False, value=index: self.views.setCurrentIndex(value))
            toolbar.addWidget(button)
        self.calendar_button.setChecked(True)
        toolbar.addStretch()
        self.detail_toggle = QPushButton("作品详情")
        self.detail_toggle.setCheckable(True)
        self.detail_toggle.clicked.connect(self._toggle_detail)
        toolbar.addWidget(self.detail_toggle)
        sync = QPushButton("同步日程")
        sync.setObjectName("primary")
        sync.clicked.connect(self.sync_all_requested)
        toolbar.addWidget(sync)
        weekbar = QHBoxLayout()
        previous = QPushButton("‹")
        previous.setAccessibleName("上一周")
        previous.setFixedWidth(38)
        previous.clicked.connect(lambda: self._move_week(-1))
        next_week = QPushButton("›")
        next_week.setAccessibleName("下一周")
        next_week.setFixedWidth(38)
        next_week.clicked.connect(lambda: self._move_week(1))
        current = QPushButton("本周")
        current.clicked.connect(self._current_week)
        self.week_caption = QLabel()
        self.week_caption.setObjectName("sectionTitle")
        weekbar.addWidget(previous)
        weekbar.addWidget(self.week_caption)
        weekbar.addWidget(next_week)
        weekbar.addWidget(current)
        weekbar.addStretch()
        self.calendar_note = QLabel()
        self.calendar_note.setObjectName("pageDescription")
        self.calendar_note.setWordWrap(True)
        content = QHBoxLayout()
        content.addWidget(self.views, 1)
        content.addWidget(self.detail_scroll)
        content.setSpacing(14)
        layout = QVBoxLayout(self)
        layout.addWidget(heading)
        layout.addWidget(description)
        layout.addLayout(toolbar)
        layout.addLayout(weekbar)
        layout.addWidget(self.calendar_note)
        layout.addLayout(content, 1)
        self.table.itemSelectionChanged.connect(self._selection_changed)
        self._schedule_timer = QTimer(self)
        self._schedule_timer.setInterval(60_000)
        self._schedule_timer.timeout.connect(self._refresh_schedule_display)
        self._schedule_timer.start()
        self._refresh_schedule_display()

    def set_items(self, items: list[FollowedAnime]) -> None:
        retained_id = selected_id(self.table)
        self._populating = True
        self.table.clearSelection()
        self.items = {item.anime.id: item for item in items}
        self.table.setRowCount(len(items))
        retained_row: int | None = None
        for row, item in enumerate(items):
            self.table.setRowHeight(row, 78)
            default = next((link for link in item.links if link.is_default), None)
            self.table.setItem(row, 0, id_item(item.anime, self.covers))
            self.table.setItem(row, 1, QTableWidgetItem())
            self.table.setItem(row, 2, QTableWidgetItem())
            self.table.setItem(row, 3, QTableWidgetItem(default.name if default else "未设置"))
            self.table.setItem(row, 4, QTableWidgetItem(str(item.anime.anilist_id or "待匹配")))
            if item.anime.id == retained_id:
                retained_row = row
        self._refresh_schedule_display()
        if retained_row is not None:
            self.table.selectRow(retained_row)
        self._populating = False
        self._selection_changed()

    def _refresh_schedule_display(self) -> None:
        # Cached schedules can advance even without a network refresh. Updating
        # these cells in place keeps the user's selection and scroll position.
        now = datetime.now(UTC)
        for row in range(self.table.rowCount()):
            cell = self.table.item(row, 0)
            item = self.items.get(str(cell.data(Qt.ItemDataRole.UserRole))) if cell else None
            if item is None:
                continue
            upcoming = next_airing(item, current_time=now)
            if upcoming is None:
                next_text = "暂无后续日程"
            else:
                episode, air_at = upcoming
                next_text = f"第 {episode} 集 · {local_time(air_at)}" if episode else local_time(air_at)
            self.table.item(row, 1).setText(next_text)
            if item.schedule_note:
                self.table.item(row, 1).setText(next_text + " · " + item.schedule_note)
            self.table.item(row, 2).setText(broadcast_weekday(
                item.anime, item.schedules, item.follow.manual_air_at, current_time=now,
            ))
            if item.schedule_note and not item.schedules and not item.follow.manual_air_at:
                self.table.item(row, 2).setText(item.schedule_note)
        self._update_week(now)

    def _update_week(self, now=None) -> None:
        now = (now or datetime.now(UTC)).astimezone()
        if self._tracking_current_week:
            self.week_start = week_start(now.date())
        entries = display_entries(self.items.values(), self.week_start)
        end = self.week_start + timedelta(days=6)
        self.week_caption.setText(f"{self.week_start:%Y.%m.%d} — {end:%m.%d}")
        self.board.set_entries(entries, self.items, self.week_start, now)
        if self._entry:
            self._entry = next((entry for entry in entries if entry.key == self._entry.key), None)
        self.board.select_entry(self._entry.key if self._entry else None)
        self.list_button.setText(f"全部追更 · {len(self.items)}")
        missing = [item.anime.title_cn for item in self.items.values() if not item.schedules and not item.follow.manual_air_at]
        pending = sum(entry.air_at is None for entry in entries)
        self.calendar_note.setText(f"本周 {len(entries) - pending} 条日程 · {pending} 部时间待定 · 星期参考及预计日程不代表本周一定更新，不发送系统通知。"
                                   + (" 待获取时间：" + "、".join(missing[:5]) + "；可在“全部追更”设置时间。" if missing else ""))
        self._update_detail(now)

    def _move_week(self, offset: int) -> None:
        self._tracking_current_week = False
        self.week_start += timedelta(days=7 * offset)
        self._entry = None
        self._update_week()

    def _current_week(self) -> None:
        self._tracking_current_week = True
        self._entry = None
        self._update_week()

    def _calendar_selected(self, entry) -> None:
        self._entry = entry
        for row in range(self.table.rowCount()):
            if self.table.item(row, 0).data(Qt.ItemDataRole.UserRole) == entry.anime_id:
                self.table.selectRow(row)
                break
        self.board.select_entry(entry.key)
        self._update_detail()

    def _selection_changed(self) -> None:
        if self._populating:
            return
        selected = self._selected()
        if self._entry and (not selected or self._entry.anime_id != selected.anime.id):
            self._entry = None
        self.board.select_entry(self._entry.key if self._entry else None)
        self._update_detail()

    def _update_detail(self, now=None) -> None:
        item = self._selected()
        for button in self.action_buttons:
            button.setEnabled(item is not None)
        old_link = self.links_combo.currentData()
        self.links_combo.clear()
        self.open_button.setEnabled(bool(item and item.links))
        self.detail_summary.clear()
        self._update_watch_status(item)
        if item is None:
            self.detail_title.setText("选择一部作品")
            self.detail_time.setText("点击日历卡片，或从“全部追更”中选择作品。")
            self.detail_cover.set_picture(anime_pixmap(Anime("", None, None, "", "")))
            return
        self.detail_title.setText(item.anime.title_cn or item.anime.title_native)
        self.detail_cover.set_picture(anime_pixmap(item.anime, self.covers))
        now = now or datetime.now(UTC)
        if self._entry and self._entry.anime_id == item.anime.id and self._entry.air_at is None:
            self.detail_time.setText("时间待定 · Bangumi 星期参考\n不代表本周一定更新，可手动设置具体时间。")
        elif self._entry and self._entry.anime_id == item.anime.id:
            entry = self._entry
            episode = "预计 · bangumi-data" if entry.estimated else f"第 {entry.episode} 集" if entry.episode else "手动时间"
            state = "计划时间已到" if entry.air_at <= now else "预计更新"
            self.detail_time.setText(f"{entry.air_at:%m月%d日 %H:%M} · {episode}\n{state}")
        else:
            upcoming = next_airing(item, current_time=now)
            self.detail_time.setText(f"下一集 · {local_time(upcoming[1])}" if upcoming else "暂无后续日程，可同步或设置手动时间。")
        if item.schedule_note:
            self.detail_time.setText(self.detail_time.text() + "\n" + item.schedule_note)
        summary = " ".join(item.anime.summary.split())
        self.detail_summary.setText(summary[:100] + ("…" if len(summary) > 100 else ""))
        for link in sorted(item.links, key=lambda value: (not value.is_default, value.sort_order)):
            self.links_combo.addItem(("★ " if link.is_default else "") + link.name, link.id)
        index = self.links_combo.findData(old_link)
        if index >= 0:
            self.links_combo.setCurrentIndex(index)

    def _toggle_detail(self, checked: bool) -> None:
        self._detail_requested = checked
        self.detail_scroll.setVisible(checked)

    def resizeEvent(self, event) -> None:
        show = self.width() >= 1120 if self._detail_requested is None else self._detail_requested
        self.detail_scroll.setVisible(show)
        self.detail_toggle.setChecked(show)
        super().resizeEvent(event)

    def refresh_covers(self, anime_ids: list[str]) -> None:
        self.board.refresh_covers(self.items, set(anime_ids))
        for row in range(self.table.rowCount()):
            cell = self.table.item(row, 0)
            item = self.items.get(str(cell.data(Qt.ItemDataRole.UserRole)))
            if item and item.anime.id in anime_ids:
                cell.setIcon(anime_icon(item.anime, self.covers))
        self._update_detail()

    def _selected(self) -> FollowedAnime | None:
        anime_id = selected_id(self.table)
        return self.items.get(anime_id or "")

    def refresh_browser_watch(self, anime_id, watch):
        item = self.items.get(anime_id)
        if item:
            self.items[anime_id] = replace(item, browser_watch=watch)
            selected = self._selected()
            if selected and selected.anime.id == anime_id:
                self._update_watch_status(selected)

    def _update_watch_status(self, item):
        watch = item.browser_watch if item else None
        self.resume_button.setEnabled(bool(watch and watch.url))
        if not watch or not watch.url:
            self.watch_status.setText("尚无浏览器观看记录")
            return
        seconds = int(watch.position_seconds)
        state = "已看完" if watch.completed else f"看到 {seconds // 60:02d}:{seconds % 60:02d}"
        text = f"上次观看第 {watch.episode} 集 · {state}"
        if watch.watched_episode:
            text += f"\n已看至第 {watch.watched_episode} 集"
        self.watch_status.setText(text)

    def _resume(self):
        item = self._selected()
        if item and item.browser_watch and item.browser_watch.url:
            self.open_requested.emit(item.browser_watch.url)

    def _sync(self) -> None:
        item = self._selected()
        if item: self.sync_requested.emit(item.anime.id)

    def _candidate(self) -> None:
        item = self._selected()
        if item: self.candidate_requested.emit(item.anime.id)

    def _manual_time(self) -> None:
        item = self._selected()
        if not item: return
        value, ok = QInputDialog.getText(self, "手动播出时间", "UTC ISO 8601 时间；留空恢复自动日程", text=item.follow.manual_air_at or "")
        if ok: self.follow_changed.emit(item.anime.id, {"manual_air_at": value.strip() or None, "last_reminded_schedule_id": None})

    def _add_link(self) -> None:
        item = self._selected()
        if not item: return
        url, ok = QInputDialog.getText(self, "添加播放地址", "HTTP/HTTPS 地址")
        if not ok or not url.strip(): return
        name, ok = QInputDialog.getText(self, "地址名称", "名称", text="默认地址" if not item.links else "播放地址")
        if ok: self.link_requested.emit(item.anime.id, name.strip(), url.strip(), not item.links)

    def _current_playback_link(self):
        item = self._selected()
        return next((value for value in item.links if value.id == self.links_combo.currentData()), None) if item else None

    def _open(self) -> None:
        if link := self._current_playback_link():
            self.open_requested.emit(link.url)

    def _open_direct(self) -> None:
        if link := self._current_playback_link():
            self.open_direct_requested.emit(link.url)

    def _choose_link(self, item: FollowedAnime, title: str):
        if not item.links:
            QMessageBox.information(self, "播放地址", "该作品尚未添加播放地址。")
            return None
        labels = [f"{'★ ' if link.is_default else ''}{link.name} · {link.url}" for link in item.links]
        choice, ok = QInputDialog.getItem(self, title, "播放地址", labels, 0, False)
        return item.links[labels.index(choice)] if ok else None

    def _default_link(self) -> None:
        item = self._selected()
        if item:
            link = self._choose_link(item, "设为默认地址")
            if link: self.link_default_requested.emit(link)

    def _move_link(self) -> None:
        item = self._selected()
        if item:
            link = self._choose_link(item, "上移播放地址")
            if link: self.link_move_requested.emit(link.id, -1)

    def _delete_link(self) -> None:
        item = self._selected()
        if item:
            link = self._choose_link(item, "删除播放地址")
            if link and QMessageBox.question(self, "删除地址", f"确定删除“{link.name}”？") == QMessageBox.StandardButton.Yes:
                self.link_delete_requested.emit(link.id)

    def _archive(self) -> None:
        item = self._selected()
        if not item: return
        finished, ok = QInputDialog.getText(self, "看完日期", "YYYY-MM-DD", text=date.today().isoformat())
        if not ok: return
        self.archive_requested.emit(item.anime.id, finished.strip(), "")

    def _unfollow(self) -> None:
        item = self._selected()
        if item and QMessageBox.question(self, "取消追更", f"确定取消追更《{item.anime.title_cn}》？") == QMessageBox.StandardButton.Yes:
            self.unfollow_requested.emit(item.anime.id)


from .archive_page import ArchivePage


class SettingsPage(QWidget):
    save_requested = Signal(object, bool)
    export_requested = Signal(object)
    import_requested = Signal()

    def __init__(self, theme: ThemeManager | None = None) -> None:
        super().__init__()
        self.notifications = Switch("系统通知")
        self.floating = Switch("悬浮提醒")
        self.refresh = QSpinBox()
        self.refresh.setRange(1, 168)
        self.refresh.setSuffix(" 小时")
        self.refresh.setMinimumWidth(120)
        self.autostart = Switch("开机自动启动")
        left = QWidget()
        left_layout = QVBoxLayout(left)
        left_layout.setContentsMargins(0, 0, 0, 0)
        left_layout.setSpacing(16)
        reminder, body = card("提醒与桌面")
        body.addWidget(preference("系统通知", "接收番剧更新提醒", self.notifications))
        body.addWidget(preference("悬浮提醒", "在桌面查看近两日追更", self.floating))
        left_layout.addWidget(reminder)
        sync, body = card("同步与启动")
        body.addWidget(preference("自动刷新间隔", "定时同步追更信息", self.refresh))
        body.addWidget(preference("开机自动启动", "登录电脑后启动 AniDesk", self.autostart))
        left_layout.addWidget(sync)
        left_layout.addStretch()
        backups, body = card("本地备份")
        body.addWidget(label("轻量备份：保存作品编号、名称、看番地址、进度、评分和感想，不附带图片。", "muted"))
        for title, description, kind in (("追更备份", "导出你的追更列表", "following"),
                                          ("补番备份", "导出补番作品与观看进度", "backlog"),
                                          ("仓库备份", "导出看完日期与完整感想", "archive")):
            button = QPushButton("导出")
            button.clicked.connect(lambda checked=False, value=kind: self.export_requested.emit(value))
            body.addWidget(preference(title, description, button))
        restore = QPushButton("选择文件")
        restore.clicked.connect(self.import_requested)
        body.addWidget(preference("导入备份", "从备份文件恢复记录", restore))
        body.addWidget(label("导入后后台重新获取在线封面和简介。\n手动封面不包含在轻量备份中，无法重新获取时显示默认封面。\n兼容以前导出的完整备份。", "themeBadge"))
        body.addStretch()
        columns = ResponsiveColumns(left, backups, breakpoint=890)
        general = QWidget()
        general_layout = QVBoxLayout(general)
        general_layout.setContentsMargins(0, 0, 8, 0)
        general_layout.addWidget(columns)
        general_layout.addStretch()
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setWidget(general)
        general_page = QWidget()
        general_page_layout = QVBoxLayout(general_page)
        general_page_layout.setContentsMargins(0, 0, 0, 0)
        general_page_layout.addWidget(scroll, 1)
        save_row = QHBoxLayout()
        save_row.addStretch()
        save_row.addWidget(label("修改后请保存。", "muted"))
        save = QPushButton("保存设置")
        save.setObjectName("primary")
        save.clicked.connect(self._save)
        save_row.addWidget(save)
        general_page_layout.addLayout(save_row)
        heading, description = page_header("设置", "让 AniDesk 更合你的习惯。")
        layout = QVBoxLayout(self)
        layout.addWidget(heading)
        layout.addWidget(description)
        self.tabs = QTabWidget()
        self.tabs.addTab(general_page, "通用")
        self.appearance_panel = AppearancePanel(theme) if theme else None
        if self.appearance_panel:
            self.tabs.addTab(self.appearance_panel, "外观")
        layout.addWidget(self.tabs, 1)

    def set_values(self, settings: AppSettings, autostart: bool) -> None:
        self.notifications.setChecked(settings.notifications_enabled)
        self.floating.setChecked(settings.floating_window_enabled)
        self.refresh.setValue(settings.refresh_hours)
        self.autostart.setChecked(autostart)

    def _save(self) -> None:
        self.save_requested.emit(
            AppSettings(
                reminder_minutes=0,
                notifications_enabled=self.notifications.isChecked(),
                floating_window_enabled=self.floating.isChecked(),
                autostart_prompted=True,
                refresh_hours=self.refresh.value(),
            ),
            self.autostart.isChecked(),
        )
