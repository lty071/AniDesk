"""Bangumi 目录代理与缩略图缓存。

服务端是手机端访问 Bangumi 的唯一出口：
- 元数据（季度 / 搜索 / 详情）经 httpx 回源 api.bgm.tv，结果缓存在 SQLite 的 catalog_cache 表；
- 缩略图使用 Bangumi 自带的缩放地址（/pic/cover/l/... → /r/{size}/pic/cover/l/...），
  下载后保存在 <data>/thumbs/<size>/<sha256(源URL)>.img，按目录总量做最旧淘汰。
"""
from __future__ import annotations

import asyncio
import hashlib
import json
import os
import time
from datetime import UTC, date, datetime
from pathlib import Path
from typing import Callable
from urllib.parse import urlsplit, urlunsplit
from uuid import uuid4

import httpx

from .db import Store

SEASON_MONTHS = {
    "WINTER": (1, 2, 3),
    "SPRING": (4, 5, 6),
    "SUMMER": (7, 8, 9),
    "FALL": (10, 11, 12),
}
SEASON_TTL_SECONDS = 12 * 3600
SEARCH_TTL_SECONDS = 10 * 60
SUBJECT_TTL_SECONDS = 24 * 3600
THUMB_SIZES = (200, 400)
THUMB_MAX_BYTES = 5 * 1024 * 1024
THUMB_DOWNLOAD_CONCURRENCY = 4
DEFAULT_THUMB_LIMIT_BYTES = 100 * 1024 * 1024
USER_AGENT = "AniDesk-ani-sync/0.2.0 (Android sync server)"


class UpstreamError(RuntimeError):
    """Bangumi 上游不可用或返回异常。"""


class NotFoundError(LookupError):
    """没有对应的作品或封面。"""


def _iso(ts: float) -> str:
    return datetime.fromtimestamp(ts, UTC).isoformat(timespec="seconds").replace("+00:00", "Z")


def season_from_date(start_date: str) -> tuple[int, str]:
    """由 YYYY-MM-DD 推出年份与季度；无日期返回 (0, "")。"""
    try:
        day = date.fromisoformat((start_date or "")[:10])
    except ValueError:
        return 0, ""
    for name, months in SEASON_MONTHS.items():
        if day.month in months:
            return day.year, name
    return 0, ""


def status_from_date(start_date: str) -> str:
    if not start_date:
        return "unknown"
    try:
        start = date.fromisoformat(start_date[:10])
    except ValueError:
        return "unknown"
    today = datetime.now(UTC).date()
    if start > today:
        return "upcoming"
    return "finished" if (today - start).days > 150 else "airing"


def map_subject(
    subject: dict, season_year: int, season: str, *, include_summary: bool = False
) -> dict | None:
    """把 Bangumi 的 subject 结构映射成手机端使用的精简结构。"""
    try:
        bgm_id = int(subject.get("id"))
    except (TypeError, ValueError):
        return None
    images = subject.get("images") or {}
    cover_url = (
        images.get("large") or images.get("common") or images.get("medium")
        or images.get("grid") or images.get("small") or ""
    )
    item = {
        "anime_id": f"bgm:{bgm_id}",
        "bgm_id": bgm_id,
        "title_cn": (subject.get("name_cn") or "").strip() or (subject.get("name") or ""),
        "title_native": subject.get("name") or "",
        "cover_url": cover_url,
        "season_year": season_year,
        "season": season,
        "start_date": subject.get("date") or "",
        "status": status_from_date(subject.get("date") or ""),
    }
    if cover_url:
        item["thumb_url"] = f"/api/thumbs/bgm:{bgm_id}?s=400"
    if include_summary:
        item["summary"] = subject.get("summary") or ""
    return item


def thumb_source_url(cover_url: str, size: int) -> str | None:
    """由原图地址推出 Bangumi 自带缩略图地址（/r/200 或 /r/400）。"""
    if not cover_url:
        return None
    parts = urlsplit(cover_url.strip())
    if parts.scheme not in ("http", "https") or not parts.netloc:
        return None
    host = (parts.hostname or "").lower()
    if not (host == "bgm.tv" or host.endswith(".bgm.tv")):
        return cover_url
    segments = [segment for segment in parts.path.split("/") if segment]
    if len(segments) >= 2 and segments[0] == "r" and segments[1].isdigit():
        path = f"/r/{size}/" + "/".join(segments[2:])
    elif segments and segments[0] == "pic":
        path = f"/r/{size}{parts.path}"
    else:
        return cover_url
    return urlunsplit((parts.scheme, parts.netloc, path, parts.query, ""))


def sniff_image(head: bytes) -> str | None:
    if head[:3] == b"\xff\xd8\xff":
        return "image/jpeg"
    if head[:8] == b"\x89PNG\r\n\x1a\n":
        return "image/png"
    if head[:4] == b"RIFF" and head[8:12] == b"WEBP":
        return "image/webp"
    if head[:6] in (b"GIF87a", b"GIF89a"):
        return "image/gif"
    return None


class BangumiGateway:
    def __init__(
        self,
        store: Store,
        thumbs_dir: str | Path,
        *,
        base_url: str | None = None,
        proxy: str | None = None,
        thumb_limit_bytes: int | None = None,
        transport: httpx.AsyncBaseTransport | None = None,
        clock: Callable[[], float] = time.time,
        concurrency: int = THUMB_DOWNLOAD_CONCURRENCY,
    ) -> None:
        self.store = store
        self.thumbs_dir = Path(thumbs_dir)
        self.base_url = (
            base_url or os.environ.get("ANI_SYNC_BANGUMI_BASE") or "https://api.bgm.tv"
        ).rstrip("/")
        self.proxy = proxy if proxy is not None else (os.environ.get("ANI_SYNC_PROXY") or None)
        if thumb_limit_bytes is None:
            raw_limit = os.environ.get("ANI_SYNC_THUMB_LIMIT_MB") or "100"
            try:
                thumb_limit_bytes = int(float(raw_limit) * 1024 * 1024)
            except ValueError:
                thumb_limit_bytes = DEFAULT_THUMB_LIMIT_BYTES
        self.limit_bytes = max(1, int(thumb_limit_bytes))
        self._transport = transport
        self._clock = clock
        self._client: httpx.AsyncClient | None = None
        self._semaphore = asyncio.Semaphore(max(1, concurrency))
        self._locks: dict[str, asyncio.Lock] = {}
        self._total_bytes: int | None = None

    # ---------- HTTP 客户端与基础请求 ----------

    def _get_client(self) -> httpx.AsyncClient:
        if self._client is None:
            self._client = httpx.AsyncClient(
                base_url=self.base_url,
                proxy=self.proxy,
                timeout=httpx.Timeout(20.0, connect=8.0),
                follow_redirects=True,
                trust_env=False,
                headers={"User-Agent": USER_AGENT},
                transport=self._transport,
            )
        return self._client

    async def aclose(self) -> None:
        if self._client is not None:
            await self._client.aclose()
            self._client = None

    async def _request_json(self, method: str, path: str, **kwargs) -> dict:
        client = self._get_client()
        try:
            response = await client.request(method, path, **kwargs)
        except httpx.HTTPError as error:
            raise UpstreamError(f"Bangumi 请求失败（{type(error).__name__}）") from error
        if response.status_code != 200:
            raise UpstreamError(f"Bangumi 返回 {response.status_code}")
        try:
            data = response.json()
        except ValueError as error:
            raise UpstreamError("Bangumi 返回的不是合法 JSON") from error
        if not isinstance(data, dict):
            raise UpstreamError("Bangumi 返回格式异常")
        return data

    def _cached_items(self, kind: str, key: str) -> tuple[list[dict], float] | None:
        cached = self.store.cache_get(kind, key)
        if cached is None:
            return None
        payload, fetched_at = cached
        try:
            items = json.loads(payload)
        except ValueError:
            return None
        if not isinstance(items, list):
            return None
        return items, fetched_at

    # ---------- 目录：季度 / 搜索 / 详情 ----------

    async def season(self, year: int, season: str) -> dict:
        season = (season or "").strip().upper()
        if season not in SEASON_MONTHS:
            raise ValueError("season 只能是 WINTER / SPRING / SUMMER / FALL")
        key = f"{year}:{season}"
        now = self._clock()
        cached = self._cached_items("season", key)
        if cached and now - cached[1] < SEASON_TTL_SECONDS:
            return self._season_response(year, season, cached[0], cached[1], cached=True, stale=False)
        try:
            items = await self._fetch_season(year, season)
        except UpstreamError:
            if cached:
                return self._season_response(year, season, cached[0], cached[1], cached=True, stale=True)
            raise
        fetched_at = self._clock()
        self.store.cache_put("season", key, items, fetched_at)
        return self._season_response(year, season, items, fetched_at, cached=False, stale=False)

    @staticmethod
    def _season_response(
        year: int, season: str, items: list[dict], fetched_at: float, *, cached: bool, stale: bool
    ) -> dict:
        return {
            "year": year,
            "season": season,
            "items": items,
            "fetched_at": _iso(fetched_at),
            "cached": cached,
            "stale": stale,
        }

    async def _fetch_season(self, year: int, season: str) -> list[dict]:
        fetched: list[dict] = []
        for month in SEASON_MONTHS[season]:
            offset = 0
            for _ in range(10):  # 单月最多 1000 条，足够
                page = await self._request_json(
                    "GET",
                    "/v0/subjects",
                    params={
                        "type": "2",
                        "sort": "date",
                        "year": str(year),
                        "month": str(month),
                        "limit": "100",
                        "offset": str(offset),
                    },
                )
                data = page.get("data") or []
                if not isinstance(data, list) or not data:
                    break
                fetched.extend(item for item in data if isinstance(item, dict))
                total = int(page.get("total") or 0)
                offset += len(data)
                if offset >= total:
                    break
        mapped: dict[int, dict] = {}
        covers: list[tuple[int, str]] = []
        for subject in fetched:
            item = map_subject(subject, year, season)
            if item is None:
                continue
            mapped[item["bgm_id"]] = item
            if item["cover_url"]:
                covers.append((item["bgm_id"], item["cover_url"]))
        self.store.remember_covers(covers)
        return sorted(mapped.values(), key=lambda entry: (entry["start_date"], entry["bgm_id"]))

    async def search(self, query: str) -> dict:
        q = " ".join((query or "").split())
        if not q:
            raise ValueError("搜索关键词不能为空")
        key = q.lower()
        now = self._clock()
        cached = self._cached_items("search", key)
        if cached and now - cached[1] < SEARCH_TTL_SECONDS:
            return self._search_response(q, cached[0], cached[1], cached=True, stale=False)
        try:
            page = await self._request_json(
                "POST",
                "/v0/search/subjects",
                params={"limit": "30"},
                json={"keyword": q, "sort": "match", "filter": {"type": [2], "nsfw": False}},
            )
        except UpstreamError:
            if cached:
                return self._search_response(q, cached[0], cached[1], cached=True, stale=True)
            raise
        items: list[dict] = []
        covers: list[tuple[int, str]] = []
        for subject in page.get("data") or []:
            if not isinstance(subject, dict):
                continue
            year, season = season_from_date(subject.get("date") or "")
            item = map_subject(subject, year, season)
            if item is None:
                continue
            items.append(item)
            if item["cover_url"]:
                covers.append((item["bgm_id"], item["cover_url"]))
        self.store.remember_covers(covers)
        fetched_at = self._clock()
        self.store.cache_put("search", key, items, fetched_at)
        return self._search_response(q, items, fetched_at, cached=False, stale=False)

    @staticmethod
    def _search_response(
        query: str, items: list[dict], fetched_at: float, *, cached: bool, stale: bool
    ) -> dict:
        return {
            "query": query,
            "items": items,
            "fetched_at": _iso(fetched_at),
            "cached": cached,
            "stale": stale,
        }

    async def subject(self, bgm_id: int) -> dict:
        key = str(bgm_id)
        now = self._clock()
        cached = self.store.cache_get("subject", key)
        cached_item: dict | None = None
        cached_at = 0.0
        if cached is not None:
            try:
                parsed = json.loads(cached[0])
            except ValueError:
                parsed = None
            if isinstance(parsed, dict):
                cached_item, cached_at = parsed, cached[1]
        if cached_item is not None and now - cached_at < SUBJECT_TTL_SECONDS:
            return self._subject_response(cached_item, cached_at, cached=True, stale=False)
        try:
            subject = await self._request_json("GET", f"/v0/subjects/{bgm_id}")
        except UpstreamError:
            if cached_item is not None:
                return self._subject_response(cached_item, cached_at, cached=True, stale=True)
            raise
        year, season = season_from_date(subject.get("date") or "")
        item = map_subject(subject, year, season, include_summary=True)
        if item is None:
            raise UpstreamError("Bangumi 作品数据异常")
        if item["cover_url"]:
            self.store.remember_covers([(item["bgm_id"], item["cover_url"])])
        fetched_at = self._clock()
        self.store.cache_put("subject", key, item, fetched_at)
        return self._subject_response(item, fetched_at, cached=False, stale=False)

    @staticmethod
    def _subject_response(item: dict, fetched_at: float, *, cached: bool, stale: bool) -> dict:
        return {"item": item, "fetched_at": _iso(fetched_at), "cached": cached, "stale": stale}

    # ---------- 缩略图缓存 ----------

    @staticmethod
    def _parse_bgm_id(value: str) -> int | None:
        text = (value or "").strip()
        if text.startswith("bgm:"):
            text = text[4:]
        if not text.isdigit():
            return None
        number = int(text)
        return number if 0 < number <= 10**12 else None

    def _thumb_path(self, size: int, source_url: str) -> Path:
        digest = hashlib.sha256(source_url.encode("utf-8")).hexdigest()
        return self.thumbs_dir / str(size) / f"{digest}.img"

    @staticmethod
    def _media_type(path: Path) -> str:
        try:
            with open(path, "rb") as handle:
                head = handle.read(16)
        except OSError:
            return "image/jpeg"
        return sniff_image(head) or "image/jpeg"

    def _scan_thumb_files(self) -> list[tuple[float, int, str]]:
        files: list[tuple[float, int, str]] = []
        for size in THUMB_SIZES:
            folder = self.thumbs_dir / str(size)
            if not folder.is_dir():
                continue
            try:
                with os.scandir(folder) as entries:
                    for entry in entries:
                        try:
                            if not entry.is_file() or entry.name.endswith(".tmp"):
                                continue
                            stat = entry.stat()
                            files.append((stat.st_mtime, stat.st_size, entry.path))
                        except OSError:
                            continue
            except OSError:
                continue
        return files

    def _ensure_total(self) -> int:
        if self._total_bytes is None:
            self._total_bytes = sum(size for _, size, _ in self._scan_thumb_files())
        return self._total_bytes

    @staticmethod
    def _touch(path: Path) -> None:
        try:
            stat = path.stat()
            if time.time() - stat.st_mtime > 3600:
                os.utime(path, None)
        except OSError:
            pass

    async def _download_thumb(self, url: str) -> bytes:
        client = self._get_client()
        try:
            response = await client.get(url)
        except httpx.HTTPError as error:
            raise UpstreamError(f"缩略图下载失败（{type(error).__name__}）") from error
        if response.status_code != 200:
            raise UpstreamError(f"缩略图上游返回 {response.status_code}")
        data = response.content
        if not data:
            raise UpstreamError("缩略图内容为空")
        if len(data) > THUMB_MAX_BYTES:
            raise UpstreamError("缩略图文件过大")
        if sniff_image(data[:16]) is None:
            raise UpstreamError("上游返回的不是图片")
        return data

    async def thumb(self, anime_ref: str, size: int) -> tuple[Path, str]:
        if size not in THUMB_SIZES:
            raise ValueError("s 只能是 200 或 400")
        bgm_id = self._parse_bgm_id(anime_ref)
        if bgm_id is None:
            raise NotFoundError("封面不存在")
        cover_url = self.store.cover_url_for_bgm(bgm_id)
        if not cover_url:
            try:
                await self.subject(bgm_id)
            except (UpstreamError, ValueError):
                raise NotFoundError("封面不存在") from None
            cover_url = self.store.cover_url_for_bgm(bgm_id)
        source = thumb_source_url(cover_url or "", size)
        if not source:
            raise NotFoundError("封面不存在")

        target = self._thumb_path(size, source)
        if target.is_file() and target.stat().st_size > 0:
            self._touch(target)
            return target, self._media_type(target)

        lock = self._locks.setdefault(str(target), asyncio.Lock())
        async with lock:
            if target.is_file() and target.stat().st_size > 0:
                self._touch(target)
                return target, self._media_type(target)
            async with self._semaphore:
                data = await self._download_thumb(source)
            self._ensure_total()  # 首次写入前先扫描已有文件，避免把刚写入的算两遍
            target.parent.mkdir(parents=True, exist_ok=True)
            temporary = target.with_name(f"{target.name}.{uuid4().hex}.tmp")
            try:
                temporary.write_bytes(data)
                os.replace(temporary, target)
            finally:
                try:
                    temporary.unlink(missing_ok=True)
                except OSError:
                    pass
            total = self._ensure_total() + len(data)
            self._total_bytes = total
            self._evict(protect=str(target))
            return target, self._media_type(target)

    def _evict(self, protect: str | None = None) -> None:
        total = self._ensure_total()
        if total <= self.limit_bytes:
            return
        for _mtime, size, path in sorted(self._scan_thumb_files()):
            if total <= self.limit_bytes:
                break
            if path == protect:
                continue
            try:
                os.remove(path)
                total -= size
            except OSError:
                continue
        self._total_bytes = total

    def clear_thumbs(self) -> dict:
        removed = 0
        freed = 0
        for _mtime, size, path in self._scan_thumb_files():
            try:
                os.remove(path)
                removed += 1
                freed += size
            except OSError:
                continue
        self._total_bytes = 0
        return {"removed_files": removed, "freed_bytes": freed}

    def stats(self) -> dict:
        files = self._scan_thumb_files()
        total = sum(size for _, size, _ in files)
        self._total_bytes = total
        return {
            "files": len(files),
            "bytes": total,
            "limit_bytes": self.limit_bytes,
            "directory": str(self.thumbs_dir),
        }
