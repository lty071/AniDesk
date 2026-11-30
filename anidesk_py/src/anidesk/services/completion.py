"""Only explicit provider metadata or a known final episode bounds projections."""
from datetime import datetime
from .timeutil import parse_iso


def allows_projection(item, instant: datetime) -> bool:
    day = instant.date().isoformat()
    if item.anime.start_date and day < item.anime.start_date:
        return False
    if item.projection_end and day > item.projection_end:
        return False
    info = item.airing_info
    if info is None:
        return True
    if info.status in {"FINISHED", "CANCELLED"}:
        return False
    if info.end_date and instant.date().isoformat() > info.end_date:
        return False
    if info.total_episodes:
        for schedule in item.schedules:
            if schedule.source.value != "estimated" and schedule.episode == info.total_episodes:
                try:
                    if instant > parse_iso(schedule.air_at):
                        return False
                except (ValueError, TypeError):
                    pass
    return True
