from __future__ import annotations

from datetime import UTC, datetime

import pytest

from anidesk.domain.models import EpisodeSchedule, FollowedAnime, FollowRecord
from anidesk.services.schedule import broadcast_weekday, next_airing
from anidesk.services.timeutil import parse_iso

NOW = datetime(2026, 9, 7, 4, tzinfo=UTC)
WEEKDAYS = ("周一", "周二", "周三", "周四", "周五", "周六", "周日")


def test_next_airing_skips_historical_and_invalid_episodes(anime) -> None:
    item = FollowedAnime(anime, FollowRecord(anime.id), [
        EpisodeSchedule("first", anime.id, 1, "2026-07-01T12:00:00Z"),
        EpisodeSchedule("invalid", anime.id, 2, "unknown"),
        EpisodeSchedule("later", anime.id, 13, "2026-09-21T12:00:00Z"),
        EpisodeSchedule("just-aired", anime.id, 11, "2026-09-07T04:00:00Z"),
        EpisodeSchedule("next", anime.id, 12, "2026-09-14T12:00:00Z"),
    ])

    assert next_airing(item, NOW) == (12, "2026-09-14T12:00:00Z")


def test_next_airing_compares_instants_across_offsets(anime) -> None:
    item = FollowedAnime(anime, FollowRecord(anime.id), [
        EpisodeSchedule("later", anime.id, 13, "2026-09-07T08:00:00Z"),
        EpisodeSchedule("next", anime.id, 12, "2026-09-07T14:00:00+08:00"),
    ])

    assert next_airing(item, NOW) == (12, "2026-09-07T14:00:00+08:00")


@pytest.mark.parametrize("schedules", [[], [EpisodeSchedule("old", "bgm:1", 1, "2026-07-01T12:00:00Z")]])
def test_next_airing_does_not_invent_future_dates(anime, schedules) -> None:
    assert next_airing(FollowedAnime(anime, FollowRecord(anime.id), schedules), NOW) is None


def test_future_manual_override_uses_upcoming_episode(anime) -> None:
    item = FollowedAnime(anime, FollowRecord(anime.id, manual_air_at="2026-09-10T12:00:00Z"), [
        EpisodeSchedule("old", anime.id, 1, "2026-07-01T12:00:00Z"),
        EpisodeSchedule("next", anime.id, 12, "2026-09-14T12:00:00Z"),
    ])
    assert next_airing(item, NOW) == (12, "2026-09-10T12:00:00Z")
    item.schedules = []
    assert next_airing(item, NOW) == (0, "2026-09-10T12:00:00Z")


@pytest.mark.parametrize("manual", ["invalid", "2026-09-07T04:00:00Z", "2026-07-01T12:00:00Z"])
def test_expired_or_invalid_manual_override_stays_in_control(anime, manual) -> None:
    item = FollowedAnime(anime, FollowRecord(anime.id, manual_air_at=manual), [
        EpisodeSchedule("next", anime.id, 12, "2026-09-14T12:00:00Z"),
    ])
    assert next_airing(item, NOW) is None
    item.follow.manual_air_at = None
    assert next_airing(item, NOW) == (12, "2026-09-14T12:00:00Z")


def test_weekday_prefers_next_actual_schedule_over_premiere(anime) -> None:
    schedules = [
        EpisodeSchedule("old", anime.id, 1, "2026-07-01T12:00:00Z"),
        EpisodeSchedule("later", anime.id, 13, "2026-09-22T12:00:00Z"),
        EpisodeSchedule("next", anime.id, 12, "2026-09-14T18:00:00Z"),
    ]
    expected = WEEKDAYS[parse_iso(schedules[2].air_at).astimezone().weekday()]
    assert broadcast_weekday(anime, schedules, current_time=NOW) == expected


def test_weekday_uses_manual_time_and_recent_schedule(anime) -> None:
    schedules = [
        EpisodeSchedule("older", anime.id, 9, "2026-08-30T12:00:00Z"),
        EpisodeSchedule("latest", anime.id, 10, "2026-09-02T12:00:00Z"),
    ]
    expected = WEEKDAYS[parse_iso(schedules[1].air_at).astimezone().weekday()]
    assert broadcast_weekday(anime, schedules, current_time=NOW) == expected
    manual = "2026-09-05T18:00:00Z"
    expected_manual = WEEKDAYS[parse_iso(manual).astimezone().weekday()]
    assert broadcast_weekday(anime, schedules, manual, NOW) == expected_manual


def test_weekday_labels_premiere_inference_and_unknown(anime) -> None:
    schedules = [EpisodeSchedule("old", anime.id, 1, "2026-07-02T12:00:00Z")]
    assert broadcast_weekday(anime, schedules, current_time=NOW) == "周三（首播推算）"
    assert broadcast_weekday(anime, [], "invalid", NOW) == "周三（首播推算）"
    anime.start_date = ""
    assert broadcast_weekday(anime, current_time=NOW) == "未获取"
