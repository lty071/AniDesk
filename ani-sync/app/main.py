"""ani-sync HTTP 接口。

环境变量：
- ANI_SYNC_TOKEN           必填，Bearer 令牌。
- ANI_SYNC_DB              可选，SQLite 文件路径，默认 <项目>/data/ani-sync.db。
- ANI_SYNC_THUMBS_DIR      可选，缩略图缓存目录，默认 <ANI_SYNC_DB 所在目录>/thumbs。
- ANI_SYNC_THUMB_LIMIT_MB  可选，缩略图缓存总量上限（MB），默认 100。
- ANI_SYNC_PROXY           可选，回源 Bangumi（元数据 / 缩略图）时使用的 HTTP 代理。
- ANI_SYNC_BANGUMI_BASE    可选，Bangumi API 地址。
"""
from __future__ import annotations

import hmac
import os
import time
from contextlib import asynccontextmanager
from pathlib import Path

from fastapi import Depends, FastAPI, HTTPException, Query, Request
from fastapi.responses import FileResponse

from .bangumi import BangumiGateway, NotFoundError, UpstreamError
from .db import Store, utc_now
from .models import (
    BacklogIn, BacklogPut, FollowIn, FollowPut, ProgressIn, ProgressPut, SyncIn,
    check_anime_id,
)

DEFAULT_DB = Path(__file__).resolve().parent.parent / "data" / "ani-sync.db"
APP_VERSION = "0.2.0"


def create_app(
    token: str | None = None,
    db_path: str | Path | None = None,
    *,
    upstream_transport=None,
    thumb_limit_bytes: int | None = None,
    clock=None,
    proxy: str | None = None,
) -> FastAPI:
    token = os.environ.get("ANI_SYNC_TOKEN", "") if token is None else token
    if not token:
        raise RuntimeError("未配置 ANI_SYNC_TOKEN 环境变量")
    store = Store(db_path or os.environ.get("ANI_SYNC_DB") or DEFAULT_DB)
    thumbs_dir = Path(
        os.environ.get("ANI_SYNC_THUMBS_DIR") or Path(store.path).parent / "thumbs"
    )
    gateway = BangumiGateway(
        store,
        thumbs_dir,
        proxy=proxy,
        thumb_limit_bytes=thumb_limit_bytes,
        transport=upstream_transport,
        clock=clock or time.time,
    )

    @asynccontextmanager
    async def lifespan(_: FastAPI):
        yield
        await gateway.aclose()

    app = FastAPI(title="ani-sync", version=APP_VERSION, lifespan=lifespan)
    app.state.store = store
    app.state.gateway = gateway

    def authorize(request: Request) -> None:
        provided = request.headers.get("authorization", "")
        expected = "Bearer " + token
        if not hmac.compare_digest(provided.encode("utf-8"), expected.encode("utf-8")):
            raise HTTPException(
                status_code=401, detail="未授权",
                headers={"WWW-Authenticate": "Bearer"},
            )

    auth = [Depends(authorize)]

    def valid_id(anime_id: str) -> str:
        try:
            return check_anime_id(anime_id)
        except ValueError as error:
            raise HTTPException(status_code=400, detail=str(error)) from error

    @app.get("/health")
    def health() -> dict:
        return {"ok": True, "service": "ani-sync", "version": APP_VERSION, "time": utc_now()}

    # ---------- 名单 / 进度同步（PC 与手机共用） ----------

    @app.post("/api/sync", dependencies=auth)
    def sync(body: SyncIn) -> dict:
        return store.sync(
            body.base_rev,
            [item.model_dump() for item in body.follows],
            [item.model_dump() for item in body.backlog],
            [item.model_dump() for item in body.progress],
        )

    @app.get("/api/state", dependencies=auth)
    def get_state(since: int | None = Query(default=None, ge=0)) -> dict:
        current = store.state()
        changed = since is None or since != current["rev"]
        if not changed:
            return {"rev": current["rev"], "changed": False}
        return {"changed": True, **current}

    @app.put("/api/follows/{anime_id}", dependencies=auth)
    def put_follow(anime_id: str, body: FollowPut) -> dict:
        return store.put_follow(valid_id(anime_id), body.model_dump(exclude_none=True))

    @app.delete("/api/follows/{anime_id}", dependencies=auth)
    def delete_follow(anime_id: str) -> dict:
        return store.delete_follow(valid_id(anime_id))

    @app.put("/api/backlog/{anime_id}", dependencies=auth)
    def put_backlog(anime_id: str, body: BacklogPut) -> dict:
        return store.put_backlog(valid_id(anime_id), body.model_dump(exclude_none=True))

    @app.delete("/api/backlog/{anime_id}", dependencies=auth)
    def delete_backlog(anime_id: str) -> dict:
        return store.delete_backlog(valid_id(anime_id))

    @app.put("/api/progress/{anime_id}", dependencies=auth)
    def put_progress(anime_id: str, body: ProgressPut) -> dict:
        _id = valid_id(anime_id)
        try:
            return store.put_progress(_id, body.model_dump(exclude_none=True))
        except KeyError as error:
            raise HTTPException(status_code=404, detail=str(error.args[0])) from error

    # ---------- 目录代理（元数据来自 Bangumi API，缓存到 SQLite） ----------

    @app.get("/api/catalog/season", dependencies=auth)
    async def catalog_season(
        year: int = Query(ge=1900, le=2100),
        season: str = Query(min_length=1, max_length=16),
    ) -> dict:
        try:
            return await gateway.season(year, season)
        except ValueError as error:
            raise HTTPException(status_code=400, detail=str(error)) from error
        except UpstreamError as error:
            raise HTTPException(status_code=502, detail=str(error)) from error

    @app.get("/api/catalog/search", dependencies=auth)
    async def catalog_search(q: str = Query(min_length=1, max_length=100)) -> dict:
        try:
            return await gateway.search(q)
        except ValueError as error:
            raise HTTPException(status_code=400, detail=str(error)) from error
        except UpstreamError as error:
            raise HTTPException(status_code=502, detail=str(error)) from error

    @app.get("/api/catalog/subject/{bgm_id}", dependencies=auth)
    async def catalog_subject(bgm_id: int) -> dict:
        if bgm_id < 1 or bgm_id > 10**12:
            raise HTTPException(status_code=400, detail="作品编号无效")
        try:
            return await gateway.subject(bgm_id)
        except UpstreamError as error:
            raise HTTPException(status_code=502, detail=str(error)) from error

    # ---------- 缩略图（Bangumi 自带 /r/200、/r/400 小图，本地缓存可随时清理） ----------

    @app.get("/api/thumbs/{anime_id}", dependencies=auth)
    async def get_thumb(anime_id: str, s: int = Query(default=400)) -> FileResponse:
        try:
            file_path, media_type = await gateway.thumb(anime_id, s)
        except ValueError as error:
            raise HTTPException(status_code=400, detail=str(error)) from error
        except NotFoundError as error:
            raise HTTPException(status_code=404, detail=str(error)) from error
        except UpstreamError as error:
            raise HTTPException(status_code=502, detail=str(error)) from error
        return FileResponse(
            file_path,
            media_type=media_type,
            headers={"Cache-Control": "public, max-age=31536000, immutable"},
        )

    @app.get("/api/cache/stats", dependencies=auth)
    def cache_stats() -> dict:
        return {"thumbs": gateway.stats(), "catalog": store.cache_stats()}

    @app.delete("/api/cache/thumbs", dependencies=auth)
    def clear_thumbs() -> dict:
        return gateway.clear_thumbs()

    return app


app = create_app()
