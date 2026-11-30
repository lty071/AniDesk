"""Shared, portable schedule cache. Estimates never enter the personal database."""
from __future__ import annotations

import calendar
import json
import logging
import threading
from dataclasses import replace
from datetime import UTC, datetime, timedelta
from pathlib import Path

import httpx
from anidesk import __version__

from anidesk.domain.models import EpisodeSchedule, ScheduleSource
from anidesk.services.timeutil import parse_iso
from anidesk.services.completion import allows_projection
from anidesk.services.bangumi_bounds import fetch_bound, valid_date


class FallbackSchedules:
    sources = {
        "bangumi-data": "https://unpkg.com/bangumi-data@0.3/dist/data.json",
        "Bangumi": "https://api.bgm.tv/calendar",
    }

    def __init__(self, directory: Path, client=None):
        self.directory = directory
        self.client = client or httpx.Client(timeout=15, follow_redirects=True,
                                             headers={"User-Agent": f"AniDesk/{__version__}"})
        self.lock = threading.RLock()
        self.cache = {}
        self.attempts = {}
        self.bounds = {}
        try:
            raw = json.loads((directory / "completion.json").read_text(encoding="utf-8"))
            for key, value in raw.items():
                parse_iso(value["updated"])
                if value["end"] and not valid_date(value["end"]):
                    continue
                self.bounds[key] = value
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            pass
        for source in self.sources:
            try:
                value = json.loads((directory / f"{source}.json").read_text(encoding="utf-8"))
                parse_iso(value["updated"])
                self._validate(source, value["data"])
                self.cache[source] = value
            except (OSError, ValueError, KeyError, TypeError):
                pass

    @staticmethod
    def _validate(source, data):
        if source == "bangumi-data":
            if not isinstance(data, dict) or not isinstance(data.get("items"), list):
                raise ValueError("无效的 bangumi-data 数据")
            for row in data["items"]:
                if not isinstance(row, dict) or not isinstance(row.get("sites", []), list):
                    raise ValueError("无效的番组数据")
                if not isinstance(row.get("broadcast", ""), str) or not isinstance(row.get("end", ""), str):
                    raise ValueError("无效的放送规律")
        elif not isinstance(data, list):
            raise ValueError("无效的 Bangumi 放送数据")
        else:
            for group in data:
                if not isinstance(group, dict) or not isinstance(group.get("weekday"), dict) or not isinstance(group.get("items"), list):
                    raise ValueError("无效的星期数据")

    def refresh(self, force=False, now=None, items=()):
        now = now or datetime.now(UTC)
        # One fetch per source for all followed titles, including concurrent syncs.
        with self.lock:
            for source, url in self.sources.items():
                cached = self.cache.get(source)
                if not force and cached and now - parse_iso(cached["updated"]) < timedelta(hours=24):
                    continue
                if source in self.attempts and now - self.attempts[source] < timedelta(minutes=5):
                    continue
                self.attempts[source] = now
                try:
                    response = self.client.get(url)
                    response.raise_for_status()
                    data = response.json()
                    self._validate(source, data)
                    value = {"updated": now.isoformat(), "data": data}
                    self.directory.mkdir(parents=True, exist_ok=True)
                    target = self.directory / f"{source}.json"
                    temporary = target.with_suffix(".tmp")
                    temporary.write_text(json.dumps(value, ensure_ascii=False), encoding="utf-8")
                    temporary.replace(target)
                    self.cache[source] = value
                except Exception:
                    logging.getLogger(__name__).exception("备用日程刷新失败：%s", source)
            for item in items:
                if not item.anime.bgm_id or (item.airing_info and item.airing_info.end_date):
                    continue
                key = str(item.anime.bgm_id)
                cached = self.bounds.get(key)
                if not force and cached and now - parse_iso(cached["updated"]) < timedelta(hours=24):
                    continue
                attempt_key = "subject:" + key
                if attempt_key in self.attempts and now - self.attempts[attempt_key] < timedelta(minutes=5):
                    continue
                self.attempts[attempt_key] = now
                try:
                    bound = fetch_bound(self.client, item.anime.bgm_id)
                    values = {**self.bounds, key: {**bound, "updated": now.isoformat()}}
                    self.directory.mkdir(parents=True, exist_ok=True)
                    temporary = self.directory / "completion.tmp"
                    temporary.write_text(json.dumps(values, ensure_ascii=False), encoding="utf-8")
                    temporary.replace(self.directory / "completion.json")
                    self.bounds = values
                except Exception:
                    logging.getLogger(__name__).exception("Bangumi 完结资料刷新失败：%s", key)

    def decorate(self, items, now=None):
        now = now or datetime.now(UTC)
        # Cache values are replaced atomically; readers never wait for network IO.
        snapshot = self.cache.copy()
        data = snapshot.get("bangumi-data", {})
        by_id = {}
        for row in data.get("data", {}).get("items", []):
            if not isinstance(row, dict):
                continue
            for site in row.get("sites", []):
                if isinstance(site, dict) and site.get("site") == "bangumi":
                    by_id[str(site.get("id"))] = row
        weekdays = {}
        for group in snapshot.get("Bangumi", {}).get("data", []):
            if not isinstance(group, dict):
                continue
            day = group.get("weekday", {}).get("id")
            if isinstance(day, int) and 1 <= day <= 7:
                for row in group.get("items", []):
                    if isinstance(row, dict):
                        weekdays[str(row.get("id"))] = day
        result = []
        for item in items:
            row = by_id.get(str(item.anime.bgm_id))
            bound = self.bounds.get(str(item.anime.bgm_id), {})
            end, reason = bound.get("end", ""), bound.get("note", "")
            # Explicit end metadata takes precedence over a weekly estimate.
            if row and row.get("end") and (not end or reason.startswith("预计")):
                try:
                    end = parse_iso(row["end"]).astimezone().date().isoformat()
                    reason = "bangumi-data 结束日期"
                except (ValueError, TypeError):
                    pass
            if item.airing_info and (item.airing_info.end_date or item.airing_info.status in {"FINISHED", "CANCELLED"}):
                end, reason = "", ""
            if not end and not item.airing_info:
                start = valid_date(item.anime.start_date)
                limits = []
                if start:
                    limits.append(start + timedelta(days=180))
                calendar_updated = snapshot.get("Bangumi", {}).get("updated")
                if calendar_updated:
                    limits.append(parse_iso(calendar_updated).date() + timedelta(days=35))
                if limits:
                    end = min(limits).isoformat()
                    reason = "完结资料不足，仅在参考期限内排期，请同步或手动设置时间"
            has_confirmed_future = any(s.source != ScheduleSource.ESTIMATED and self._future(s.air_at, now) for s in item.schedules)
            if has_confirmed_future or item.follow.manual_air_at:
                end, reason = "", ""
            if end != item.projection_end or reason != item.projection_note:
                item = replace(item, projection_end=end, projection_note=reason)
            schedules = [s for s in item.schedules if s.source != ScheduleSource.ESTIMATED]
            note = ""
            has_future = any(self._future(s.air_at, now) for s in schedules)
            if not item.follow.manual_air_at and not has_future:
                row = by_id.get(str(item.anime.bgm_id))
                estimated = self._estimates(item.anime.id, row, data.get("updated"), now)
                estimated = [s for s in estimated if allows_projection(item, parse_iso(s.air_at))]
                if estimated:
                    # Avoid mixing two sources on the same day.
                    confirmed = set()
                    for schedule in schedules:
                        try:
                            confirmed.add(parse_iso(schedule.air_at).astimezone().date())
                        except (ValueError, TypeError):
                            pass
                    schedules += [s for s in estimated if parse_iso(s.air_at).astimezone().date() not in confirmed]
                    note = "预计日程 · bangumi-data（首播规律，非平台上线时间） · 更新于 " + parse_iso(data["updated"]).astimezone().strftime("%m-%d %H:%M")
                    if now - parse_iso(data["updated"]) > timedelta(days=7):
                        note += " · 数据可能过期"
                elif str(item.anime.bgm_id) in weekdays:
                    note = "周" + "一二三四五六日"[weekdays[str(item.anime.bgm_id)] - 1] + " · Bangumi · 时间未知（星期参考）"
                    if now - parse_iso(snapshot["Bangumi"]["updated"]) > timedelta(days=7):
                        note += " · 数据可能过期"
                else:
                    note = "日程暂未获取，可手动设置时间"
                if not allows_projection(item, now):
                    note = "停止自动排期 · " + (reason or "放送已结束") + (f" · {end}" if end else "")
                elif reason and end:
                    note += f" · {reason} {end}"
            weekday = weekdays.get(str(item.anime.bgm_id))
            result.append(item if schedules == item.schedules and note == item.schedule_note and weekday == item.broadcast_weekday
                          else replace(item, schedules=schedules, schedule_note=note, broadcast_weekday=weekday))
        return result

    @staticmethod
    def _future(value, now):
        try:
            return parse_iso(value) > now
        except (ValueError, TypeError):
            return False

    @staticmethod
    def _estimates(anime_id, row, updated, now):
        if not row or not updated:
            return []
        try:
            rule = row.get("broadcast", "").split("/")
            if len(rule) != 3 or rule[0] != "R" or rule[2] not in {"P0D", "P1D", "P7D", "P1M"}:
                return []
            start = parse_iso(rule[1])
            # Never project forever from abandoned metadata. A fresh fetch alone
            # does not prove that an old, open-ended series is still airing.
            end = parse_iso(row["end"]) if row.get("end") else start + timedelta(days=180)
            end = min(end, now + timedelta(days=35))
            lower = now - timedelta(days=8)
            instant = start
            result = []
            for index in range(10000):
                if instant > end:
                    break
                if instant >= lower:
                    result.append(EpisodeSchedule(
                        f"estimated:{anime_id}:{instant.isoformat()}", anime_id, 0,
                        instant.isoformat(), ScheduleSource.ESTIMATED, updated))
                if rule[2] == "P0D":
                    break
                if rule[2] == "P1M":
                    month_index = start.year * 12 + start.month - 1 + index + 1
                    year, month = divmod(month_index, 12)
                    instant = start.replace(year=year, month=month + 1,
                                            day=min(start.day, calendar.monthrange(year, month + 1)[1]))
                else:
                    instant += timedelta(days=7 if rule[2] == "P7D" else 1)
            return result
        except (ValueError, TypeError, OverflowError):
            return []
