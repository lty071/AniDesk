# AniDesk

AniDesk 是一款 Windows 10/11 x64 便携追番工具。追新番时可以看本周哪天更新，补旧番时可以接着上次的集数看。看完的作品可以按月份收藏，留下评分和长篇感想。番剧资料来自 Bangumi，逐集日程来自 AniList，个人记录保存在本机。

## 下载与启动

| 下载 | 用途 |
| --- | --- |
| [Windows 便携版 EXE](https://github.com/lty071/AniDesk/releases/download/v0.2.2/AniDesk-v0.2.2.exe) | 将文件放进有写入权限的文件夹，双击启动。无需安装 Python。 |
| [Chrome / Edge 观看记录扩展 ZIP](https://github.com/lty071/AniDesk/releases/download/v0.2.2/AniDesk-browser-extension-v0.2.2.zip) | 可选。解压后加载扩展，从 AniDesk 打开支持的 AGE 播放页即可关联作品。 |

这两个文件配套使用，版本均为 **v0.2.2**。扩展目前为试用版。其他版本、更新说明及文件校验值见 [GitHub Releases](https://github.com/lty071/AniDesk/releases)。

## 从一部作品开始

1. **追新番**　在「本季番剧」选择年份和季度，搜索作品并加入追更。打开「我的追更」查看每周放送日历。缺少日程的作品仍可在「全部追更」找到。作品详情可保存多个播放地址。
2. **补旧番**　在「补番列表」搜索添加或手动录入作品，保存播放地址和已看集数。使用配套扩展时，可从详情里的「打开上次观看地址」回到上次记录的集数。
3. **写观后感**　看完后将作品移入「已看仓库」，填写日期、可选评分和感想。长文编辑器支持查找、替换和 `Ctrl+S` 保存。
4. **保留记录**　程序把数据库、封面和设置写在 EXE 旁边的 `data/`。升级时先从托盘退出，备份这个目录，将新版 EXE 放在原目录再启动。

完整操作、备份和迁移见 [桌面版使用手册](read.md)。扩展安装、权限说明及断线重试见 [浏览器扩展使用手册](browser-extension/README.md)。

## 开发与验证

`anidesk_py/` 是当前桌面端，使用 Python 3.13、PySide6 和 SQLite。`browser-extension/` 是 Manifest V3 扩展，使用原生 JavaScript。`src/` 和 `src-tauri/` 保留早期 Tauri 实现。

在 Windows 的仓库根目录运行：

```powershell
py -3.13 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r .\anidesk_py\requirements.lock
.\.venv\Scripts\python.exe -m pip install --no-build-isolation -e "./anidesk_py[dev]"
.\.venv\Scripts\python.exe .\anidesk_py\run_anidesk.py
```

桌面测试使用 pytest，扩展测试使用 Node.js 内置测试运行器：

```powershell
.\.venv\Scripts\python.exe -m pytest .\anidesk_py\tests
node --test browser-extension/tests/*.test.cjs
```

Windows 单文件打包命令和数据目录说明见 [桌面端开发文档](anidesk_py/README.md)。
