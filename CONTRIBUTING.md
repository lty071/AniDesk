# 用 Git 维护 AniDesk

桌面端、浏览器扩展、测试、文档和首页截图共用这个仓库。`main` 是日常开发的主分支。`v0.2.2` 等标签标出 Python 版发行，`c-v0.1.0` 等标签标出 `AniDesk-c/` 的发行。分支会继续前进，已发布版本可以通过标签找回。

## 日常修改

已经克隆项目时，进入包含 `.git` 和本文件的源码目录。首次在新电脑上参与开发，可执行 `git clone https://github.com/lty071/AniDesk.git`，再进入 `AniDesk`。

1. 在工作区干净时同步主分支，为本次任务建一个短期分支。分支名可以使用 `feat/`、`fix/` 或 `docs/` 加上主题。例如下面的分支用于更新使用手册。

   ```powershell
   git switch main
   git pull --ff-only
   git switch -c docs/update-user-guide
   ```

2. 修改文件，用 `git status --short` 和 `git diff` 检查范围。提交与本次任务有关的文件。例如更新手册时可以这样提交。

   ```powershell
   git add -- read.md
   git diff --cached
   git commit -m "docs: 补充桌面版使用手册"
   git push -u origin docs/update-user-guide
   ```

3. 在 GitHub 上将任务分支向 `main` 发起 Pull Request，写明改了什么、怎样验证。检查差异后合并，再回本地执行 `git switch main` 和 `git pull --ff-only`。

Python 桌面端改动运行 `.\.venv\Scripts\python.exe -m pytest .\anidesk_py\tests`，配套扩展改动运行 `node --test browser-extension/tests/*.test.cjs`。C 版从 `AniDesk-c/` 运行 `.\build.ps1 -TestBrowser` 和 `node --test .\tests\player_watch.test.cjs`。更新 README 时，在 GitHub 的预览里检查图片和链接。公开截图使用示例记录。个人数据库、备份、配对信息、虚拟环境和本地构建目录留在工作机上。

## 发布 Python 版

1. 确定版本号，在桌面端的 `anidesk_py/pyproject.toml`、`anidesk_py/src/anidesk/__init__.py` 和配套扩展的 `browser-extension/manifest.json` 中核对版本。同步更新下载链接及使用说明。
2. 把发行改动合入 `main`，同步到本地并确认工作区干净。从这个提交构建 EXE，运行桌面和扩展测试，在单独目录运行 EXE 的 `--self-test`。扩展 ZIP 根目录放置 `manifest.json` 及运行文件。
3. 为通过验证的提交创建带说明的版本标签。例如把 `vX.Y.Z` 换成新版本后执行 `git tag -a vX.Y.Z -m "AniDesk vX.Y.Z"`，再执行 `git push origin vX.Y.Z`。
4. 在 GitHub Releases 选择该标签，上传 EXE、扩展 ZIP 和 SHA-256 校验文件，写明安装与升级方法。发布后从公开链接下载附件并核对哈希。

## 发布 C 版

1. 在 `AniDesk-c/` 下核对 `src/app.rc` 与 `src/app.manifest` 的版本，更新下载链接和说明。安装器从主程序读取产品版本。
2. **安装版**运行 `.\build.ps1 -Installed -TestBrowser -Preview` 和 `.\package.ps1 -SkipBuild -SmokeTest`，检查安装、迁移、升级及卸载后数据保留。确认 `build/AniDesk-Setup-x64.exe` 的版本与主程序一致。安装包内含浏览器扩展。
3. **便携版**运行 `.\build.ps1 -TestBrowser -Preview`，在干净目录验证 EXE 的 `--prepare-data` 和 `--preview`。另行打包扩展，ZIP 根目录应直接包含 `manifest.json`。
4. 为合入 `main` 并通过验证的提交创建 `c-vX.Y.Z` 标签。上传对应版本的安装包或便携版文件、SHA-256 校验文件和依赖许可资料。试用版本在 GitHub Releases 标记为 Pre-release。发布后从公开链接下载附件并核对哈希。[C 版构建与使用说明](AniDesk-c/README.md)

单独更新说明或截图时，合并文档提交即可。后续修复已发布的软件时，使用新的版本号与标签。Python 版开发环境和打包命令见 [桌面端开发文档](anidesk_py/README.md)。
