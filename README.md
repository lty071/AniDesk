# AniDesk · 追番日历与观看手账

周一晚上哪部番更新？第 13 集看到哪一秒？去年看完时，为什么给了它 9.2 分？

AniDesk 把**新番放送表、补番进度和看完后的感想**放在一起。Windows 版开箱即可用，记录保存在电脑上。Android 版配合自建的 **ani-sync** 使用，可以把名单和观看进度保存在自己的树莓派上。

[下载与安装](#下载与安装) · [手机与树莓派](#手机与树莓派) · [播放与续看](#播放与续看) · [备份与迁移](#备份与迁移) · [全部版本](https://github.com/lty071/AniDesk/releases)

![Windows C 版每周放送日历。周一 20:30 的《海风来信》第 8 集已选中，右侧可直接内置播放](AniDesk-c/images/weekly-calendar.png)

在 Windows 的「本季番剧」选好作品，点「追更」，再到「我的追更」查看一周的放送时间。日历按本地时区排列，预计时间会单独标明。C 版还可以从屏幕边缘呼出[追更悬浮窗](AniDesk-c/images/reminder.png)，查看今天和昨天更新的集数。

## 下载与安装

| 我想要 | 直接下载 | 开始使用 |
| --- | --- | --- |
| 在 Windows 上双击即用（稳定版） | [Python 便携版 v0.2.2 · EXE](https://github.com/lty071/AniDesk/releases/download/v0.2.2/AniDesk-v0.2.2.exe) | 双击运行，无需安装 Python。[桌面手册](read.md) · [浏览器扩展](https://github.com/lty071/AniDesk/releases/download/v0.2.2/AniDesk-browser-extension-v0.2.2.zip) |
| Windows 原生播放器、悬浮窗和自选数据目录 | [C 安装版 v0.1.1 · 预览](https://github.com/lty071/AniDesk/releases/download/c-v0.1.1/AniDesk-Setup-x64.exe) | 当前用户安装，已附扩展文件。[安装与迁移](AniDesk-c/README.md) |
| 免安装体验 C 版 | [C 便携版 v0.1.0 · 预览](https://github.com/lty071/AniDesk/releases/download/c-v0.1.0/AniDesk-C-v0.1.0.exe) | EXE 与 `data-c/` 一起携带。[配套扩展](https://github.com/lty071/AniDesk/releases/download/c-v0.1.0/AniDesk-C-browser-extension-v0.1.0.zip) |
| 用 Android 手机追番 | [Android v0.6.0 · APK 预览](https://github.com/lty071/AniDesk/releases/download/android-v0.6.0/AniDesk-Android-v0.6.0.apk) | Android 8.0 及以上，需要下方的同步服务。[手机使用说明](AniDesk-Android/README.md) |
| 在树莓派上保存名单与进度 | [ani-sync v0.2.0 · ZIP](https://github.com/lty071/AniDesk/releases/download/android-v0.6.0/ani-sync-v0.2.0.zip) | 使用 Docker Compose 部署。[树莓派搭建指南](ani-sync/README.md) |

Windows 下载均为 x64。C 版安装包尚未签名，内置播放器需要 Microsoft WebView2。Android 使用独立发布签名，从调试包切换前请先保留本机播放地址和配置。各版本的安装说明和 SHA-256 校验文件见[发行页](https://github.com/lty071/AniDesk/releases)。

## 手机与树莓派

手机上的「发现」可以按季度浏览新番，也可以按标题搜索。点进作品详情，选「加入追番」或「加入补番」，就能在对应的名单里找到它。播放时可以选集、换线和全屏，也能手动修改已看集数和分秒位置。

![数据流示意。Android 与自建 ani-sync 同步名单和进度，播放地址留在手机。ani-sync 从 Bangumi 获取目录和封面](docs/images/android-sync.svg)

1. **先在树莓派上启动服务。** 按[搭建指南](ani-sync/README.md)生成自己的访问令牌。模板默认只允许本机连接，手机直连时选择树莓派的局域网地址。
2. **再连接手机。** 在「设置 → 服务器连接」填入服务根地址和令牌，点「测试连接」再「保存」。测试只检查服务是否在线，打开「追番」能正常读取名单才说明令牌有效。
3. **在另一台手机继续。** 连接同一服务并使用同一令牌，两台设备就能读写同一套记录。播放地址分别留在各自的手机上。断网时仍可查看最近一次载入的名单和进度。

**当前同步范围**　Android 与 ani-sync 已可配套使用。上表中的 Windows 发行版仍使用本地数据库，安装手机端不会自动导入电脑记录。请在可信局域网内使用 HTTP，跨网络访问时请使用 HTTPS 或加密专用网络。

## 播放与续看

**已看完 12 集，第 13 集看到 08:25。** AniDesk 分开记录这两个数字。下次打开补番列表，既能知道上次停在哪里，也能手动把已经看完的集数加一。

![Windows Python 版的补番列表。右侧分别显示已看至第 12 集和第 13 集的 08:25 续播点](docs/images/watch-progress.webp)

- **在 C 版内播放**　从日程卡片直接打开对应集数，或从上次保存的位置继续。内置播放器可以记录进度，无需浏览器扩展。[播放器与快捷键](AniDesk-c/README.md#播放和观看记录)
- **在 Chrome 或 Edge 中播放**　使用对应 Windows 版本的扩展，可在支持的 AGE 分集页回传观看进度。能否自动跳回上次的位置取决于网页播放器。[Python 版扩展说明](browser-extension/README.md) · [C 版扩展说明](AniDesk-c/browser-extension/README.md)

<details>
<summary>查看 C 版内置播放器与浏览器扩展的实际界面</summary>

![C 版内置播放器的选集、播放和快进控制](AniDesk-c/images/player.png)

![浏览器扩展在示例播放页上显示第 13 集已同步至 08:25](docs/images/browser-sync.webp)

</details>

## 看完以后，留下自己的评分和感想

把看完的作品移入 Windows 版「已看仓库」，它会按看完月份归档。可以补记日期、给作品打分，也可以展开编辑器写下观后感。过一阵再翻回来，看到的不只有片名，还有当时喜欢它的原因。

![Python 版樱花主题的已看仓库，按月份展示作品、评分与观后感](docs/images/watch-journal.webp)

以上界面使用虚构作品和示例记录。播放器与浏览器扩展截图来自本地演示，手机与树莓派配图为数据流示意。

## 备份与迁移

| 场景 | 保留哪些数据 |
| --- | --- |
| Python 版换电脑 | 从托盘退出程序，把 EXE 和旁边的 `data/` 一起复制。也可在设置中按分类导出 `.anibackup`。 |
| C 便携版改用安装版 | 先退出便携版。首次安装时勾选「复制便携版数据」，选择原 `data-c/`。确认迁移成功后，两版各自保存。 |
| C 安装版换数据盘 | 在「设置 → 数据保存位置 → 迁移数据」选一个空目录。[查看设置页](AniDesk-c/images/installed-settings.png) |
| 树莓派换机或升级 | 停止服务后备份 `data/` 和 `.env`。配置中含访问令牌，请私下保存。[备份与升级步骤](ani-sync/README.md#4-备份和升级) |

## 源码与开发

| 模块 | 实现 | 发行标签 |
| --- | --- | --- |
| [Android 客户端](AniDesk-Android/) | Kotlin、Jetpack Compose、WebView | [android-v0.6.0](https://github.com/lty071/AniDesk/releases/tag/android-v0.6.0) |
| [自建同步服务](ani-sync/) | FastAPI、SQLite、Docker Compose | [ani-sync-v0.2.0](https://github.com/lty071/AniDesk/tree/ani-sync-v0.2.0/ani-sync) |
| [Windows C 版](AniDesk-c/) | Win32、Direct2D、WebView2 | [c-v0.1.1](https://github.com/lty071/AniDesk/releases/tag/c-v0.1.1) |
| [Windows Python 版](anidesk_py/) | Python、PySide6、SQLite | [v0.2.2](https://github.com/lty071/AniDesk/releases/tag/v0.2.2) |

番剧资料来自 [Bangumi](https://bgm.tv/)，Windows 放送日程还参考 [AniList](https://anilist.co/) 和 [bangumi-data](https://github.com/bangumi-data/bangumi-data)。视频由第三方站点提供，可用性受网站和网络状态影响。

[Git 协作与版本发布](CONTRIBUTING.md) · [反馈问题](https://github.com/lty071/AniDesk/issues)　反馈时请隐藏服务器地址、令牌和配对码，勿上传数据库或私人备份。
