# GitHub Actions 工作流说明

本项目使用 GitHub Actions 进行自动化构建和部署。

## 工作流概述

### 主构建工作流 (`build.yml`)

**触发条件：**
- 推送到 `master` 或 `main` 分支
- 创建 Pull Request
- 发布 Release

**支持平台：**
- Windows (x64/ARM64) - 使用 Qt 6.12.1
- macOS - 使用 Qt 6.11.3
- Linux (x86_64 / aarch64) - 使用 Qt 6.11.1
- SteamLink - 交叉编译

**构建产物：**
- Windows: `Moonlight-VPlus-Portable-{arch}-r{build_number}.zip`
- macOS: `Moonlight-VPlus-r{build_number}-universal.dmg`
- Linux: `Moonlight-VPlus-r{build_number}-{arch}.AppImage`
- SteamLink: `Moonlight-VPlus-SteamLink-r{build_number}.zip`

首个 V+ 品牌版本还会同时发布 `MoonlightPortable-*` 和 `MoonlightSetup-*`
兼容别名，保证旧版 Windows 客户端能完成跨品牌升级。

## 平台特定配置

### Windows 构建
- 使用 Visual Studio 2022
- 支持 x64 和 ARM64 架构
- 自动处理 Qt 依赖部署
- 生成调试符号包

### macOS 构建
- Apple Silicon 排队时，先取消同一标签上仍在等待的发布任务，避免并发组阻塞。将 `TAG` 设置为已包含此工作流的发布标签，执行以下命令可在 Intel 上原生测试 x86_64、交叉编译 ARM64，并重新构建全部平台。所有检查通过后会替换已有发布资产。仅验证时省略 `-f publish_release=true`。

  ```sh
  gh workflow run build.yml --ref "$TAG" -f macos_runner=macos-15-intel -f publish_release=true
  ```

- PR、主分支、发布默认在 macOS 26 Apple Silicon runner 上原生构建 ARM64，并交叉编译 x86_64。主流水线会检查 Mach-O 双架构并执行最终 DMG 冒烟测试。
- 将两个应用合并并签名，挂载最终 DMG 后逐个验证 Mach-O 文件包含两种架构。Intel 原生验证由独立的 `macos-native-x86_64.yml` 工作流负责，不作为主发布流水线的必需检查。
- 原生 Apple Silicon 验证由独立的 `macos-native-arm64.yml` 每周执行一次，也可在 Actions 中手动选择分支/标签及 `macos-26` runner。只构建 ARM64 并执行原生测试，不重复打包 DMG；不设为主流水线必需检查。发布前如涉及 macOS 原生行为或 ARM64 特有代码，应手动对发布候选 SHA/标签完成原生验收。
- 交叉编译的架构只做静态检查，运行测试在原生架构上执行。每个 macOS job 的 Summary 会明确标注本次验证模式。
- 需要 Node.js 和 create-dmg

### Linux 构建
- 使用 Ubuntu 22.04
- 编译多个依赖库：SDL2, SDL2_ttf, libva, dav1d, libplacebo, FFmpeg
- 智能检测 Wayland 支持
- 生成 AppImage 格式

### SteamLink 构建
- 使用 Valve SteamLink SDK
- 交叉编译为 ARM 架构

## 使用说明

### 自动构建
每次推送代码或创建 PR 时，会自动触发构建。C++ 格式门禁先于 Windows、Linux、macOS 和 SteamLink 的构建及 Windows 回归测试，避免仅因格式错误占用多台 runner。

提交前先用 `pipx install clang-format==21.1.8` 安装固定版本，
运行 `bash scripts/cpp-format.sh --check`；失败时执行
`bash scripts/cpp-format.sh --fix` 并检查 diff。也可传入明确的 base-ref。
仍仅格式化 PR 触及的行，不自动推送或修改整仓。

### 发布版本
在 GitHub 上创建新的 Release 时，会自动构建并上传所有平台的构建产物。

发布 job 最后还会生成并上传签名的更新清单 `moonlight-vplus-update.json` 与
`SHA256SUMS.txt`（清单最后上传，随后经公共 URL 自检签名）。这一步依赖仓库 secret：

- `UPDATE_SIGNING_KEY_PEM`：更新清单签名私钥（PEM 全文；只做离线备份，不得入库）。
  缺失时发布 job 会明确报错并停止。预发布（prerelease）不生成清单；对稳定版 tag
  手工触发重建（workflow_dispatch）会重新生成并覆盖上传清单。

清单生成与校验脚本：`scripts/build-update-manifest.py`；设计与客户端消费方式见
`docs/update-feed-design.md`。

### 查看构建状态
- 在仓库主页查看构建状态
- 在 Actions 页面查看详细日志
- 构建产物在 Artifacts 部分下载

## 故障排除

### 常见问题

1. **Windows 构建超时**：
   - 检查是否有 "Terminate batch job (Y/N)?" 提示
   - 构建脚本会自动清理环境变量避免冲突

2. **Linux 包缺失**：
   - 确保使用正确的包名（Ubuntu 22.04）
   - Wayland 包会自动检测，不可用时会跳过

3. **Qt 版本问题**：
   - Windows/macOS 使用 Qt 6.x
   - Linux 使用 CI 安装的 Qt 6.x

4. **依赖库构建失败**：
   - 检查网络连接（需要下载源码）
   - 某些可选依赖失败不会影响主构建

### 环境要求

- **Windows**: Visual Studio 2022, Qt 6.12.1
- **macOS**: Xcode, Qt 6.11.3, Node.js
- **Linux**: 完整的开发环境，Qt 6.11.1
- **所有平台**: Git, 网络访问

### 密钥配置

需要在仓库设置中配置：
- `GH_BOT_TOKEN`: GitHub 个人访问令牌（用于 Release 上传）

## 自定义配置

### 修改 Qt 版本
编辑工作流文件中的 `install-qt-action` 版本参数。

### 添加新平台
在 `strategy.matrix` 中添加新的配置组合。

### 修改构建脚本
更新对应平台的构建步骤或脚本文件。

## 技术细节

### 构建缓存
- Qt 安装使用缓存加速
- macOS 按宿主架构、目标架构和工具链隔离编译缓存。每个架构的测试编译、应用构建耗时与 ccache 统计可在 Actions Summary 查看。
- macOS 和 Linux 按目标架构恢复当天的编译缓存，未命中时按前缀回退。PR 和标签构建只读取编译缓存。分支构建在产物验证和上传成功后，每个 UTC 日保存首份快照，手动运行的分支也可以预热缓存。
- 保存前按本轮开始时间裁剪 ccache，预留 60 秒时间余量。macOS 每个架构上限 500 MB，Linux 为 1 GB。ThinLTO 与对应架构的 ccache 一起保存，不使用 ccache 的裁剪命令。
- 默认分支每天 04:37 UTC 运行 `prune-compiler-caches.yml`。每个目标、工具链和缓存版本保留最新一份编译快照，同时移除已关闭 PR 的编译快照。其他分支、Qt、FFmpeg 和原生依赖缓存不参与清理。手动运行默认仅预览，取消勾选 `dry_run` 才会执行删除。
- Linux 的 FFmpeg 缓存指纹包含编译器、系统库版本及 Linux 构建步骤中的依赖与 FFmpeg 配置。单独调整 macOS 任务不会使其失效。

### 并行构建
- Windows: 自动检测并行度
- Linux: 使用 `$(nproc)` 自动检测
- macOS: 同一台 runner 串行构建两个架构，再合并打包

### 错误处理
- 自动重试机制
- 详细的错误日志
- 优雅的失败处理

这个工作流设计为开箱即用，无需额外配置即可在 GitHub Actions 中运行。
