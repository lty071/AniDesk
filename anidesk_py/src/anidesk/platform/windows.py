from __future__ import annotations

import os
import subprocess
import sys
from importlib import resources
from pathlib import Path

from PySide6.QtCore import QSettings, QUrl, QLockFile, QStandardPaths
import hashlib
from PySide6.QtGui import QDesktopServices
from PySide6.QtNetwork import QLocalServer, QLocalSocket

from .paths import app_data_dir

RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"
RUN_NAME = "AniDesk"


def resource_path(name: str) -> Path:
    return Path(str(resources.files("anidesk.resources").joinpath(name)))


def portable_settings() -> QSettings:
    path = app_data_dir() / "settings.ini"
    is_new = not path.exists()
    settings = QSettings(str(path), QSettings.Format.IniFormat)
    if is_new:
        legacy = QSettings(QSettings.Format.NativeFormat, QSettings.Scope.UserScope, "AniDesk", "AniDesk")
        for key in ("overlay/screen", "overlay/side", "overlay/y"):
            if legacy.contains(key):
                settings.setValue(key, legacy.value(key))
        settings.sync()
    return settings


def open_external(url: str) -> bool:
    parsed = QUrl(url)
    if parsed.scheme().lower() not in {"http", "https"} or not parsed.host():
        raise ValueError("仅支持有效的 HTTP/HTTPS 地址")
    return QDesktopServices.openUrl(parsed)


def _autostart_command() -> str:
    if getattr(sys, "frozen", False):
        return f'"{sys.executable}"'
    pythonw = Path(sys.executable).with_name("pythonw.exe")
    executable = pythonw if pythonw.is_file() else Path(sys.executable)
    return f'"{executable}" -m anidesk'


def set_autostart(enabled: bool) -> None:
    if os.name != "nt":
        return
    import winreg

    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_SET_VALUE) as key:
        if enabled:
            winreg.SetValueEx(key, RUN_NAME, 0, winreg.REG_SZ, _autostart_command())
        else:
            try:
                winreg.DeleteValue(key, RUN_NAME)
            except FileNotFoundError:
                pass


def autostart_enabled() -> bool:
    if os.name != "nt":
        return False
    import winreg

    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_QUERY_VALUE) as key:
            value, _ = winreg.QueryValueEx(key, RUN_NAME)
            return bool(value)
    except FileNotFoundError:
        return False


class SingleInstance:
    def __init__(self, name: str = "com.anidesk.desktop") -> None:
        self.name = name
        self.server = QLocalServer()
        key = hashlib.sha256(name.encode()).hexdigest()
        self.lock = QLockFile(str(Path(QStandardPaths.writableLocation(QStandardPaths.StandardLocation.TempLocation)) / f"anidesk-{key}.lock"))
        self.lock.setStaleLockTime(0)

    def acquire(self, activate_callback) -> bool:
        # Windows named pipes can have multiple listeners. Listening alone is
        # not a uniqueness check; take an atomic process lock first.
        if self.lock.tryLock(0):
            if not self.server.listen(self.name):
                self.lock.unlock()
                raise RuntimeError("无法建立 AniDesk 单实例服务")
            self.server.newConnection.connect(lambda: self._receive(activate_callback))
            return True
        socket = QLocalSocket()
        for _ in range(20):
            socket.abort()
            socket.connectToServer(self.name)
            if socket.waitForConnected(250):
                socket.write(b"activate")
                socket.waitForBytesWritten(500)
                socket.disconnectFromServer()
                return False
            import time
            time.sleep(0.1)
        raise RuntimeError("AniDesk 已在运行，但暂时无法唤起窗口，请从系统托盘打开。")

    def close(self):
        self.server.close()
        self.lock.unlock()

    def _receive(self, activate_callback) -> None:
        socket = self.server.nextPendingConnection()
        if socket:
            socket.disconnectFromServer()
            socket.deleteLater()
        activate_callback()
