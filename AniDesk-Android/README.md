# AniDesk Android

在「发现」按季度或关键词找番，把作品加入「追番」或「补番」。在手机上管理播放地址、选集和续播，追番名单、补番名单和观看进度由你自己的 ani-sync 保存。手机会缓存最近一次读取的名单和进度，断网时可以查看。

**[下载 Android v0.6.0 APK](https://github.com/lty071/AniDesk/releases/download/android-v0.6.0/AniDesk-Android-v0.6.0.apk)** · [树莓派搭建指南](../ani-sync/README.md) · [发行说明与 SHA-256](https://github.com/lty071/AniDesk/releases/tag/android-v0.6.0)

## 第一次使用

1. 准备 Android 8.0 或更高版本的手机。按照[树莓派搭建指南](../ani-sync/README.md)运行 ani-sync v0.2.0，让手机能够访问该服务。应用没有预设的服务器或公共账号。
2. 下载 APK 后安装。如手机上已有自行编译的调试包，签名不同会导致无法覆盖安装。先确认服务端有最新进度，另行保留本机播放地址和连接配置，再决定是否卸载调试包。卸载会清除应用本地数据。
3. 打开「设置 → 服务器连接」，填入自己的服务根地址和访问令牌。地址需要包含协议和端口，末尾不加 `/api` 或 `/health`。界面中的 `sync.example.invalid` 只用来展示格式。
4. 点击「测试连接」，成功后点击「保存」。测试只访问公开的 `/health`，打开「追番」或「补番」读取名单才能确认令牌有效。出现未授权提示时检查令牌和服务端的 `ANI_SYNC_TOKEN` 是否一致。
5. 在「发现」添加第一部作品。可以为作品保存播放地址、尝试自动匹配 AGE，也可以从补番列表手动调整已看集数。播放地址保存在本机。播放页和自动匹配依赖第三方站点，具体可用性取决于网络与网站状态。

## 数据与连接

- 所有使用同一服务和令牌的设备共享一套记录。仅向可信设备提供令牌。局域网 HTTP 传输没有加密，跨网络使用时请配置 HTTPS 或经过加密的专用网络。
- 「设置 → 清除封面缓存」只清理手机图片缓存。服务端数据库和缩略图由部署者管理。
- 目前公开的 Windows 版与本次发布分别维护。安装本 APK 不会自动读取电脑里的数据库。

## 从源码构建

使用 JDK 17、Android SDK Platform 35。通过 `ANDROID_HOME` 或本机 `local.properties` 指定 SDK，首次构建需要下载依赖。在本目录执行以下命令。

```powershell
.\gradlew.bat :app:assembleDebug
.\gradlew.bat :app:assembleRelease
```

Linux 和 macOS 使用 `./gradlew`。调试包在 `app/build/outputs/apk/debug/`，未签名发布包在 `app/build/outputs/apk/release/`。自行分发发布包时使用自己的签名密钥，并妥善保存以便升级。仓库不包含发行签名密钥。

应用 ID 为 `com.anidesk.mobile`，版本名 `0.6.0`，版本号 `7`。项目使用 Kotlin、Jetpack Compose、OkHttp、DataStore 和 Android WebView。
