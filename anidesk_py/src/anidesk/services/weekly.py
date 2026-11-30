"""Calendar entries use actual local dates, never fabricated weekly recurrences."""
from dataclasses import dataclass
from datetime import UTC, date, datetime, timedelta
from .completion import allows_projection
from collections.abc import Iterable

from anidesk.domain.models import FollowedAnime
from .timeutil import parse_iso


@dataclass(frozen=True)
class WeekEntry:
    anime_id: str
    episode: int
    air_at: datetime | None
    manual: bool = False
    estimated: bool = False
    pending_date: date | None = None

    @property
    def day(self) -> date:
        return self.air_at.date() if self.air_at else self.pending_date

    @property
    def key(self) -> str:
        return f"{self.anime_id}|{self.air_at.isoformat() if self.air_at else self.pending_date}|{self.episode}|{self.manual}|{self.estimated}"


def week_start(day: date) -> date:
    return day - timedelta(days=day.weekday())


def calendar_entries(items: Iterable[FollowedAnime], start: date, timezone=None) -> list[WeekEntry]:
    end = start + timedelta(days=7)
    entries: dict[tuple, WeekEntry] = {}
    for item in items:
        if item.follow.manual_air_at:
            # A manual override is one event, and does not establish an episode number.
            times = [(0, item.follow.manual_air_at, True)]
        else:
            times = [(event.episode, event.air_at, False) for event in item.schedules]
        for episode, raw, manual in times:
            try:
                instant = parse_iso(raw).astimezone(timezone)
            except (TypeError, ValueError, OverflowError):
                continue
            if start <= instant.date() < end:
                estimated = not manual and any(s.air_at == raw and s.source.value == "estimated" for s in item.schedules)
                entries[(item.anime.id, instant, episode)] = WeekEntry(item.anime.id, episode, instant, manual, estimated)
    return sorted(entries.values(), key=lambda entry: (entry.air_at, entry.anime_id, entry.episode))


def display_entries(items: Iterable[FollowedAnime], start: date, timezone=None) -> list[WeekEntry]:
    """Weekday references are display-only; never fabricate an airing timestamp."""
    items = list(items)
    entries = calendar_entries(items, start, timezone)
    represented = {entry.anime_id for entry in entries}
    for item in items:
        if item.anime.id in represented or item.follow.manual_air_at or item.broadcast_weekday not in range(1, 8):
            continue
        # A known future schedule takes priority, including one in a later week.
        has_future = False
        for schedule in item.schedules:
            try:
                has_future |= parse_iso(schedule.air_at).astimezone(timezone).date() >= start
            except (ValueError, TypeError, OverflowError):
                pass
        if not has_future:
            pending_day = start + timedelta(days=item.broadcast_weekday - 1)
            if allows_projection(item, datetime.combine(pending_day, datetime.min.time(), tzinfo=timezone or UTC)):
                entries.append(WeekEntry(item.anime.id, 0, None, pending_date=pending_day))
    return entries
