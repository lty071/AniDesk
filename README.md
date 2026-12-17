# AniDesk · Windows 和 Android 追番手账

今晚哪部更新？上次看到哪一集、哪一秒？Windows 版把放送日历、补番进度和看完后的感想保存在电脑上。Android 版可以在手机上找番、管理播放地址和续播，通过自建的 ani-sync 保存名单和观看进度。

## Android 和树莓派

| 下载 | 用途 |
| --- | --- |
| [Android v0.6.0 APK · 预览](https://github.com/lty071/AniDesk/releases/download/android-v0.6.0/AniDesk-Android-v0.6.0.apk) | Android 8.0 及以上。[安装与连接](AniDesk-Android/README.md) |
| [ani-sync v0.2.0 部署包](https://github.com/lty071/AniDesk/releases/download/android-v0.6.0/ani-sync-v0.2.0.zip) | 在树莓派用 Docker Compose 部署同步服务。[搭建指南](ani-sync/README.md) |

**第一次使用手机端**　先部署服务，生成自己的访问令牌。在手机「设置」里填写服务地址和令牌，测试连接并保存，再从「发现」添加作品。手机端需要自建服务，已发布的 Windows 版数据不会自动导入。[发行说明和校验文件](https://github.com/lty071/AniDesk/releases/tag/android-v0.6.0)

## Windows

| Windows x64 下载 | 使用方式 |
| --- | --- |
| [C 版安装包 v0.1.1 · 预览](https://github.com/lty071/AniDesk/releases/download/c-v0.1.1/AniDesk-Setup-x64.exe) | 安装到当前用户，可自选数据盘、复制便携版记录，包含内置播放器和浏览器扩展文件。 |
| [C 版便携 EXE v0.1.0 · 预览](https://github.com/lty071/AniDesk/releases/download/c-v0.1.0/AniDesk-C-v0.1.0.exe) | 双击运行，记录放在 EXE 旁的 `data-c/`。[配套扩展](https://github.com/lty071/AniDesk/releases/download/c-v0.1.0/AniDesk-C-browser-extension-v0.1.0.zip) |
| [Python 便携版 v0.2.2](https://github.com/lty071/AniDesk/releases/download/v0.2.2/AniDesk-v0.2.2.exe) | 双击运行，记录放在 EXE 旁的 `data/`。[配套扩展](https://github.com/lty071/AniDesk/releases/download/v0.2.2/AniDesk-browser-extension-v0.2.2.zip) |

**从 C 便携版迁移到安装版**　先从托盘退出便携版，在安装向导中勾选「复制便携版数据」，选择原来的 `data-c` 文件夹。安装后可以在「设置 → 数据保存位置」查看或迁移记录。[C 版截图和安装说明](AniDesk-c/README.md) · [所有版本](https://github.com/lty071/AniDesk/releases)

## 追新番，看这一周的放送表

在「本季番剧」按季度找番，点一次追更，打开「我的追更」就能按本地时间看这周的安排。图里《海风来信》排在周一 20:30，点开卡片，右边就是第 8 集的详情和自己保存的播放地址。日程有变时可以手动改时间。只有参考星期或预计时间时，日历会单独标明。

![AniDesk 每周放送日历，周一 20:30 的《海风来信》第 8 集已被选中，右侧可打开播放地址](docs/images/weekly-calendar.webp)

## 补旧番，记住看到哪一集、哪一秒

《海风来信》已经看完 12 集，第 13 集看到 **08:25** 时关了网页。「补番列表」把两条记录分开保存。下次点「打开上次观看地址」就能回到第 13 集，是否自动跳到 08:25 取决于网站播放器。平时也可以用「看完下一集 +1」手动记进度。

![深色主题的补番列表，《海风来信》已看至第 12 集，右侧显示第 13 集看到 08:25 和打开上次观看地址按钮](docs/images/watch-progress.webp)

**看进度是怎么记下来的。** 从 AniDesk 打开已保存的 AGE 分集地址，配套扩展会关联当前作品。点播放页上的 **A** 就能看到最近同步了什么。桌面端暂时离线时，扩展会先保存记录，等连接恢复后重试。

![本地示例播放页上的实际扩展浮窗，显示已连接、自动保存中，以及第 13 集 08:25 的同步结果](docs/images/browser-sync.webp)

扩展目前只适配 AGE 分集页，处于试用阶段。第一次使用需要在 Chrome 或 Edge 中加载解压后的扩展并允许自动检测。特殊播放器可以手动标记看完。[扩展安装与配对步骤](browser-extension/README.md)

## 看完以后，把评分和感想收进仓库

作品看完后，选个日期移入「已看仓库」。按月份翻看海报，角上的数字就是自己打的分。点「阅读全文 / 编辑」可以打开独立的长文编辑器，写到一半按 `Ctrl+S` 保存，也可以导出 TXT。

![樱花主题的已看仓库按月份排列，海报上显示 9.2 和 8.8 分，右栏可编辑看完日期、评分与观后感](docs/images/watch-journal.webp)

截图来自 v0.2.2，使用项目内置插画和虚构观看记录。扩展浮窗展示在本地示例播放页上。三张桌面截图分别使用「夏日汽水」「星空放映室」和「樱花日常」主题。

## Python 便携版的运行、升级与备份

- **首次使用**　将 EXE 放到有写入权限的文件夹，双击启动。支持 Windows 10/11 x64，无需安装 Python。浏览器扩展可按需安装。
- **升级或换电脑**　先从托盘退出 AniDesk，备份 EXE 旁的整个 `data/` 文件夹。升级时把新版 EXE 放在它旁边，换电脑时把两者一起带走。
- **只迁移作品记录**　在设置里分别导出追更、补番或仓库的 `.anibackup`，再在目标电脑导入。自定义封面和外观设置可随整个 `data/` 一起备份。

[桌面版使用手册](read.md) · [v0.2.2 更新说明与文件校验值](https://github.com/lty071/AniDesk/releases/tag/v0.2.2)

## 源码与开发

Python 桌面端位于 `anidesk_py/`，采用 Python 3.13、PySide6 和 SQLite，配套扩展位于根目录的 `browser-extension/`。C 桌面端和它的配套扩展位于 `AniDesk-c/`，采用 Win32、Direct2D、SQLite 和 WebView2。两版均使用 Bangumi 番剧资料与 AniList 日程。`src/` 和 `src-tauri/` 保留早期 Tauri 实现。

[源码运行、测试与 Windows 打包](anidesk_py/README.md) · [Git 协作与版本发布](CONTRIBUTING.md)
