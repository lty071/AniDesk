import pytest
from fastapi.testclient import TestClient

from app.main import create_app

TOKEN = "test-only"
HEADERS = {"Authorization": f"Bearer {TOKEN}"}

T1 = "2026-12-01T00:00:00.000Z"
T2 = "2026-12-02T00:00:00.000Z"
T3 = "2026-12-03T00:00:00.000Z"
T0 = "2026-11-01T00:00:00.000Z"


@pytest.fixture
def client(tmp_path):
    app = create_app(token=TOKEN, db_path=tmp_path / "ani-sync.db")
    with TestClient(app) as test_client:
        yield test_client


def follow(aid, updated_at=T1, **extra):
    return {"anime_id": aid, "title_cn": f"番 {aid}", "updated_at": updated_at, **extra}


def backlog(aid, watched=0, updated_at=T1, **extra):
    return {"anime_id": aid, "title_cn": f"补 {aid}", "watched_episode": watched,
            "updated_at": updated_at, **extra}


def prog(aid, episode=0, position=0.0, at="", completed=False, watched=0, title="", **extra):
    return {"anime_id": aid, "title": title or f"番 {aid}", "watched_episode": watched,
            "last_watched_episode": episode, "last_position_seconds": position,
            "last_watch_completed": completed, "last_watched_at": at, **extra}


def sync(client, base_rev=0, follows=(), backlog_items=(), progress=()):
    response = client.post("/api/sync", headers=HEADERS, json={
        "base_rev": base_rev,
        "follows": list(follows),
        "backlog": list(backlog_items),
        "progress": list(progress),
    })
    assert response.status_code == 200, response.text
    return response.json()


def state(client, since=None):
    params = {} if since is None else {"since": since}
    response = client.get("/api/state", headers=HEADERS, params=params)
    assert response.status_code == 200, response.text
    return response.json()


def test_health_needs_no_token(client):
    response = client.get("/health")
    assert response.status_code == 200
    assert response.json()["ok"] is True


def test_api_requires_bearer_token(client):
    assert client.get("/api/state").status_code == 401
    assert client.get("/api/state", headers={"Authorization": "Bearer wrong"}).status_code == 401
    assert client.post("/api/sync", json={"follows": [], "backlog": [], "progress": []}).status_code == 401
    assert client.get("/api/state", headers=HEADERS).status_code == 200


def test_empty_state(client):
    body = state(client)
    assert body == {"rev": 0, "changed": True, "follows": [], "backlog": [], "progress": []}


def test_snapshot_roundtrip_and_rev(client):
    result = sync(
        client,
        follows=[
            follow("bgm:1", title_cn="药屋少女的呢喃 第三季", title_native="薬屋", bgm_id=1,
                   season_year=2026, season="FALL", added_at=T0),
            follow("bgm:2", T2),
        ],
        backlog_items=[backlog("bgm:12", watched=3, updated_at=T1)],
        progress=[
            prog("bgm:1", episode=11, position=1368.3, at=T2, title="药屋少女的呢喃 第三季"),
            prog("bgm:12", episode=5, position=12.5, at=T1),
        ],
    )
    assert result["changed"] is True
    assert result["rev"] == 1
    assert {f["anime_id"] for f in result["follows"]} == {"bgm:1", "bgm:2"}
    assert result["backlog"][0]["watched_episode"] == 3
    progress_by_id = {p["anime_id"]: p for p in result["progress"]}
    assert progress_by_id["bgm:1"]["last_watched_episode"] == 11
    assert progress_by_id["bgm:1"]["last_watch_completed"] is False
    assert progress_by_id["bgm:1"]["last_position_seconds"] == pytest.approx(1368.3)
    assert progress_by_id["bgm:1"]["last_watched_at"] == T2

    # 相同快照重复推送不产生新 rev
    again = sync(client, base_rev=1, follows=result["follows"],
                 backlog_items=result["backlog"], progress=result["progress"])
    assert again["changed"] is False
    assert again["rev"] == 1

    # since 等于当前 rev 时 unchanged，且不返回名单
    latest = state(client, since=1)
    assert latest == {"rev": 1, "changed": False}
    older = state(client, since=0)
    assert older["changed"] is True and len(older["follows"]) == 2


def test_progress_merge_rules(client):
    sync(client, follows=[follow("bgm:1", T0)], progress=[
        prog("bgm:1", episode=5, position=100.0, at=T1, watched=3)])
    rev = 1

    # 旧时间戳不会覆盖续播点，已看集数也不会回退
    stale = sync(client, base_rev=rev, follows=[follow("bgm:1", T0)], progress=[
        prog("bgm:1", episode=2, position=10.0, at=T0, watched=1)])
    assert stale["changed"] is False and stale["rev"] == 1
    p = stale["progress"][0]
    assert (p["last_watched_episode"], p["last_position_seconds"], p["watched_episode"]) == (5, 100.0, 3)

    # 新的时间戳即使集数更小（重看旧集）也更新续播点，但 watched_episode 取最大
    newer = sync(client, base_rev=1, follows=[follow("bgm:1", T0)], progress=[
        prog("bgm:1", episode=4, position=50.0, at=T2, watched=2)])
    assert newer["changed"] is True and newer["rev"] == 2
    p = newer["progress"][0]
    assert (p["last_watched_episode"], p["last_position_seconds"], p["watched_episode"]) == (4, 50.0, 3)

    # watched_episode 更大的会被采纳；完成事件时间取较新
    newer2 = sync(client, base_rev=2, follows=[follow("bgm:1", T0)], progress=[
        prog("bgm:1", episode=6, position=0.0, at=T3, completed=True, watched=6,
             browser_completed_at=T3)])
    p = newer2["progress"][0]
    assert p["watched_episode"] == 6
    assert p["last_watch_completed"] is True
    assert p["browser_completed_at"] == T3


def test_timestamp_format_compatibility(client):
    # +00:00 与 Z 两种写法按真实时间比较，而不是字符串比较
    sync(client, follows=[follow("bgm:1", T0)],
         progress=[prog("bgm:1", episode=3, position=10.0, at="2026-12-05T13:00:00+00:00")])
    result = sync(client, base_rev=1, follows=[follow("bgm:1", T0)],
                  progress=[prog("bgm:1", episode=4, position=20.0, at="2026-12-05T13:00:00.500Z")])
    p = result["progress"][0]
    assert p["last_watched_episode"] == 4
    result = sync(client, base_rev=2, follows=[follow("bgm:1", T0)],
                  progress=[prog("bgm:1", episode=2, position=1.0, at="2026-12-05T12:59:59.999+00:00")])
    p = result["progress"][0]
    assert p["last_watched_episode"] == 4 and result["changed"] is False


def test_backlog_watched_episode_lww_allows_decrease(client):
    sync(client, backlog_items=[backlog("bgm:12", watched=8, updated_at=T1)])
    decreased = sync(client, base_rev=1, backlog_items=[backlog("bgm:12", watched=5, updated_at=T2)])
    assert decreased["backlog"][0]["watched_episode"] == 5
    assert decreased["changed"] is True
    stale = sync(client, base_rev=2, backlog_items=[backlog("bgm:12", watched=9, updated_at=T0)])
    assert stale["backlog"][0]["watched_episode"] == 5
    assert stale["changed"] is False


def test_pc_removal_creates_tombstone(client):
    sync(client, follows=[follow("bgm:1"), follow("bgm:2")])
    removed = sync(client, base_rev=1, follows=[follow("bgm:1")])
    assert removed["rev"] == 2 and removed["changed"] is True
    assert [f["anime_id"] for f in removed["follows"]] == ["bgm:1"]
    # 旧设备再次带着已删作品推送（旧时间戳）不能复活它
    again = sync(client, base_rev=2, follows=[follow("bgm:1"), follow("bgm:2")])
    assert [f["anime_id"] for f in again["follows"]] == ["bgm:1"]
    assert again["changed"] is False and again["rev"] == 2


def test_phone_add_survives_pc_snapshot(client):
    sync(client, follows=[follow("bgm:1")])  # rev 1，PC base_rev 之后为 1

    # 手机新增追番（不带 updated_at，由服务端取当前时间）
    added = client.put("/api/follows/bgm:200", headers=HEADERS,
                       json={"title_cn": "手机加的番", "bgm_id": 200})
    assert added.status_code == 200
    body = added.json()
    assert body["applied"] is True and body["rev"] == 2
    assert body["follow"]["updated_at"]

    # PC 用 base_rev=1 推送没有 bgm:200 的快照，不能把它删掉
    result = sync(client, base_rev=1, follows=[follow("bgm:1")])
    assert {f["anime_id"] for f in result["follows"]} == {"bgm:1", "bgm:200"}
    assert result["rev"] == 2


def test_phone_delete_propagates_to_pc(client):
    sync(client, follows=[follow("bgm:1")])  # rev 1
    removed = client.delete("/api/follows/bgm:1", headers=HEADERS)
    assert removed.status_code == 200
    assert removed.json() == {"removed": True, "rev": 2}
    # 重复删除幂等
    assert client.delete("/api/follows/bgm:1", headers=HEADERS).json() == {"removed": False, "rev": 2}

    # PC 还带着旧名单来同步：拿到的是不含 bgm:1 的结果，且服务端保持删除
    result = sync(client, base_rev=1, follows=[follow("bgm:1")])
    assert result["follows"] == []
    assert result["rev"] == 2
    # PC 应用结果后下次不再推送它，状态稳定
    stable = sync(client, base_rev=2, follows=[])
    assert stable["changed"] is False and stable["rev"] == 2


def test_phone_put_progress_and_pc_pull(client):
    sync(client, follows=[follow("bgm:1", T0)], progress=[
        prog("bgm:1", episode=3, position=30.0, at=T1)])  # rev 1

    response = client.put("/api/progress/bgm:1", headers=HEADERS, json={
        "last_watched_episode": 5, "last_position_seconds": 300.0, "last_watch_completed": False})
    assert response.status_code == 200
    body = response.json()
    assert body["applied"] is True and body["rev"] == 2
    assert body["progress"]["last_watched_episode"] == 5
    assert body["progress"]["last_watched_at"]

    # PC 推送旧快照，返回给 PC 的权威状态是手机更新的进度
    result = sync(client, base_rev=1, follows=[follow("bgm:1", T0)], progress=[
        prog("bgm:1", episode=3, position=30.0, at=T1)])
    p = result["progress"][0]
    assert p["last_watched_episode"] == 5 and p["last_position_seconds"] == pytest.approx(300.0)
    assert result["rev"] == 2

    # 用更旧的时间改进度不会覆盖
    stale = client.put("/api/progress/bgm:1", headers=HEADERS, json={
        "last_watched_episode": 2, "last_position_seconds": 5.0, "last_watched_at": T0})
    assert stale.json()["applied"] is False
    assert stale.json()["progress"]["last_watched_episode"] == 5

    # 不在名单里的作品不能写进度
    missing = client.put("/api/progress/bgm:404", headers=HEADERS,
                         json={"last_watched_episode": 1})
    assert missing.status_code == 404


def test_phone_backlog_add_update_delete_and_progress_prune(client):
    assert client.put("/api/backlog/bgm:300", headers=HEADERS,
                      json={"title_cn": "补番 X", "watched_episode": 2}).json()["applied"] is True
    updated = client.put("/api/backlog/bgm:300", headers=HEADERS, json={"watched_episode": 4})
    assert updated.json()["applied"] is True
    assert updated.json()["backlog"]["watched_episode"] == 4

    put = client.put("/api/progress/bgm:300", headers=HEADERS,
                     json={"last_watched_episode": 4, "last_position_seconds": 60.0})
    assert put.status_code == 200
    assert put.json()["progress"]["title"] == "补番 X"

    pruned = client.delete("/api/backlog/bgm:300", headers=HEADERS)
    assert pruned.json()["removed"] is True
    current = state(client)
    assert current["backlog"] == [] and current["progress"] == []


def test_progress_pruned_when_follow_removed_but_kept_if_still_in_backlog(client):
    sync(client, follows=[follow("bgm:1", T0), follow("bgm:2", T0)],
         backlog_items=[backlog("bgm:2", 1, T0)],
         progress=[prog("bgm:1", 2, 10.0, T1), prog("bgm:2", 3, 20.0, T1)])
    # 取消追番 bgm:1，并把 bgm:2 移出追番但仍留在补番
    result = sync(client, base_rev=1, follows=[], backlog_items=[backlog("bgm:2", 1, T0)])
    ids = {p["anime_id"] for p in result["progress"]}
    assert ids == {"bgm:2"}


def test_validation_errors(client):
    bad = client.post("/api/sync", headers=HEADERS, json={
        "follows": [{"anime_id": "bgm:1", "updated_at": "not-a-time"}],
        "backlog": [], "progress": []})
    assert bad.status_code == 422
    bad2 = client.post("/api/sync", headers=HEADERS, json={
        "follows": [], "backlog": [], "progress": [
            {"anime_id": "bgm:1", "last_watched_episode": 100001}]})
    assert bad2.status_code == 422
    bad3 = client.put("/api/follows/bad%20id", headers=HEADERS, json={"title_cn": "x"})
    assert bad3.status_code == 400
