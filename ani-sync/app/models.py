"""接口请求体的数据结构与校验。"""
from __future__ import annotations

import math

from pydantic import BaseModel, ConfigDict, Field, field_validator

from .db import ANIME_ID_PATTERN, MAX_EPISODE, MAX_POSITION, parse_ts

import re

_ID_RE = re.compile(ANIME_ID_PATTERN)


def check_anime_id(value: str) -> str:
    if not isinstance(value, str) or not _ID_RE.match(value):
        raise ValueError("作品编号无效")
    return value


def check_ts(value: str) -> str:
    if not isinstance(value, str):
        raise ValueError("时间格式无效")
    if value == "":
        return value
    try:
        parse_ts(value)
    except ValueError as error:
        raise ValueError("时间格式无效") from error
    return value


class FollowIn(BaseModel):
    model_config = ConfigDict(extra="ignore")
    anime_id: str
    title_cn: str = Field("", max_length=500)
    title_native: str = Field("", max_length=500)
    cover_url: str = Field("", max_length=2048)
    bgm_id: int | None = Field(None, ge=0, le=10**12)
    season_year: int = Field(0, ge=0, le=9999)
    season: str = Field("", max_length=16)
    added_at: str = ""
    updated_at: str

    @field_validator("anime_id")
    @classmethod
    def _id(cls, v: str) -> str:
        return check_anime_id(v)

    @field_validator("added_at", "updated_at")
    @classmethod
    def _ts(cls, v: str) -> str:
        return check_ts(v)

    @field_validator("updated_at")
    @classmethod
    def _required_ts(cls, v: str) -> str:
        if not v:
            raise ValueError("updated_at 不能为空")
        return v


class BacklogIn(BaseModel):
    model_config = ConfigDict(extra="ignore")
    anime_id: str
    title_cn: str = Field("", max_length=500)
    title_native: str = Field("", max_length=500)
    cover_url: str = Field("", max_length=2048)
    bgm_id: int | None = Field(None, ge=0, le=10**12)
    watched_episode: int = Field(0, ge=0, le=MAX_EPISODE)
    added_at: str = ""
    updated_at: str

    @field_validator("anime_id")
    @classmethod
    def _id(cls, v: str) -> str:
        return check_anime_id(v)

    @field_validator("added_at", "updated_at")
    @classmethod
    def _ts(cls, v: str) -> str:
        return check_ts(v)

    @field_validator("updated_at")
    @classmethod
    def _required_ts(cls, v: str) -> str:
        if not v:
            raise ValueError("updated_at 不能为空")
        return v


class ProgressIn(BaseModel):
    model_config = ConfigDict(extra="ignore")
    anime_id: str
    title: str = Field("", max_length=500)
    watched_episode: int = Field(0, ge=0, le=MAX_EPISODE)
    last_watched_episode: int = Field(0, ge=0, le=MAX_EPISODE)
    last_position_seconds: float = Field(0.0, ge=0, le=MAX_POSITION)
    last_watch_completed: bool = False
    last_watched_at: str = ""
    browser_completed_at: str = ""

    @field_validator("anime_id")
    @classmethod
    def _id(cls, v: str) -> str:
        return check_anime_id(v)

    @field_validator("last_watched_at", "browser_completed_at")
    @classmethod
    def _ts(cls, v: str) -> str:
        return check_ts(v)

    @field_validator("last_position_seconds")
    @classmethod
    def _finite(cls, v: float) -> float:
        if not math.isfinite(v):
            raise ValueError("播放位置无效")
        return v


class SyncIn(BaseModel):
    base_rev: int = Field(0, ge=0)
    follows: list[FollowIn] = Field(default_factory=list, max_length=5000)
    backlog: list[BacklogIn] = Field(default_factory=list, max_length=5000)
    progress: list[ProgressIn] = Field(default_factory=list, max_length=5000)


# ---------- 手机端可用的单条接口请求体 ----------

class FollowPut(BaseModel):
    model_config = ConfigDict(extra="ignore")
    title_cn: str = Field("", max_length=500)
    title_native: str = Field("", max_length=500)
    cover_url: str = Field("", max_length=2048)
    bgm_id: int | None = Field(None, ge=0, le=10**12)
    season_year: int = Field(0, ge=0, le=9999)
    season: str = Field("", max_length=16)
    added_at: str = ""
    updated_at: str | None = None

    @field_validator("added_at")
    @classmethod
    def _ts(cls, v: str) -> str:
        return check_ts(v)

    @field_validator("updated_at")
    @classmethod
    def _optional_ts(cls, v: str | None) -> str | None:
        return None if v is None else check_ts(v)


class BacklogPut(BaseModel):
    model_config = ConfigDict(extra="ignore")
    title_cn: str = Field("", max_length=500)
    title_native: str = Field("", max_length=500)
    cover_url: str = Field("", max_length=2048)
    bgm_id: int | None = Field(None, ge=0, le=10**12)
    watched_episode: int | None = Field(None, ge=0, le=MAX_EPISODE)
    added_at: str = ""
    updated_at: str | None = None

    @field_validator("added_at")
    @classmethod
    def _ts(cls, v: str) -> str:
        return check_ts(v)

    @field_validator("updated_at")
    @classmethod
    def _optional_ts(cls, v: str | None) -> str | None:
        return None if v is None else check_ts(v)


class ProgressPut(BaseModel):
    model_config = ConfigDict(extra="ignore")
    title: str | None = Field(None, max_length=500)
    watched_episode: int | None = Field(None, ge=0, le=MAX_EPISODE)
    last_watched_episode: int | None = Field(None, ge=0, le=MAX_EPISODE)
    last_position_seconds: float | None = Field(None, ge=0, le=MAX_POSITION)
    last_watch_completed: bool | None = None
    last_watched_at: str | None = None

    @field_validator("last_watched_at")
    @classmethod
    def _optional_ts(cls, v: str | None) -> str | None:
        return None if v is None else check_ts(v)

    @field_validator("last_position_seconds")
    @classmethod
    def _finite(cls, v: float | None) -> float | None:
        if v is not None and not math.isfinite(v):
            raise ValueError("播放位置无效")
        return v
