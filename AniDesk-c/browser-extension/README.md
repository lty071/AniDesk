# AniDesk C 版观看记录扩展

适用于 Chrome 和 Edge，配套桌面端为 AniDesk C 版。在 C 版内使用内置播放器时，观看位置由桌面程序自动记录。使用外部浏览器观看时，可以通过这份扩展保存 AGE 分集页的观看位置。[安装版下载页](https://github.com/lty071/AniDesk/releases/tag/c-v0.1.1)

## 安装和连接

1. 找到与你使用的 C 版对应的扩展目录。
   - **安装版 v0.1.1** 已附带扩展。在「补番列表 → 浏览器扩展」点击「打开 C 版扩展目录」，即可找到程序旁的 `browser-extension-c` 文件夹。
   - **便携版 v0.1.0** 请下载[配套扩展 ZIP](https://github.com/lty071/AniDesk/releases/download/c-v0.1.0/AniDesk-C-browser-extension-v0.1.0.zip)，在 EXE 旁创建 `browser-extension-c` 文件夹，把 ZIP 解压到该文件夹。
2. 在 Windows 默认使用的 Chrome 或 Edge 中打开 `chrome://extensions` 或 `edge://extensions`。开启「开发者模式」，点击「加载已解压的扩展程序」，选中直接包含 `manifest.json` 的 `browser-extension-c`。
3. 启动 C 版。在「我的追更」或「补番列表」选择作品，添加 AGE 的具体集数地址。在播放地址菜单点「用浏览器扩展播放」，按页面提示关联作品并允许自动检测。
4. 播放页面上的 **A** 图标会显示连接进度。播放器无法触发完成事件时，可打开浏览器工具栏中的扩展弹窗，点击「标记当前集已看」。

安装版与便携版都使用本机 `127.0.0.1:18744` 同步，请只运行要连接的那一版。在网页里直接打开的作品可以手动绑定。切换版本后如需重连，从「补番列表 → 浏览器扩展」复制连接码，在扩展弹窗的「手动配对 / 更换连接」中输入。连接码仅供本机配对使用。

支持的地址格式为 `https://www.agedm.io/play/作品编号/线路/集数`，三个路径字段均为数字。部分线路使用跨域播放器，扩展会在你开启自动检测时申请网页访问权限。[C 版桌面使用手册](../README.md)
