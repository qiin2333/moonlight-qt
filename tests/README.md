# tests/

每个子目录是一个独立可执行测试,`qmake && make` 后直接运行,退出码非零即失败。
CI 统一经 `scripts/run-test.bat`(Windows)调用,法规约见脚本头注释;新测试加入
CI 时在 build.yml 对应步骤加一行 `call scripts\run-test.bat <目录> <TARGET>`。

断言风格尚未统一(require 累积 / CHECK 返回行号 / qFatal 混用),新测试建议用
`require(bool, QString)` 累积风格(clipboard_payload_routing 是范本),保持
main() 短、被测逻辑走生产源文件直编(见各 .pro 的 SOURCES)。

## CI 覆盖(.github/workflows/build.yml)

| 目录 | 验证内容 | CI 平台 |
|---|---|---|
| derive_version | scripts/derive-version.py 版本号推导 | Ubuntu(unittest) |
| pyrowave_preferences | PyroWave 启用/禁用构建下的设置通知、保存、环境变量及 SDR/HDR 色彩覆盖 | Ubuntu(Qt) |
| pyrowave_color_contract | SDR/HDR10/HLG 位深、色彩匹配与静态 HDR 元数据；使用固定版本的 PyroWave 头文件和真实 libavutil，无需 GPU | Ubuntu |
| cursor_shape_classification | 光标位图 → 形状分类器的判定矩阵 | Windows |
| clipboard_payload_routing | 剪贴板状态、复合内容、文件保护、IPC 分帧、本地 TLS 传输回归，以及主机文件 offer 的校验、blob 清单与断点下载（offscreen） | Windows + macOS |
| file_materializer | 主机文件下载到临时目录的内容、目录结构、失败与取消处理 | macOS |
| clipboard_helper_lifecycle | helper 异常退出、响应超时、进程管道背压；Linux 真实启动及重启的环境传递 | Windows + Linux |
| clipboard_helper_finder_mock | 离屏模拟 Finder 复制，通过真实 helper IPC 和本地 TLS 验证文件传输与进程退出 | macOS |
| clipboard_helper_inbound_mock | 通过 helper IPC 和本地 TLS 模拟主机复制文件，验证目录、多文件、失败清理及缓存生命周期 | macOS |
| clipboard_wayland | 正式 helper 与 wl-copy/wl-paste 的双向文本，原生 Wayland data-control 关闭/开启/关闭对照 | Linux(headless Sway) |
| virtual_file_clipboard | 主机复制的文件以虚拟文件放进 OLE 剪贴板：文件描述、按需读取的流、短读补齐、Seek、读取失败、所有权与清空 | Windows |
| overlay_button_position | 悬浮按钮归一化/还原坐标的跨分辨率往返 | Windows |
| file_mapping_websocket_framing | 文件映射 WS 帧解析(fin/分片/ping-pong) | Windows |
| shared_helpers | 配对证书策略、版本比较与 GFE 兼容性回退 | Windows |
| amf_lifecycle | AMF 会话探测、初始化/重配/帧处理失败、析构与多会话的对象/DLL 释放顺序 | Windows |
| file_mapping_transport | 本地 TLS 配对/缓存连接身份/重定向校验，WS Upgrade 与 RPC ID/重入回归 | Windows |
| file_mapping_mirror_e2e | 主机文件镜像端到端(FakeRemoteVfs + 挂载提供方) | Windows |
| usb_forwarding_capability | helper 能力 JSON 解析(端口/token/畸形输入) | Windows |
| usb_forwarding_environment | USB 转发就绪态 → 错误文案映射(--require-ready 走活探测) | Windows |
| usb_forwarding_backend_list | moonlight-usbd `list --json` → 设备表解析 | Windows |
| usb_forwarding_backend_sysfs | Linux sysfs 枚举 → 设备表解析（夹具目录，跳过 hub/接口/根 hub） | Linux |
| ds5_ir_renderer | DualSense IR 渲染、PCM 边界和控制报文 | Windows |
| ds5_haptics_worker | 生产发送线程的状态顺序、阻塞写入、设备切换、停止屏障和短效果排空 | Windows |
| ds5_bt_haptics | 蓝牙 DualSense 触觉报文 0x34：CRC、报文布局、48 kHz → ~2.1 kHz 降采样 | Windows |
| keyboard_state | 扩展键区分、国际键标志、失焦松键失败重试 | Windows |
| mouse_mode | 鼠标模式旧配置迁移、持久化及快捷键状态转换 | Windows |
| cli_mouse_mode | 鼠标模式命令行参数、旧参数兼容和冲突 | Windows |
| gamepad_sensor_rate | 低传感器频率周期存储、禁用值、全频率范围限速上界 | Windows |
| pen_history_selection | 手写笔历史选择 | Windows |
| stylus_replay | 手写笔录制回放 | Windows |
| overlay_event_wake_state | 悬浮菜单事件唤醒状态 | Windows |
| overlay_button_native_wake | 悬浮按钮原生唤醒 | Windows + macOS + Linux(xvfb) |
| overlay_toast_event_state | 悬浮 toast 事件状态 | Windows |
| overlay_menu_navigation | 悬浮菜单键盘/鼠标导航(QTest 事件,需 offscreen) | Windows |
| settings_localization | 中文翻译 .qm + 设置页布局(qmltestrunner) | Windows |
| close_to_tray | 托盘延迟启动、后端切换、可选模块缺失、窗口重新显示后的状态恢复、串流期间禁用托盘、方向键/回车及鼠标操作(qmltestrunner)，Linux 另验应用级退出 | Windows + Linux + macOS |
| status_notifier_host | 私有 D-Bus 会话中检查真实 Host 状态查询（无 watcher、无 host、host 已注册、错误类型、属性查询失败与超时） | Linux |
| linux_display_event_monitor | Linux 显示事件唤醒 | Linux |
| reconnect_video_callbacks | 会话内重连时拉取式渲染器的回调(真实 fixupMissingCallbacks);python 门禁:拉取的帧也标记已收到视频 | Windows + Linux(python) |
| update_manifest | 更新清单信封的验签、条目校验、密钥选择，含发布脚本生成清单的互通样例；同目录另有发布脚本的 python unittest(version-tests 里跑) | Windows + macOS |
| update_feed | 多源并行取流、宽限期选最高版本、429/403 跳过、缓存降级与失败分类；只连本机随机端口的 HTTP 源 | Windows + macOS |
| resolution_match | 客户端驱动分辨率:Session 方法 + 源码门禁(python unittest,需 C++ 编译器) | Linux |

## 仅本地/手动

| 目录 | 说明 |
|---|---|
| usb_forwarding_tunnel | USB/IP 隧道手动联调探针:需要 10 个 CLI 参数和真实 usbipd 服务端,不能进 CI。用法看 main.cpp 头注释 |
| `file-mapping/smoke/` | 文件映射冒烟二进制,复用 app 源码,手工构建运行。刻意**不注册**进 moonlight-qt.pro 的 SUBDIRS:它链接 app 后端与 OpenSSL,注册会给全部平台构建(含 SteamLink 老工具链)平添失败面,而它没有自动化验证价值 |

`resolution_match` compiles the production Session resize/report methods with fake
time, window geometry, transport and decoder-reset events. Run `python -m unittest
discover -s tests/resolution_match -p 'test_*.py'` from a C++ compiler environment
(MSVC developer shell on Windows). It covers disabled/unsupported hosts sending
nothing, debounce, one outstanding request, timeout, 1:1 display gating, fullscreen,
decoder reset failure and host-initiated changes with matching disabled. Source
integration gates also protect unique SDL event codes, connection-state reset and
the single input-dimension setter.

Window matching defaults off. It needs a Foundation Sunshine build containing
[AlkaidLab/foundation-sunshine#729](https://github.com/AlkaidLab/foundation-sunshine/pull/729)
with `allow_client_resolution_change` enabled; normal releases without its negotiated
`0x2000` capability stay inert. These tests do not alter a host or its display.

## 约定

- 测试**不得**把 Makefile/.o/可执行文件提交进仓库(.gitignore 已覆盖
  `tests/*/{Makefile*,.qmake.stash,*.o,release,debug}`),历史上曾误提交过
  Linux 二进制毒化 Windows 构建(.qmake.stash 被 MSVC qmake 加载直接报错)。
- 被测生产代码有平台分支的(如 clipboardsync.cpp 的 macx 段),跨平台跑法在
  .pro 里用条件 SOURCES 处理,别在测试里复制逻辑。

AMF 生命周期测试直接编译生产 `AmfSession`，通过实现 SDK C ABI 的测试 DLL 注入初始化、
重配和帧处理失败，验证对象释放顺序、空返回、重复清理和多会话 DLL 引用，不访问会话私有字段。
装有支持视频超分的 AMD 驱动时，
可执行 `scripts\run-test.bat amf_lifecycle amf_lifecycle --hardware`，额外验证真实 D3D11/AMF
的 NV12/P010 放大/缩小、锐度重配、帧拷贝、重配失败清理和析构；此硬件选项不在 CI 中运行。
独立搭建 VP 管线的[诊断工具](https://github.com/qiin2333/moonlight-qt/tree/22bdda430ac75060282386e9c59bb57aed910ca8/diagnostics/d3d11-vp)
已拆到单独分支，只检查驱动资源组合，不作为生产渲染器回退路径的回归证明。

剪贴板 TLS 回归仅访问本机随机端口。`clipboard_payload_routing/fixtures/` 中的证书和私钥是公开测试素材，不能用于实际配对；证书有效期至 2036 年，届时需要更新。测试不会访问用户配对凭据，也不使用系统剪贴板。macOS 的原生剪贴板及 Finder 文件粘贴路径仍需实机验证。
