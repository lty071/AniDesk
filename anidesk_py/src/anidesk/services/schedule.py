from __future__ import annotations

from collections.abc import Iterable
from datetime import UTC, date, datetime, timedelta

from anidesk.domain.models import Anime, EpisodeSchedule, FollowedAnime
from .timeutil import parse_iso

WEEKDAYS = ("周一", "周二", "周三", "周四", "周五", "周六", "周日")


def _now(current_time: datetime | None) -> datetime:
    value = current_time or datetime.now(UTC)
    return value.replace(tzinfo=UTC) if value.tzinfo is None else value.astimezone(UTC)


def _valid_schedules(schedules: Iterable[EpisodeSchedule]) -> list[tuple[datetime, EpisodeSchedule]]:
    result: list[tuple[datetime, EpisodeSchedule]] = []
    for schedule in schedules:
        try:
            result.append((parse_iso(schedule.air_at), schedule))
        except (TypeError, ValueError, OverflowError):
            continue
    return sorted(result, key=lambda pair: (pair[0], pair[1].episode))


def next_airing(
    item: FollowedAnime, current_time: datetime | None = None
) -> tuple[int, str] | None:
    """Return the next confirmed future airing; an active manual override wins.

    Expired or invalid manual overrides have no next airing until cleared. A
    manual time without a corresponding future schedule has episode number 0.
    """
    now = _now(current_time)
    upcoming = [schedule for air_time, schedule in _valid_schedules(item.schedules) if air_time > now]
    if item.follow.manual_air_at:
        try:
            if parse_iso(item.follow.manual_air_at) <= now:
                return None
        except (TypeError, ValueError, OverflowError):
            return None
        return (upcoming[0].episode if upcoming else 0, item.follow.manual_air_at)
    if not upcoming:
        return None
    return upcoming[0].episode, upcoming[0].air_at


def broadcast_weekday(
    anime: Anime,
    schedules: Iterable[EpisodeSchedule] = (),
    manual_air_at: str | None = None,
    current_time: datetime | None = None,
) -> str:
    """Show a local airing weekday, labelling premiere-only inference clearly."""
    if manual_air_at:
        try:
            return WEEKDAYS[parse_iso(manual_air_at).astimezone().weekday()]
        except (TypeError, ValueError, OverflowError):
            pass
    now = _now(current_time)
    valid = _valid_schedules(schedules)
    upcoming = [air_time for air_time, _schedule in valid if air_time >= now]
    if upcoming:
        return WEEKDAYS[upcoming[0].astimezone().weekday()]
    recent = [air_time for air_time, _schedule in valid if now - timedelta(days=14) <= air_time < now]
    if recent:
        return WEEKDAYS[recent[-1].astimezone().weekday()]
    try:
        # A premiere date has no timezone: do not shift it as if it were UTC.
        premiere = date.fromisoformat(anime.start_date)
    except (TypeError, ValueError):
        return "未获取"
    return f"{WEEKDAYS[premiere.weekday()]}（首播推算）"
