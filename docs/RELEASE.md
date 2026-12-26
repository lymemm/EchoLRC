# EchoLRC 发布流程

## 当前状态（2026-12-25）

- 当前运行版本 **0.6.6**（Android versionCode 18；开发中，尚未打 tag/正式打包）；Windows 构建同时启用 `ECHOLRC_WITH_VULKAN=ON` 与 `ECHOLRC_WITH_QWEN3_ASR=ON`（whisper Vulkan GPU + 内置 Qwen3-ASR 0.6B Q8_0）；Android 内置 Qwen3-ASR Q4_K_M。Qwen 的时间轴为 Silero VAD 句级估算（见 RELEASE_NOTES v0.6.5.2）。
- 历史：0.5.1 已合并社区 PR #1（可靠性修复）并包含维护者跟进提交。
- 本轮新增约定：Windows CI 的 MSVC 环境不再写死 Visual Studio 安装路径，而是用 `vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath` 定位安装目录，再调用其 `VC\Auxiliary\Build\vcvars64.bat`；新增 `--overwrite`（CLI）与 `ExportOptions.overwrite` 的「默认不覆盖已有产物」导出策略，使用真实导出文件前请先读本文件与 RELEASE_NOTES。
- Android 的 `jniLibs` 预编译 `.so` 必须在修改 JNI 源码后用 NDK 重编并提交（`tools\build-android-jni.cmd`）；否则 Gradle 只会复制旧 `.so`，新 native 方法会在运行时 `UnsatisfiedLinkError`。

## 0. 版本与标签约定

- 语义化版本：当前 `0.6.6`（历史版本 `0.4.0`…`0.5.2`）。源码内 `include/echolrc/echolrc.h` 的 `kVersion`、`CMakeLists.txt` 的 `project(VERSION)`、`packaging/windows/installer.nsi` 的 `APP_VERSION`、`resources/windows/app.rc` 的版本、`android/app/build.gradle.kts` 的 `versionName/versionCode`、`scripts/linux/build_packages.py` 的 `VERSION` 需同步。
- 标签：`v0.4.0-src`（核心源码阶段）；`v0.4.0`（完整交付）。下一版本在完成全部验证后打 `vX.Y.Z`。

## 1. 本地发布脚本（无需网络）

```powershell
# 清理并重新构建各产物（按 BUILD.md 步骤），然后：
python scripts\linux\build_packages.py --x86-cli <build-linux>/echolrc-cli --arm64-cli <build-linux-arm64>/echolrc-cli --models resources\models --out dist\linux --nfpm <nfpm.exe>
# Windows：在与 dist-win/EchoLRC 同级的 ASCII 路径运行 NSIS（见 PACKAGING.md）
Copy-Item <ascii>/dist-win/EchoLRC-0.6.5.2-win64-setup.exe dist\
Copy-Item <android>/app/build/outputs/apk/release/app-release.apk dist\android\EchoLRC-0.5.1-arm64-v8a-release.apk  # release 需本机 keystore
# 更新 dist/SHA256SUMS.txt（见 PACKAGING.md §4）
git tag -a v0.5.1 -m "EchoLRC v0.5.1：PR #1 可靠性修复"  # 历史：v0.4.0 等旧 tag 保留
git push origin main --tags
```

`dist/` 不提交源码树，作为 GitHub Release 资产上传。

## 2. GitHub 仓库与 Release（已完成，2026-12-22；v0.4.0 资产已更新到修复后构建）

- 公开仓库：https://github.com/lymemm/EchoLRC （默认分支 `main`，4 个阶段提交，标签 `v0.4.0-src` 与 `v0.4.0`）
- Release：https://github.com/lymemm/EchoLRC/releases/tag/v0.4.0 （非 draft、非 prerelease，7 个资产：Windows setup、4 个 Linux 包、APK、SHA256SUMS.txt）
- 推送使用 GitHub Desktop 在 Windows 凭据管理器中的 lymemm OAuth token（API + HTTPS git 临时 header，不写入仓库）；代码与二进制均可公开访问。
- 后续版本复用同一流程，或参考下方命令：

```powershell
git remote add origin https://github.com/lymemm/EchoLRC.git   # 已存在则跳过
# 通过 gh auth login --web 或 git credential-manager login 获取授权后：
git push -u origin main
git push origin --tags
```

如果 `git push` 提示 `Invalid username or token`，检查是否残留失效凭据，重新 `git credential-manager login`。

### 新版本创建 Release（网页或 gh CLI）：

```powershell
gh release create v0.4.0 --repo lymemm/EchoLRC --title "EchoLRC v0.4.0 — 纯本地离线音频转文字与歌词生成" --notes-file docs\RELEASE_NOTES.md `
  dist\EchoLRC-0.4.0-win64-setup.exe `
  dist\linux\echolrc_0.4.0_amd64.deb dist\linux\echolrc_0.4.0_arm64.deb `
  dist\linux\echolrc-0.4.0-1.x86_64.rpm dist\linux\echolrc-0.4.0-1.aarch64.rpm `
  dist\android\EchoLRC-0.4.0-arm64-v8a-debug.apk dist\SHA256SUMS.txt
```

或网页：Repository → Releases → Draft a new release → Choose tag `v0.4.0` → Attach binaries。

验证：`git ls-remote https://github.com/lymemm/EchoLRC.git`、打开仓库页面确认中英文 README 渲染与 Release 资产齐全。

> 发布后实测于真实 Debian 13 x86_64 虚拟机（SSH）：`dpkg -i echolrc_0.4.0_amd64.deb` 安装、doctor、中文 MP3 单文件、显式 zh/en、auto 批量（MP3/FLAC/M4A 3/3）、LRC 转换、配置、`--embed` + `inspect` USLT+SYLT、`.bak`、apt remove 卸载并重装均通过。安装时发现并修复了 3 个发布前缺陷（abort 回调误用 operator bool 使批量/GUI 报 -6；whisper detect_language 语义错误；deb postinst CRLF 与 symlink 绝对路径），随后重打包、重编 GUI/CLI/APK 并更新 Release 资产；SHA-256 见 `dist/SHA256SUMS.txt`。
## 3. 自动化 CI（`.github/workflows/build.yml`）

仓库附带 CI 工作流示例（已推送到 GitHub，但本机未触发运行）：Ubuntu 任务原生编译 Linux x86_64 CLI 并调用 nFPM 生成 deb/rpm；Windows 任务用 MSVC 构建核心并安装 Qt/NSIS 构建安装包；Android 任务安装 SDK/NDK、构建 JNI 库与 APK。上传 artifacts 到工作流，供后续扩展为按标签自动发布。首次运行需根据 runner 镜像调整软件版本/路径。

## 4. 发布前检查清单

- [ ] `echolrc-tests` 全部通过
- [ ] 真实音频端到端识别通过（中文 MP3 / 英文 M4A）
- [ ] `echolrc embed` + `inspect` 回读 USLT/SYLT 通过
- [ ] Windows 安装包在干净 Windows VM 安装、启动、卸载
- [ ] deb/rpm 在干净 Debian/Ubuntu 与 Fedora 安装、运行、卸载
- [ ] APK 在 arm64 真机/模拟器安装、授权流程、识别、导出、MP3 标签
- [ ] 无 INTERNET 权限（aapt）、无遥测/网络调用（代码审查与抓包）
- [ ] 许可证原件与第三方声明、源码可用性（GPL 合规）
- [ ] Release 资产与 `dist/SHA256SUMS.txt` 一致
- [ ] README 中英文同步

## 5. 回滚 / 撤回

- 删除/编辑 GitHub Release 资产不会使旧标签失效；如需 yank 某版本，可将 release 标为 draft 或删去 tag，并发布新补丁版本。
- 各安装包可重复从标签源码按 [BUILD.md](BUILD.md) 重建。
