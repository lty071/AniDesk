# 在树莓派上部署 ani-sync v0.2.0

ani-sync 在自己的设备上保存一套追番、补番和观看进度，向 Android 客户端提供番剧搜索、季度目录、详情与封面缩略图。服务使用 FastAPI 和 SQLite。手机端播放地址留在手机上。

[下载树莓派部署包](https://github.com/lty071/AniDesk/releases/download/android-v0.6.0/ani-sync-v0.2.0.zip) · [Android 安装与连接](https://github.com/lty071/AniDesk/blob/android-v0.6.0/AniDesk-Android/README.md) · [校验文件](https://github.com/lty071/AniDesk/releases/download/android-v0.6.0/SHA256SUMS.txt)

## 1. 准备目录

以下步骤面向运行 64 位 Raspberry Pi OS、已装好 Docker Engine、Docker Compose v2、Python 3 和 unzip 的树莓派。构建镜像时需要访问镜像仓库和 Python 软件源。先运行 `docker compose version` 确认命令可用。

将部署包放入树莓派的工作目录，执行以下命令。若已克隆仓库，可直接进入仓库的 `ani-sync/` 目录。

```sh
unzip ani-sync-v0.2.0.zip
cd ani-sync
```

## 2. 首次配置

模板默认只在本机监听。需要手机直接连接时，先用 `hostname -I` 确认树莓派在手机所在局域网中的 IPv4 地址。以下命令交互读取该地址，生成随机令牌并创建只允许当前用户读取和写入的 `.env`。直接回车则仅允许本机连接。已有配置文件时脚本会拒绝覆盖。

```sh
umask 077
python3 - <<'PY'
from ipaddress import IPv4Address
from pathlib import Path
from secrets import token_urlsafe

with open("/dev/tty", encoding="utf-8") as tty:
    print("输入树莓派局域网 IPv4 地址，回车仅在本机使用", flush=True)
    addr = IPv4Address(tty.readline().strip() or "127.0.0.1")
if not addr.is_private or addr.is_unspecified or addr.is_multicast:
    raise SystemExit("请使用内网或回环地址")
template = Path(".env.example").read_text(encoding="utf-8")
with open(".env", "x", encoding="utf-8") as dest:
    dest.write(template.replace("ANI_SYNC_TOKEN=\n", "ANI_SYNC_TOKEN=" + token_urlsafe(32) + "\n")
               .replace("ANI_SYNC_BIND=127.0.0.1", "ANI_SYNC_BIND=" + str(addr)))
PY
```

用 `nano .env` 在本机查看配置，将 `ANI_SYNC_TOKEN=` 后的值填入手机。请勿将配置文件、终端截图、数据库、快照或令牌发到公开仓库和问题区。若令牌曾被他人看到，请在本机更换并同步修改所有客户端。

## 3. 启动并连接

首次部署时创建空的数据目录。容器使用 UID 1000 写入数据。下面的目录权限命令只用于新目录。

```sh
sudo install -d -m 700 -o 1000 -g 1000 data
docker compose config --quiet
docker compose up -d --build
docker compose ps
```

等容器状态变为 `healthy`。在树莓派上可用以下命令验证服务是否启动。

```sh
docker compose exec -T ani-sync python -c "import urllib.request; print(urllib.request.urlopen('http://127.0.0.1:8000/health', timeout=3).read().decode())"
```

在同一可信局域网内打开手机上的 AniDesk。在「设置」里填入 `http://<树莓派局域网地址>:8000` 和访问令牌，点「测试连接」再「保存」。打开「追番」确认能读取名单。手机里的 `127.0.0.1` 指手机本身。

- **手机连不上**　检查 `ANI_SYNC_BIND` 是否绑定到了正确的树莓派局域网地址，再检查防火墙、无线网络隔离和端口占用。更改 `.env` 后运行 `docker compose up -d --force-recreate`。
- **测试成功但名单未授权**　`/health` 只验证服务可达。其余数据接口要求 `Authorization: Bearer <令牌>`。所有持有同一令牌的客户端可读写同一份数据。
- **名单正常但目录加载失败**　检查树莓派是否能访问 Bangumi。可选的 `ANI_SYNC_PROXY` 需要填容器能访问的代理地址。容器里的回环地址指容器自己。
- **远程使用**　请通过受保护的专用网络或 HTTPS 反向代理访问。直接使用 HTTP 会明文传输令牌和记录，请勿将 8000 端口直接开放到公网。

## 4. 备份和升级

`data/ani-sync.db` 存储名单、进度与目录缓存，`data/thumbs/` 保存缩略图。缩略图默认上限 100 MB，可用 `ANI_SYNC_THUMB_LIMIT_MB` 修改。备份和升级前停止服务并保留整个 `data/` 和 `.env`。备份中含令牌和观看记录，请存到私有位置。

```sh
docker compose stop
umask 077
sudo tar -czf - data .env > "../ani-sync-private-$(date +%Y%m%d-%H%M%S).tar.gz"
docker compose start
```

升级时准备新目录，保留旧版配置和完整数据副本。旧版使用主机网络时，请为新模板补充 `ANI_SYNC_BIND`，并检查代理地址。停止旧服务后在新目录运行 `docker compose up -d --build`。同一时间只让一个服务写入数据库。

## 开发与接口

在单独的 Python 3.13 虚拟环境中执行 `python -m pip install -r requirements-dev.txt` 和 `python -m pytest -q`。测试使用临时数据库和模拟的上游响应。启动开发服务前在环境中设置 `ANI_SYNC_TOKEN`，再运行 `python -m uvicorn app.main:app --host 127.0.0.1 --port 8000 --workers 1`。Docker Compose 会读取 `.env`，直接运行 Python 时需自行配置环境变量。

| 用途 | 接口 |
| --- | --- |
| 健康检查 | `GET /health` |
| 拉取状态与合并快照 | `GET /api/state`、`POST /api/sync` |
| 追番与补番 | `PUT` 或 `DELETE /api/follows/{anime_id}`、`/api/backlog/{anime_id}` |
| 观看进度 | `PUT /api/progress/{anime_id}` |
| 季度、搜索、详情 | `GET /api/catalog/season`、`/api/catalog/search`、`/api/catalog/subject/{bgm_id}` |
| 缩略图和缓存 | `GET /api/thumbs/{anime_id}`、`GET /api/cache/stats`、`DELETE /api/cache/thumbs` |

通过 `GET /api/state?since=<rev>` 可检查变化。提交完整快照时应使用上次读取的 `rev` 作为 `base_rev`。追番和补番名单都移除某部作品后，其进度也会清理。`tools/snapshot_from_db.py` 可从兼容的 C 版数据库只读导出个人快照，生成的 JSON 应保存在本机。
