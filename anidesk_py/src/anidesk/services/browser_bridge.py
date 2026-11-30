"""Opt-in authenticated loopback bridge for the experimental browser extension."""
from datetime import UTC, datetime, timedelta
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit, urlunsplit
import hmac
import json
import re
import secrets
import threading
import math
import time

PORT = 18743


def parse_episode_url(url):
    if not isinstance(url, str) or len(url) > 2048:
        raise ValueError("播放地址无效")
    parsed = urlsplit(url)
    host = parsed.hostname or ""
    match = re.fullmatch(r"/play/(\d+)/(\d+)/(\d+)/?", parsed.path)
    if (parsed.scheme not in {"http", "https"} or parsed.username or parsed.password or parsed.port
            or not (host == "agedm.io" or host.endswith(".agedm.io")) or not match):
        raise ValueError("试用版仅支持 agedm.io/play/作品/线路/集数 地址")
    episode = int(match[3])
    if not 1 <= episode <= 100000:
        raise ValueError("集数无效")
    return episode, urlunsplit((parsed.scheme, host, parsed.path.rstrip('/'), '', ''))


def validate_completion(data):
    if not isinstance(data, dict):
        raise ValueError("记录格式无效")
    episode, url = parse_episode_url(data.get("url"))
    if type(data.get("episode")) is not int or data["episode"] != episode:
        raise ValueError("集数与地址不一致")
    if not isinstance(data.get("anime_id"), str) or not 1 <= len(data["anime_id"]) <= 200:
        raise ValueError("作品编号无效")
    if not isinstance(data.get("event_id"), str) or not re.fullmatch(r"[a-zA-Z0-9_-]{16,100}", data["event_id"]):
        raise ValueError("事件编号无效")
    instant = datetime.fromisoformat(str(data.get("completed_at", "")).replace('Z', '+00:00'))
    if instant.tzinfo is None or instant > datetime.now(UTC) + timedelta(minutes=5):
        raise ValueError("完成时间无效，请检查电脑时间")
    position = data.get('position_seconds', 0)
    if type(position) not in (int, float) or not math.isfinite(position) or not 0 <= position <= 86400:
        raise ValueError('播放位置无效')
    return {**data, "url": url, "position_seconds": float(position), "completed_at": instant.astimezone(UTC).isoformat(timespec='milliseconds')}


class BrowserBridge:
    def __init__(self, repository, directory: Path, on_complete=lambda _: None, port=PORT):
        self.repository = repository
        self.path = directory / 'browser-bridge.json'
        self.on_complete = on_complete
        self.port = port
        self.server = None
        self.thread = None
        self.token = ''
        self.tickets = {}
        self.ticket_lock = threading.Lock()

    def launch_url(self, anime_id, url):
        _, url = parse_episode_url(url)
        if not self.repository.is_browser_watchable(anime_id):
            raise ValueError('作品已不在追更或补番列表')
        self.start()
        ticket = secrets.token_urlsafe(32)
        with self.ticket_lock:
            self.tickets = {key: value for key, value in self.tickets.items() if value['expires'] > time.monotonic()}
            self.tickets[ticket] = {'anime_id': anime_id, 'url': url, 'expires': time.monotonic() + 120}
        return f'http://127.0.0.1:{self.server.server_port}/launch#{ticket}'

    def claim(self, ticket):
        if not isinstance(ticket, str) or not re.fullmatch(r'[A-Za-z0-9_-]{40,100}', ticket):
            raise ValueError('启动凭证无效')
        with self.ticket_lock:
            value = self.tickets.pop(ticket, None)
        if not value or value['expires'] <= time.monotonic():
            raise ValueError('启动已过期，请从 AniDesk 重新打开播放地址')
        if not self.repository.is_browser_watchable(value['anime_id']):
            raise ValueError('作品已不在追更或补番列表')
        return {'token': self.token, 'anime_id': value['anime_id'], 'url': value['url']}

    def start(self):
        if self.server:
            return
        if self.path.exists():
            config = json.loads(self.path.read_text(encoding='utf-8'))
            self.token = config['token']
            if not isinstance(self.token, str) or not re.fullmatch(r'[A-Za-z0-9_-]{40,100}', self.token):
                raise ValueError('浏览器连接配置无效')
        else:
            self.token = secrets.token_urlsafe(32)
        bridge = self

        class Handler(BaseHTTPRequestHandler):
            def setup(self):
                super().setup()
                self.connection.settimeout(5)

            def log_message(self, *args):
                pass  # Never log pairing credentials or watch URLs.

            def origin_allowed(self):
                origin = self.headers.get('Origin', '')
                return not origin or re.fullmatch(r'chrome-extension://[a-p]{32}', origin)

            def respond(self, status, payload):
                raw = json.dumps(payload, ensure_ascii=False).encode('utf-8')
                self.send_response(status)
                origin = self.headers.get('Origin', '')
                if origin and self.origin_allowed():
                    self.send_header('Access-Control-Allow-Origin', origin)
                    self.send_header('Vary', 'Origin')
                self.send_header('Cache-Control', 'no-store')
                self.send_header('Content-Type', 'application/json; charset=utf-8')
                self.send_header('Content-Length', str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)

            def authorized(self):
                if self.headers.get('Host') != f'127.0.0.1:{bridge.server.server_port}' or not self.origin_allowed():
                    self.respond(403, {'error': '不允许此来源'})
                    return False
                if not hmac.compare_digest(self.headers.get('Authorization', ''), 'Bearer ' + bridge.token):
                    self.respond(401, {'error': '连接码无效，请重新连接 AniDesk'})
                    return False
                return True

            def do_OPTIONS(self):
                if not self.origin_allowed() or self.headers.get('Host') != f'127.0.0.1:{bridge.server.server_port}':
                    self.respond(403, {'error': '不允许此来源'})
                    return
                self.send_response(204)
                self.send_header('Access-Control-Allow-Origin', self.headers.get('Origin', ''))
                self.send_header('Access-Control-Allow-Headers', 'Authorization, Content-Type')
                self.send_header('Access-Control-Allow-Methods', 'GET, POST, OPTIONS')
                self.send_header('Access-Control-Allow-Private-Network', 'true')
                self.end_headers()

            def do_GET(self):
                if self.path == '/launch' and self.headers.get('Host') == f'127.0.0.1:{bridge.server.server_port}':
                    raw = ('<!doctype html><html lang="zh-CN"><meta charset="utf-8"><title>AniDesk 自动连接</title>'
                        '<body><h2>AniDesk 正在连接浏览器扩展…</h2><p id="status">连接成功后将自动进入播放页。</p>'
                        '<p>如果没有自动跳转，请在当前浏览器安装或更新 AniDesk 扩展至 0.2.0，启用扩展后从软件重新打开地址。</p>'
                        '<p>无需手动复制连接码。首次使用仍需在浏览器确认检测权限。</p></body></html>').encode('utf-8')
                    self.send_response(200)
                    self.send_header('Content-Type', 'text/html; charset=utf-8')
                    self.send_header('Content-Length', str(len(raw)))
                    self.send_header('Cache-Control', 'no-store')
                    self.send_header('Referrer-Policy', 'no-referrer')
                    self.send_header('Content-Security-Policy', "default-src 'none'; frame-ancestors 'none'")
                    self.end_headers()
                    self.wfile.write(raw)
                    return
                if not self.authorized():
                    return
                if self.path == '/v1/ping':
                    self.respond(200, {'ok': True, 'protocol': 2})
                    return
                if self.path not in {'/v1/backlog', '/v1/library'}:
                    self.respond(404, {'error': '接口不存在'})
                    return
                try:
                    items = {item.anime.id: {'id': item.anime.id, 'title': item.anime.title_cn or item.anime.title_native,
                        'watched_episode': item.watched_episode, 'collection': '补番'} for item in bridge.repository.get_backlog()}
                    if self.path == '/v1/library':
                        for item in bridge.repository.get_following():
                            anime_id = item.anime.id
                            if anime_id in items:
                                items[anime_id]['collection'] = '追更 / 补番'
                            else:
                                items[anime_id] = {'id': anime_id, 'title': item.anime.title_cn or item.anime.title_native,
                                    'watched_episode': item.browser_watch.watched_episode if item.browser_watch else 0,
                                    'collection': '追更'}
                    self.respond(200, {'items': list(items.values())})
                except Exception:
                    self.respond(503, {'error': '本地数据库暂不可用，请稍后重试'})

            def do_POST(self):
                if self.path == '/v1/claim':
                    if not self.origin_allowed() or self.headers.get('Host') != f'127.0.0.1:{bridge.server.server_port}':
                        self.respond(403, {'error': '不允许此来源'})
                        return
                    try:
                        size = int(self.headers.get('Content-Length', '0'))
                        if not 0 < size <= 1024:
                            raise ValueError('无效请求')
                        self.respond(200, bridge.claim(json.loads(self.rfile.read(size)).get('ticket')))
                    except (ValueError, TypeError, AttributeError) as error:
                        self.respond(400, {'error': str(error)})
                    return
                if not self.authorized():
                    return
                if self.path not in {'/v1/complete', '/v1/progress'}:
                    self.respond(404, {'error': '接口不存在'})
                    return
                try:
                    size = int(self.headers.get('Content-Length', '0'))
                    if not 0 < size <= 8192:
                        raise ValueError('请求大小无效')
                    data = validate_completion(json.loads(self.rfile.read(size)))
                    changed = bridge.repository.record_browser_completion(data['anime_id'], data['episode'],
                        data['url'], data['completed_at'], data['event_id'],
                        is_completed=self.path == '/v1/complete', position_seconds=data['position_seconds'])
                    if changed:
                        bridge.on_complete(data['anime_id'])
                    self.respond(200, {'ok': True, 'changed': changed})
                except KeyError:
                    self.respond(409, {'error': '作品已不在追更或补番列表，请重新绑定'})
                except (ValueError, TypeError):
                    self.respond(400, {'error': '观看记录无效，请检查集数、地址和电脑时间'})
                except Exception:
                    self.respond(503, {'error': '写入失败，记录将等待重试'})

        server = ThreadingHTTPServer(('127.0.0.1', self.port), Handler)
        server.daemon_threads = True
        self.server = server
        try:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            self.path.write_text(json.dumps({'token': self.token}), encoding='utf-8')
            self.thread = threading.Thread(target=server.serve_forever, daemon=True, name='AniDeskBrowserBridge')
            self.thread.start()
        except Exception:
            server.server_close()
            self.server = None
            raise

    def close(self):
        if self.server:
            self.server.shutdown()
            self.server.server_close()
            self.server = None
