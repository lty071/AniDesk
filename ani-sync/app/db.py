"""ani-sync 的 SQLite 存储与合并规则。

规则摘要（与 AniDesk C 版自身逻辑一致）：
- 追番 / 补番名单：PC 快照是完整名单；仅当服务端记录的 rev <= 客户端 base_rev
  （说明 PC 见过它）且不在快照里时，才判定为 PC 删除并打墓碑。
  rev > base_rev 的记录来自其他设备（如手机新增），保留。
- 补番的 watched_episode（手动已看集数）：按 updated_at 新者胜，允许回调减小。
- 观看记录的续播点（最后观看的集数 / 秒数 / 是否看完 / 时间）：按 last_watched_at 新者胜。
- 观看记录里自动累计的 watched_episode：取最大值，不回退。
- 不在追番 ∪ 补番名单中的观看记录会被清理。
"""
from __future__ import annotations

import json
import sqlite3
from contextlib import contextmanager
from datetime import UTC, datetime
from pathlib import Path
from typing import Iterator

ANIME_ID_PATTERN = r"^[A-Za-z0-9_.:-]{1,200}$"
MAX_EPISODE = 100000
MAX_POSITION = 86400.0

SCHEMA = """
CREATE TABLE IF NOT EXISTS meta (
  key TEXT PRIMARY KEY,
  value TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS follows (
  anime_id TEXT PRIMARY KEY,
  title_cn TEXT NOT NULL DEFAULT '',
  title_native TEXT NOT NULL DEFAULT '',
  cover_url TEXT NOT NULL DEFAULT '',
  bgm_id INTEGER,
  season_year INTEGER NOT NULL DEFAULT 0,
  season TEXT NOT NULL DEFAULT '',
  added_at TEXT NOT NULL DEFAULT '',
  updated_at TEXT NOT NULL,
  rev INTEGER NOT NULL DEFAULT 0,
  deleted INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS backlog (
  anime_id TEXT PRIMARY KEY,
  title_cn TEXT NOT NULL DEFAULT '',
  title_native TEXT NOT NULL DEFAULT '',
  cover_url TEXT NOT NULL DEFAULT '',
  bgm_id INTEGER,
  watched_episode INTEGER NOT NULL DEFAULT 0,
  added_at TEXT NOT NULL DEFAULT '',
  updated_at TEXT NOT NULL,
  rev INTEGER NOT NULL DEFAULT 0,
  deleted INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS progress (
  anime_id TEXT PRIMARY KEY,
  title TEXT NOT NULL DEFAULT '',
  watched_episode INTEGER NOT NULL DEFAULT 0,
  last_watched_episode INTEGER NOT NULL DEFAULT 0,
  last_position_seconds REAL NOT NULL DEFAULT 0,
  last_watch_completed INTEGER NOT NULL DEFAULT 0,
  last_watched_at TEXT NOT NULL DEFAULT '',
  browser_completed_at TEXT NOT NULL DEFAULT '',
  updated_at TEXT NOT NULL,
  rev INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS catalog_cache (
  kind TEXT NOT NULL,
  key TEXT NOT NULL,
  payload TEXT NOT NULL,
  fetched_at REAL NOT NULL,
  PRIMARY KEY (kind, key)
);
CREATE TABLE IF NOT EXISTS subject_covers (
  bgm_id INTEGER PRIMARY KEY,
  cover_url TEXT NOT NULL DEFAULT ''
);
"""

FOLLOW_FIELDS = (
    "anime_id", "title_cn", "title_native", "cover_url", "bgm_id",
    "season_year", "season", "added_at", "updated_at",
)
BACKLOG_FIELDS = (
    "anime_id", "title_cn", "title_native", "cover_url", "bgm_id",
    "watched_episode", "added_at", "updated_at",
)
PROGRESS_FIELDS = (
    "anime_id", "title", "watched_episode", "last_watched_episode",
    "last_position_seconds", "last_watch_completed", "last_watched_at",
    "browser_completed_at",
)
PROGRESS_DATA_FIELDS = PROGRESS_FIELDS[1:]


def utc_now() -> str:
    return datetime.now(UTC).isoformat(timespec="milliseconds").replace("+00:00", "Z")


def parse_ts(text: str | None) -> float | None:
    """解析 ISO-8601 时间（兼容 …Z 与 …+00:00）。空值返回 None。"""
    if text is None:
        return None
    s = text.strip()
    if not s:
        return None
    if s.endswith(("Z", "z")):
        s = s[:-1] + "+00:00"
    dt = datetime.fromisoformat(s)
    if dt.tzinfo is None:
        dt = dt.replace(tzinfo=UTC)
    return dt.timestamp()


def ts_or_oldest(text: str | None) -> float:
    try:
        value = parse_ts(text)
    except (TypeError, ValueError):
        value = None
    return float("-inf") if value is None else value


def _get_rev(con: sqlite3.Connection) -> int:
    row = con.execute("SELECT value FROM meta WHERE key='rev'").fetchone()
    return int(row[0]) if row else 0


def _set_rev(con: sqlite3.Connection, rev: int) -> None:
    con.execute(
        "INSERT INTO meta(key, value) VALUES('rev', ?) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value",
        (str(rev),),
    )


def _follow_out(row: sqlite3.Row) -> dict:
    return {f: row[f] for f in (
        "anime_id", "title_cn", "title_native", "cover_url", "bgm_id",
        "season_year", "season", "added_at", "updated_at",
    )}


def _backlog_out(row: sqlite3.Row) -> dict:
    return {f: row[f] for f in (
        "anime_id", "title_cn", "title_native", "cover_url", "bgm_id",
        "watched_episode", "added_at", "updated_at",
    )}


def _progress_out(row: sqlite3.Row) -> dict:
    return {
        "anime_id": row["anime_id"],
        "title": row["title"],
        "watched_episode": row["watched_episode"],
        "last_watched_episode": row["last_watched_episode"],
        "last_position_seconds": row["last_position_seconds"],
        "last_watch_completed": bool(row["last_watch_completed"]),
        "last_watched_at": row["last_watched_at"],
        "browser_completed_at": row["browser_completed_at"],
    }


def _live_ids_sql() -> str:
    return "SELECT anime_id FROM follows WHERE deleted=0 UNION SELECT anime_id FROM backlog WHERE deleted=0"


def _merge_membership(
    con: sqlite3.Connection, table: str, fields: tuple[str, ...],
    items: list[dict], base_rev: int, new_rev: int, now: str,
) -> bool:
    """合并 PC 快照里的一个名单表。返回是否有变化。"""
    changed = False
    incoming = {item["anime_id"]: item for item in items}
    existing = {row["anime_id"]: row for row in con.execute(f"SELECT * FROM {table}")}
    placeholders = ",".join("?" * len(fields))
    assignments = ",".join(f"{f}=?" for f in fields)

    for anime_id, item in incoming.items():
        values = [item[f] for f in fields]
        row = existing.get(anime_id)
        if row is None:
            con.execute(
                f"INSERT INTO {table}({','.join(fields)}, rev, deleted) VALUES({placeholders}, ?, 0)",
                values + [new_rev],
            )
            changed = True
            continue
        identical = not row["deleted"] and all(row[f] == item[f] for f in fields)
        if identical:
            continue
        if ts_or_oldest(item["updated_at"]) >= ts_or_oldest(row["updated_at"]):
            con.execute(
                f"UPDATE {table} SET {assignments}, rev=?, deleted=0 WHERE anime_id=?",
                values + [new_rev, anime_id],
            )
            changed = True
        # 否则：服务端（由其他设备写入）更新，保留服务端。

    # 移除：PC 快照里没有、且服务端版本是 PC 见过的（rev <= base_rev）→ 打墓碑。
    for anime_id, row in existing.items():
        if row["deleted"] or anime_id in incoming:
            continue
        if row["rev"] <= base_rev:
            con.execute(
                f"UPDATE {table} SET deleted=1, updated_at=?, rev=? WHERE anime_id=?",
                (now, new_rev, anime_id),
            )
            changed = True
    return changed


def merge_progress(existing: sqlite3.Row | None, incoming: dict) -> tuple[dict, bool]:
    """合并一条观看记录，返回 (合并后的字段字典, 是否有变化)。"""
    inc = {
        "title": incoming.get("title") or "",
        "watched_episode": int(incoming.get("watched_episode") or 0),
        "last_watched_episode": int(incoming.get("last_watched_episode") or 0),
        "last_position_seconds": float(incoming.get("last_position_seconds") or 0),
        "last_watch_completed": int(bool(incoming.get("last_watch_completed"))),
        "last_watched_at": incoming.get("last_watched_at") or "",
        "browser_completed_at": incoming.get("browser_completed_at") or "",
    }
    if existing is None:
        return inc, True

    ex = {f: existing[f] for f in PROGRESS_DATA_FIELDS}
    m = dict(ex)
    if inc["title"]:
        m["title"] = inc["title"]
    m["watched_episode"] = max(int(ex["watched_episode"]), inc["watched_episode"])
    if ts_or_oldest(inc["browser_completed_at"]) > ts_or_oldest(ex["browser_completed_at"]):
        m["browser_completed_at"] = inc["browser_completed_at"]
    inc_at, ex_at = inc["last_watched_at"], ex["last_watched_at"]
    if inc_at and (not ex_at or ts_or_oldest(inc_at) >= ts_or_oldest(ex_at)):
        m["last_watched_episode"] = inc["last_watched_episode"]
        m["last_position_seconds"] = inc["last_position_seconds"]
        m["last_watch_completed"] = inc["last_watch_completed"]
        m["last_watched_at"] = inc_at
    changed = any(m[f] != ex[f] for f in PROGRESS_DATA_FIELDS)
    return m, changed


def _save_progress(con: sqlite3.Connection, anime_id: str, merged: dict, rev: int, now: str) -> None:
    con.execute(
        """INSERT INTO progress(anime_id, title, watched_episode, last_watched_episode,
               last_position_seconds, last_watch_completed, last_watched_at,
               browser_completed_at, updated_at, rev)
           VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
           ON CONFLICT(anime_id) DO UPDATE SET
               title=excluded.title, watched_episode=excluded.watched_episode,
               last_watched_episode=excluded.last_watched_episode,
               last_position_seconds=excluded.last_position_seconds,
               last_watch_completed=excluded.last_watch_completed,
               last_watched_at=excluded.last_watched_at,
               browser_completed_at=excluded.browser_completed_at,
               updated_at=excluded.updated_at, rev=excluded.rev""",
        (
            anime_id, merged["title"], int(merged["watched_episode"]),
            int(merged["last_watched_episode"]), float(merged["last_position_seconds"]),
            int(bool(merged["last_watch_completed"])), merged["last_watched_at"],
            merged["browser_completed_at"], now, rev,
        ),
    )


class Store:
    def __init__(self, path: str | Path) -> None:
        self.path = str(path)
        Path(self.path).parent.mkdir(parents=True, exist_ok=True)
        con = self._connect()
        try:
            con.executescript(SCHEMA)
        finally:
            con.close()

    def _connect(self) -> sqlite3.Connection:
        con = sqlite3.connect(self.path, timeout=15, isolation_level=None)
        con.row_factory = sqlite3.Row
        con.execute("PRAGMA journal_mode=WAL")
        con.execute("PRAGMA synchronous=NORMAL")
        con.execute("PRAGMA busy_timeout=15000")
        return con

    @contextmanager
    def _write(self) -> Iterator[sqlite3.Connection]:
        con = self._connect()
        try:
            con.execute("BEGIN IMMEDIATE")
            yield con
            con.execute("COMMIT")
        except BaseException:
            con.execute("ROLLBACK")
            raise
        finally:
            con.close()

    # ---------- 读取 ----------

    def rev(self) -> int:
        con = self._connect()
        try:
            return _get_rev(con)
        finally:
            con.close()

    def state(self) -> dict:
        con = self._connect()
        try:
            return self._state(con)
        finally:
            con.close()

    @staticmethod
    def _state(con: sqlite3.Connection) -> dict:
        follows = [_follow_out(r) for r in con.execute(
            "SELECT * FROM follows WHERE deleted=0 ORDER BY anime_id")]
        backlog = [_backlog_out(r) for r in con.execute(
            "SELECT * FROM backlog WHERE deleted=0 ORDER BY anime_id")]
        progress = [_progress_out(r) for r in con.execute(
            "SELECT * FROM progress ORDER BY anime_id")]
        return {"rev": _get_rev(con), "follows": follows, "backlog": backlog, "progress": progress}

    # ---------- 目录缓存 / 封面映射（供手机端目录与缩略图接口使用） ----------

    def cache_get(self, kind: str, key: str) -> tuple[str, float] | None:
        con = self._connect()
        try:
            row = con.execute(
                "SELECT payload, fetched_at FROM catalog_cache WHERE kind=? AND key=?", (kind, key)
            ).fetchone()
            return (row["payload"], float(row["fetched_at"])) if row else None
        finally:
            con.close()

    def cache_put(self, kind: str, key: str, payload: object, fetched_at: float) -> None:
        text = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
        with self._write() as con:
            con.execute(
                "INSERT INTO catalog_cache(kind, key, payload, fetched_at) VALUES(?, ?, ?, ?) "
                "ON CONFLICT(kind, key) DO UPDATE SET payload=excluded.payload, fetched_at=excluded.fetched_at",
                (kind, key, text, float(fetched_at)),
            )

    def remember_covers(self, pairs: list[tuple[int, str]]) -> None:
        pairs = [(int(bgm_id), url) for bgm_id, url in pairs if url]
        if not pairs:
            return
        with self._write() as con:
            con.executemany(
                "INSERT INTO subject_covers(bgm_id, cover_url) VALUES(?, ?) "
                "ON CONFLICT(bgm_id) DO UPDATE SET cover_url=excluded.cover_url",
                pairs,
            )

    def cover_url_for_bgm(self, bgm_id: int) -> str | None:
        con = self._connect()
        try:
            row = con.execute(
                "SELECT cover_url FROM subject_covers WHERE bgm_id=? AND cover_url != ''", (bgm_id,)
            ).fetchone()
            if row:
                return row[0]
            row = con.execute(
                "SELECT cover_url FROM follows WHERE deleted=0 AND bgm_id=? AND cover_url != '' "
                "UNION ALL "
                "SELECT cover_url FROM backlog WHERE deleted=0 AND bgm_id=? AND cover_url != '' "
                "LIMIT 1",
                (bgm_id, bgm_id),
            ).fetchone()
            return row[0] if row else None
        finally:
            con.close()

    def cache_stats(self) -> dict:
        con = self._connect()
        try:
            catalog = {
                row["kind"]: row["n"]
                for row in con.execute("SELECT kind, COUNT(*) AS n FROM catalog_cache GROUP BY kind")
            }
            known = con.execute("SELECT COUNT(*) FROM subject_covers").fetchone()[0]
            return {"catalog_entries": catalog, "known_covers": known}
        finally:
            con.close()

    # ---------- PC 快照同步 ----------

    def sync(self, base_rev: int, follows: list[dict], backlog: list[dict], progress: list[dict]) -> dict:
        with self._write() as con:
            old_rev = _get_rev(con)
            new_rev = old_rev + 1
            now = utc_now()
            changed = False
            changed |= _merge_membership(con, "follows", FOLLOW_FIELDS, follows, base_rev, new_rev, now)
            changed |= _merge_membership(con, "backlog", BACKLOG_FIELDS, backlog, base_rev, new_rev, now)
            changed |= self._merge_progress_list(con, progress, new_rev, now)
            changed |= self._prune_progress(con)
            if changed:
                _set_rev(con, new_rev)
            result = self._state(con)
            result["changed"] = changed
            result["synced_at"] = now
            return result

    @staticmethod
    def _merge_progress_list(con: sqlite3.Connection, items: list[dict], new_rev: int, now: str) -> bool:
        live = {row[0] for row in con.execute(_live_ids_sql())}
        changed = False
        for item in items:
            anime_id = item["anime_id"]
            if anime_id not in live:
                continue
            row = con.execute("SELECT * FROM progress WHERE anime_id=?", (anime_id,)).fetchone()
            merged, row_changed = merge_progress(row, item)
            if not row_changed:
                continue
            _save_progress(con, anime_id, merged, new_rev, now)
            changed = True
        return changed

    @staticmethod
    def _prune_progress(con: sqlite3.Connection) -> bool:
        cur = con.execute(
            f"DELETE FROM progress WHERE anime_id NOT IN ({_live_ids_sql()})"
        )
        return cur.rowcount > 0

    # ---------- 手机端可用的单条接口 ----------

    def put_follow(self, anime_id: str, data: dict) -> dict:
        with self._write() as con:
            old_rev = _get_rev(con)
            now = utc_now()
            row = con.execute("SELECT * FROM follows WHERE anime_id=?", (anime_id,)).fetchone()
            item = {f: data.get(f, "") for f in FOLLOW_FIELDS}
            item["anime_id"] = anime_id
            # 局部更新（如手机端只改时间戳或补一个字段）时保留已有元数据，不清空。
            if row:
                for f in ("title_cn", "title_native", "cover_url", "season"):
                    item[f] = data.get(f) or row[f]
                item["season_year"] = int(data.get("season_year") or row["season_year"])
                item["bgm_id"] = data.get("bgm_id") if data.get("bgm_id") is not None else row["bgm_id"]
            else:
                item["season_year"] = int(data.get("season_year") or 0)
                item["bgm_id"] = data.get("bgm_id")
            item["updated_at"] = data.get("updated_at") or now
            item["added_at"] = data.get("added_at") or (row["added_at"] if row and row["added_at"] else now)
            if row and not row["deleted"] and all(row[f] == item[f] for f in FOLLOW_FIELDS):
                return {"applied": False, "rev": old_rev, "follow": _follow_out(row)}
            if row and ts_or_oldest(item["updated_at"]) < ts_or_oldest(row["updated_at"]):
                return {"applied": False, "rev": old_rev,
                        "follow": None if row["deleted"] else _follow_out(row)}
            new_rev = old_rev + 1
            con.execute(
                f"INSERT INTO follows({','.join(FOLLOW_FIELDS)}, rev, deleted) "
                f"VALUES({','.join('?' * len(FOLLOW_FIELDS))}, ?, 0) "
                f"ON CONFLICT(anime_id) DO UPDATE SET "
                + ",".join(f"{f}=excluded.{f}" for f in FOLLOW_FIELDS if f != "anime_id")
                + ", rev=excluded.rev, deleted=0",
                [item[f] for f in FOLLOW_FIELDS] + [new_rev],
            )
            _set_rev(con, new_rev)
            saved = con.execute("SELECT * FROM follows WHERE anime_id=?", (anime_id,)).fetchone()
            return {"applied": True, "rev": new_rev, "follow": _follow_out(saved)}

    def delete_follow(self, anime_id: str) -> dict:
        return self._delete_membership("follows", anime_id)

    def put_backlog(self, anime_id: str, data: dict) -> dict:
        with self._write() as con:
            old_rev = _get_rev(con)
            now = utc_now()
            row = con.execute("SELECT * FROM backlog WHERE anime_id=?", (anime_id,)).fetchone()
            item = {f: data.get(f, "") for f in BACKLOG_FIELDS}
            item["anime_id"] = anime_id
            if row:
                for f in ("title_cn", "title_native", "cover_url"):
                    item[f] = data.get(f) or row[f]
                item["bgm_id"] = data.get("bgm_id") if data.get("bgm_id") is not None else row["bgm_id"]
            else:
                item["bgm_id"] = data.get("bgm_id")
            if data.get("watched_episode") is not None:
                item["watched_episode"] = int(data["watched_episode"])
            elif row:
                item["watched_episode"] = row["watched_episode"]
            else:
                item["watched_episode"] = 0
            item["updated_at"] = data.get("updated_at") or now
            item["added_at"] = data.get("added_at") or (row["added_at"] if row and row["added_at"] else now)
            if row and not row["deleted"] and all(row[f] == item[f] for f in BACKLOG_FIELDS):
                return {"applied": False, "rev": old_rev, "backlog": _backlog_out(row)}
            if row and ts_or_oldest(item["updated_at"]) < ts_or_oldest(row["updated_at"]):
                return {"applied": False, "rev": old_rev,
                        "backlog": None if row["deleted"] else _backlog_out(row)}
            new_rev = old_rev + 1
            con.execute(
                f"INSERT INTO backlog({','.join(BACKLOG_FIELDS)}, rev, deleted) "
                f"VALUES({','.join('?' * len(BACKLOG_FIELDS))}, ?, 0) "
                f"ON CONFLICT(anime_id) DO UPDATE SET "
                + ",".join(f"{f}=excluded.{f}" for f in BACKLOG_FIELDS if f != "anime_id")
                + ", rev=excluded.rev, deleted=0",
                [item[f] for f in BACKLOG_FIELDS] + [new_rev],
            )
            _set_rev(con, new_rev)
            saved = con.execute("SELECT * FROM backlog WHERE anime_id=?", (anime_id,)).fetchone()
            return {"applied": True, "rev": new_rev, "backlog": _backlog_out(saved)}

    def delete_backlog(self, anime_id: str) -> dict:
        return self._delete_membership("backlog", anime_id)

    def _delete_membership(self, table: str, anime_id: str) -> dict:
        with self._write() as con:
            old_rev = _get_rev(con)
            row = con.execute(f"SELECT * FROM {table} WHERE anime_id=?", (anime_id,)).fetchone()
            if not row or row["deleted"]:
                return {"removed": False, "rev": old_rev}
            new_rev = old_rev + 1
            now = utc_now()
            con.execute(
                f"UPDATE {table} SET deleted=1, updated_at=?, rev=? WHERE anime_id=?",
                (now, new_rev, anime_id),
            )
            self._prune_progress(con)
            _set_rev(con, new_rev)
            return {"removed": True, "rev": new_rev}

    def put_progress(self, anime_id: str, data: dict) -> dict:
        with self._write() as con:
            old_rev = _get_rev(con)
            now = utc_now()
            owner = con.execute(
                """SELECT anime_id, title_cn, title_native FROM follows WHERE anime_id=? AND deleted=0
                   UNION ALL
                   SELECT anime_id, title_cn, title_native FROM backlog WHERE anime_id=? AND deleted=0
                   LIMIT 1""",
                (anime_id, anime_id),
            ).fetchone()
            if not owner:
                raise KeyError("作品不在追番或补番列表中")
            row = con.execute("SELECT * FROM progress WHERE anime_id=?", (anime_id,)).fetchone()
            if row is None:
                base = {
                    "title": owner["title_cn"] or owner["title_native"] or "",
                    "watched_episode": 0, "last_watched_episode": 0,
                    "last_position_seconds": 0.0, "last_watch_completed": 0,
                    "last_watched_at": "", "browser_completed_at": "",
                }
            else:
                base = {f: row[f] for f in PROGRESS_DATA_FIELDS}
            if data.get("title"):
                base["title"] = data["title"]
            if data.get("watched_episode") is not None:
                base["watched_episode"] = max(int(base["watched_episode"]), int(data["watched_episode"]))
            resume_keys = ("last_watched_episode", "last_position_seconds", "last_watch_completed")
            provided_resume = any(data.get(k) is not None for k in resume_keys)
            if data.get("last_watched_episode") is not None:
                base["last_watched_episode"] = int(data["last_watched_episode"])
            if data.get("last_position_seconds") is not None:
                base["last_position_seconds"] = float(data["last_position_seconds"])
            if data.get("last_watch_completed") is not None:
                base["last_watch_completed"] = int(bool(data["last_watch_completed"]))
            if data.get("last_watched_at"):
                base["last_watched_at"] = data["last_watched_at"]
            elif provided_resume:
                base["last_watched_at"] = now
            merged, changed = merge_progress(row, base)
            if not changed:
                return {"applied": False, "rev": old_rev, "progress": _progress_out(row)}
            new_rev = old_rev + 1
            _save_progress(con, anime_id, merged, new_rev, now)
            _set_rev(con, new_rev)
            saved = con.execute("SELECT * FROM progress WHERE anime_id=?", (anime_id,)).fetchone()
            return {"applied": True, "rev": new_rev, "progress": _progress_out(saved)}
