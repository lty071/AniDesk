"""从只读的 AniDesk C 版数据库导出同步快照。生成的 JSON 包含个人记录，请留在本机。

用法示例：python tools/snapshot_from_db.py --db ./data/anidesk.db --out snapshot.json
"""
from __future__ import annotations

import argparse
import json
import sqlite3
import sys
import urllib.request
from pathlib import Path


def build_snapshot(db_path: str) -> dict:
    uri = Path(db_path).resolve().as_uri() + "?mode=ro"
    con = sqlite3.connect(uri, uri=True)
    con.row_factory = sqlite3.Row
    try:
        follows = [
            {
                "anime_id": r["anime_id"],
                "title_cn": r["title_cn"] or "",
                "title_native": r["title_native"] or "",
                "cover_url": r["cover_url"] or "",
                "bgm_id": r["bgm_id"],
                "season_year": r["season_year"] or 0,
                "season": r["season"] or "",
                "added_at": r["added_at"] or "",
                "updated_at": r["updated_at"],
            }
            for r in con.execute(
                """SELECT f.anime_id, a.title_cn, a.title_native, a.cover_url, a.bgm_id,
                          a.season_year, a.season, f.created_at AS added_at, f.updated_at
                   FROM follow_records f JOIN anime a ON a.id = f.anime_id
                   ORDER BY f.anime_id"""
            )
        ]
        backlog = [
            {
                "anime_id": r["anime_id"],
                "title_cn": r["title_cn"] or "",
                "title_native": r["title_native"] or "",
                "cover_url": r["cover_url"] or "",
                "bgm_id": r["bgm_id"],
                "watched_episode": r["watched_episode"],
                "added_at": "",
                "updated_at": r["updated_at"],
            }
            for r in con.execute(
                """SELECT b.anime_id, a.title_cn, a.title_native, a.cover_url, a.bgm_id,
                          b.watched_episode, b.updated_at
                   FROM backlog_records b JOIN anime a ON a.id = b.anime_id
                   ORDER BY b.anime_id"""
            )
        ]
        watchable = (
            "SELECT anime_id FROM follow_records UNION SELECT anime_id FROM backlog_records"
        )
        progress = [
            {
                "anime_id": r["anime_id"],
                "title": r["title"] or "",
                "watched_episode": r["watched_episode"],
                "last_watched_episode": r["last_watched_episode"],
                "last_position_seconds": r["last_position_seconds"],
                "last_watch_completed": bool(r["last_watch_completed"]),
                "last_watched_at": r["last_watched_at"] or "",
                "browser_completed_at": r["browser_completed_at"] or "",
            }
            for r in con.execute(
                f"""SELECT p.anime_id,
                           COALESCE(NULLIF(a.title_cn, ''), a.title_native, '') AS title,
                           p.watched_episode, p.last_watched_episode, p.last_position_seconds,
                           p.last_watch_completed, p.last_watched_at, p.browser_completed_at
                    FROM browser_watch_progress p LEFT JOIN anime a ON a.id = p.anime_id
                    WHERE p.anime_id IN ({watchable})
                    ORDER BY p.anime_id"""
            )
        ]
    finally:
        con.close()
    return {"base_rev": 0, "follows": follows, "backlog": backlog, "progress": progress}


def push(url: str, token: str, payload: dict) -> dict:
    endpoint = url.rstrip("/") + "/api/sync"
    request = urllib.request.Request(
        endpoint,
        data=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        headers={"Authorization": f"Bearer {token}", "Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(request, timeout=15) as response:
        return json.loads(response.read().decode("utf-8"))


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description="Generate ani-sync snapshot from AniDesk C database")
    parser.add_argument("--db", required=True, help="anidesk.db 路径")
    parser.add_argument("--out", help="把生成的快照写到指定 JSON 文件")
    parser.add_argument("--push", help="服务端根地址，如 http://127.0.0.1:8000")
    parser.add_argument("--token", default="", help="Bearer 令牌（配合 --push）")
    parser.add_argument("--base-rev", type=int, default=0, help="客户端上次见到的服务端 rev")
    args = parser.parse_args()

    payload = build_snapshot(args.db)
    payload["base_rev"] = args.base_rev
    print(f"本地快照：追番 {len(payload['follows'])}，补番 {len(payload['backlog'])}，"
          f"观看记录 {len(payload['progress'])}")
    if args.out:
        Path(args.out).write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")
        print(f"已写入 {args.out}")
    if args.push:
        if not args.token:
            print("--push 需要同时提供 --token", file=sys.stderr)
            return 2
        result = push(args.push, args.token, payload)
        print(f"推送完成：rev={result['rev']} changed={result['changed']} "
              f"synced_at={result['synced_at']}")
        print(f"服务端状态：追番 {len(result['follows'])}，补番 {len(result['backlog'])}，"
              f"观看记录 {len(result['progress'])}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
