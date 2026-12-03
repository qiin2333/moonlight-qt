# 更新检查长期方案：签名更新清单

日期：2026-12-03

状态：阶段 1（发布侧）、阶段 2（客户端）已实现（PR #338）；阶段 3、4 未做。偏差见文末“实现记录”

## 背景

2026-12-02、12-03 连续两天，本机点“立即检查”都返回“无法检查更新”。根因不是代码回归：
更新检查只请求不带令牌的 GitHub REST API，而 GitHub 对未认证请求按**来源 IP** 限每小时
60 次。本机的 GitHub 流量走的是与别人共享的代理出口，额度被别人用光后请求被拒（403）。

两天里的实测：

- 用和应用相同的请求复现，返回 403，响应头 `x-ratelimit-remaining: 0`；应用日志是
  `Update checking failed: ... status code 403`。
- 额度重置后同一请求恢复 200，但那个出口的额度一重开就被别人继续消耗：12-02 是 100 秒内
  从 6 涨到 15，12-03 是 76 秒内用掉 4 次。12-02 那 100 秒里本机没有任何到 GitHub API 的
  连接，所以那些请求不是本机发的。
- 同一个请求换一个 GitHub API 地址发出去就返回 200。失败与否只取决于请求落到哪个出口。

结论：等待重置、重试、加退避都救不了，因为额度不在自己手里。要换掉的是“只依赖未认证
API”这个设计本身。

## 现状事实

| 环节 | 现在的做法 | 问题 |
|---|---|---|
| 版本检查 | [autoupdatechecker.cpp](../app/backend/autoupdatechecker.cpp) 请求 `api.github.com/repos/qiin2333/moonlight-qt/releases/latest`，不带令牌；每次启动查一次，点一次查一次 | 受 60 次/小时/IP 限制，共享出口下必然失败 |
| 选包与校验 | 从同一个 API 响应里按文件名前后缀选安装包，`digest` 字段当 sha256 | 版本号和摘要绑在同一个接口上，接口不可用就一起没了 |
| 应用内安装 | [portableupdateinstaller.cpp](../app/backend/portableupdateinstaller.cpp)：macOS 强制校验摘要；Windows 摘要为空时不校验 | Windows 留着一条“不校验”的分支 |
| 失败提示 | [AboutSettingsPage.qml](../app/gui/settings/AboutSettingsPage.qml) 只显示一句“无法检查更新” | 用户不知道该去哪里手动下载 |
| 发布 | [build.yml](../.github/workflows/build.yml) 的 `release` job 在 release **发布之后**才构建并上传资产 | 发布页先出现，资产晚 17–27 分钟才就绪；这期间客户端被告知“有新版本”却没有安装包 |
| 残留 | 更新工作目录 `.MoonlightUpdate-*` 只由收尾脚本清理 | 本机 `/Applications` 下留着一个 8 月 31 日的 63 MB 残留 |

资产就绪时间的三次测量：v6.5.9 发布后 26 分 49 秒、v6.5.10 是 18 分 05 秒、v6.5.11 是
17 分 38 秒。

可以借鉴的现成做法：

- 上游 Moonlight 用静态清单 `https://moonlight-stream.org/updates/qt.json`，不受 API 限流
  影响。本 fork 在 31484550 换成了 GitHub API。
- 组织的 `AlkaidLab/sunshine-client-fingerprint-rules` 已经有一套签名清单：`{payload, signature}`
  信封，对 payload 的原始字节做 RSA-3072/SHA-256 签名，消费者内置 PEM 公钥，私钥只存在
  Actions secret 里。
- 组织的 `AlkaidLab/alkaidlab-release-relay` 把 GitHub 发布校验后镜像到 MirrorChyan，是大
  陆分发通道。目前只配置了 Foundation Sunshine 的 Windows x64。

## 目标

1. 版本检查不再依赖任何按 IP 限流的接口，大陆直连、海外、共享出口、代理网络下都稳定。
2. 每一步失败都有降级：换源，用缓存，退回旧 API，最后至少给出发布页链接。
3. 应用内安装的 sha256 全平台强制，并且不再来自 GitHub API。
4. 清单只在全部安装包就绪之后发布。
5. 新逻辑放在 fork 新增的文件里，不再扩大 `autoupdatechecker.cpp` 与上游的差异面。
6. 对现有客户端零破坏：资产命名和 GitHub 发布方式保持兼容。

## 非目标

- 增量和断点续传下载。GitHub 资产支持 Range 请求，可以以后再加。
- Linux AppImage 和 Steam Link 的应用内自更新。
- Windows 安装版的静默升级，仍然是下载后手动安装。
- 安装包本身的代码签名与公证。那是另一条线，本方案只保证装上去的就是发布流水线算过
  摘要的那一份。
- 更新请求跟随系统代理。全局禁用代理是上游的既有决定。
- 灰度发布和强制更新。

## 方案总览

发布时自动生成一份签名的静态清单，客户端从多个静态源取清单，全部失败才退回现在的
GitHub API。清单里带每个平台安装包的地址、大小和 sha256，应用内安装不再依赖 API 的
`digest` 字段。

选静态清单而不是自建接口，是因为静态文件可以放在任何 CDN 上、可缓存、没有配额，也没有
需要维护的服务端。上游和组织的签名清单都是这个形态。

```text
发布侧
  构建全部平台的产物
  → 确认资产已全部上传，且摘要与本地一致
  → 生成清单和 SHA256SUMS.txt
  → 用私钥签名
  → 清单作为最后一个资产上传
  → 同步到 CDN 或镜像（后续阶段）

客户端
  启动，或点“立即检查”
  → 同时向所有源取清单，取版本最高的有效清单，其余请求取消
      www.alkaidlab.cn（大陆快）、GitHub release 固定地址（海外快）、
      www.alkaidlab.com（可选）
  → 验签，解析，选本平台的条目
  → 已是最新，或者：有新版本 → 下载，校验 sha256，应用内安装
  → 所有源都失败：用缓存，再不行退回 GitHub API，最后给出发布页链接
```

## 1. 更新清单

### 1.1 格式

信封沿用组织那套签名清单的格式，多一个 `key_id` 用来轮换密钥：

```json
{
  "key_id": "qt-update-2026",
  "payload": "<base64：下面这段 JSON 的原始字节>",
  "signature": "<base64：RSA-SHA256 签名>"
}
```

payload：

```json
{
  "schema": 1,
  "version": "6.5.12",
  "published_at": "2026-12-05T02:48:20Z",
  "notes_url": "https://github.com/qiin2333/moonlight-qt/releases/tag/v6.5.12",
  "assets": {
    "win-x86_64-setup": {
      "name": "Moonlight-VPlus-Setup-6.5.12.exe",
      "size": 71783477,
      "sha256": "…",
      "url": "https://github.com/qiin2333/moonlight-qt/releases/download/v6.5.12/Moonlight-VPlus-Setup-6.5.12.exe"
    },
    "macos-universal": { "…": "…" }
  }
}
```

| 字段 | 含义 |
|---|---|
| `schema` | 清单格式的主版本。客户端只认它认识的主版本，不认识的字段一律忽略，方便以后加字段 |
| `version` | 最新稳定版的版本号 |
| `published_at` | 发布时间，只用于展示和排查 |
| `notes_url` | 发布页。本平台没有条目时用它作为下载入口 |
| `assets.<key>` | `name`、`size`、`sha256`、`url`；可选 `os_min`、`mirrors` |

`url` 用带版本号的固定地址，不用 `latest/download`，这样旧清单里的链接永远有效。

`os_min` 是可选的最低系统版本。有了它，将来某个版本抬高系统要求时，旧系统上的客户端
不会被引导去装一个装上就打不开的包。发布脚本默认不填。

写法与 `QSysInfo::productVersion()` 一致：macOS 是产品版本（如 `15.2`），Windows 是
市场版本（`10`、`11`，可带 `.0`）。Windows 也接受带 build 号的写法（`10.0.<build>`，
或 `11.x.<build>`）：客户端改用 RtlGetVersion 的 `10.0.<build>` 比较，`11.x.<build>`
按构建号 22000 起映射，避免把 `10.0.19045` 这样的要求误判成不满足。最多写 3 段：客户端
只能比较到 build 号，`10.0.22631.1` 这类带 UBR 的写法按格式错误处理，整份清单不采信。
当前系统版本取不到（比如 `unknown`）时按“未知”处理，不拦截更新。

| key | 文件 | 客户端行为 |
|---|---|---|
| `win-x86_64-setup` | `Moonlight-VPlus-Setup-<版本>.exe` | 浏览器下载 |
| `win-x86_64-portable`、`win-aarch64-portable` | `Moonlight-VPlus-Portable-<x64 或 arm64>-<版本>.zip` | 应用内更新 |
| `macos-universal` | `Moonlight-VPlus-<版本>-universal.dmg` | 应用内更新 |
| `linux-x86_64-appimage`、`linux-aarch64-appimage` | `Moonlight-VPlus-<版本>-<架构>.AppImage` | 浏览器下载 |
| `steamlink` | `Moonlight-VPlus-SteamLink-<版本>.zip` | 浏览器下载 |

Windows ARM64 只有便携版，所以没有 `win-aarch64-setup`。Windows 安装版的别名资产
（`MoonlightSetup-*.exe`）不进清单，那是给旧客户端过渡用的。

### 1.2 签名

- 沿用组织现有的做法：自签证书，私钥只存在仓库的 Actions secret，公钥证书提交进仓库并
  编进客户端。
- 客户端只信签名，不信传输通道。签名不对就把这个源当作坏的，不再采信它。
- 客户端内置一张证书表，按 `key_id` 选证书，轮换期两张并存。
- 不需要新依赖：应用在所有平台都已经链接 OpenSSL，配对证书用的就是它。验签用
  `EVP_VerifyInit_ex` 这一组接口，代码里现有分支兼容的 OpenSSL 版本都有，不用再加版本
  判断。Steam Link SDK 里带的 OpenSSL 是哪个版本我没有核实，实现时先确认。

建议从第一天就签。清单一旦同步到网站 CDN 或镜像，信任面就从“GitHub 发布”扩大到“网站
部署链路”。不签名的清单如果被篡改，大陆用户会从离他们最近的 CDN 源拿到它，被引导去
装一个摘要正确的恶意包。

不想管密钥也可以不签，但那样清单只能放在 GitHub release 资产这一个源上，信任模型和
今天一样。

### 1.3 来源与选择

| 源 | 地址 | 特点 |
|---|---|---|
| A | `https://github.com/qiin2333/moonlight-qt/releases/latest/download/moonlight-vplus-update.json` | 不需要任何基础设施；不受 REST 限流；实测重定向不缓存，新版本发布后立刻生效 |
| B | `https://www.alkaidlab.cn/updates/moonlight-vplus.json` | 阿里云 CDN；本机大陆直连实测三次是 0.33–0.40 秒；需要站点的部署入口 |
| C | `https://www.alkaidlab.com/updates/moonlight-vplus.json` | Cloudflare，可选的冗余 |
| 兜底 | 现有的 GitHub API | 只在所有清单源都失败、原因不是断网或超时、且 API 自己没被限流时才用 |

**不排顺序，同时请求，取版本最高的有效清单**，其余请求取消。

最初想按界面语言排顺序，和 `useMainlandLinks` 一样。这个做法不对，因为语言不等于位置。
用户里有不少是人在海外的中文用户，按语言排会让他们先去撞 `.cn`；反过来，大陆用英文
界面的用户会先去撞 GitHub。同一个出口下几个源的快慢差得很远，让网络自己选最省事。
本机当时的实测：

| 源 | 走的路 | 结果 |
|---|---|---|
| `www.alkaidlab.cn` | 大陆直连 | 0.14–0.40 秒 |
| GitHub release 固定地址 | 经海外出口 | 三跳，约 3 秒才拿到第一个字节 |
| `www.alkaidlab.com` | 经同一海外出口 | 首字节 1.6–2.2 秒 |
| `api.github.com`（现在的做法，作对照） | 经同一海外出口 | 首字节 0.93–1.34 秒 |

### 1.4 海外用户

海外不需要新增任何基础设施：

- **取清单**：GitHub release 就是离海外用户最近的源。`alkaidlab.com` 走 Cloudflare，
  是可选的全球冗余。`alkaidlab.cn` 在海外同样可达，实测经海外出口返回 200。
- **下载安装包**：清单里的地址本来就指向 GitHub 的发布资产，由 GitHub 自己的 CDN 分发，
  海外访问是最快的，保持不变。
- **限流**：海外的校园网、公司出口、VPN 同样是很多人共用一个 IP，现在的 API 方案在那些
  网络下也会撞 60 次的限制。清单方案对它们一样有效。

以后给大陆加安装包镜像时，海外用户要继续走 GitHub 的主地址，客户端只在主地址失败或
明显偏慢时才去试镜像。首期没有镜像，这一步现在不用做。

本机的“海外出口”是一个共享代理，不代表海外用户的真实线路，上面的数字只用来说明几个源
之间差距很大。大陆直连和海外真机的实际表现都要在上线前验收一次。

## 2. 客户端

### 2.1 取流与降级

- 所有源同时发出请求，全量取。总时限 15 秒，和现在一样，界面最多等这么久。
- 第一份有效清单到达后，再等至多 1 秒，收齐这段时间里其他源的有效清单，取版本最高的
  那个，其余请求取消。多等这 1 秒是为了防某个源卡在旧版本：只要有一个源是新的，用户
  就能拿到新版。
- 404、410、403、429、5xx、超时、DNS 失败、验签失败：这个源出局，不影响其他源。403 和
  429 按响应头记下这个源的重试时间，下次直接跳过。
- 选出的版本低于缓存里的版本：继续用缓存，见 2.2。
- 所有源都出局：有缓存按 2.2 处理。没有缓存时，只有失败原因不是网络层的才退回旧 API，
  因为断网时 API 同样会超时，再等一轮没有意义。
- 清单版本不高于当前版本：已是最新。本平台条目存在但不满足 `os_min`：不提示。

全部出局时按下面的顺序定原因，取第一条满足的：

1. 有源返回了清单，但验签或解析失败：`invalid`。
2. 所有响应都是 404 或 410：当作还没有清单，直接走旧 API。
3. 所有响应都是 403 或 429：`rejected`。
4. 有 5xx：`server`。
5. 没有任何源给出响应：连接被拒或 DNS 失败是 `offline`，等满时限是 `timeout`。

### 2.2 缓存

缓存最近一份验签通过的 payload 和它的取回时间。两条规则：

- 在线拿到的清单版本不低于缓存里的版本，才替换缓存。某个源一直卡在旧版本时，用户不会
  被它拉回去。
- 所有源都出局时才用缓存。缓存说“有新版本”：照常提示，下载地址带版本号、摘要在清单
  里，缓存再旧也不会变。缓存说“已是最新”：7 天内按缓存回答并注明“截至某日”，超过
  7 天按失败处理。

启动时的自动检查保持每次启动一次。清单只有几 KB，每次都全量取，不用条件请求。

### 2.3 失败分类与界面

| 原因码 | 触发条件 | 建议文案 |
|---|---|---|
| `offline` | DNS 或连接失败 | 无法连接更新服务，可以直接去发布页下载最新版 |
| `timeout` | 超过总时限 | 检查更新超时，可以直接去发布页下载最新版 |
| `rejected` | 所有源都返回 403 或 429 | 更新服务暂时拒绝了请求，请稍后再试 |
| `server` | 有源返回 5xx，且没有任何可用清单 | 更新服务暂时不可用，请稍后再试 |
| `invalid` | 所有源都验签或解析失败 | 更新信息校验失败，请到发布页手动下载 |

失败时在状态文字下面给一个“发布页”链接，指向
`https://github.com/qiin2333/moonlight-qt/releases/latest`。启动时的自动检查失败继续静默，
只有手动检查才显示原因。

具体文案和链接的形态属于界面方向，按既有约定实现前先给预览选项。

### 2.4 安装器

- sha256 全平台强制。Windows 摘要为空或格式不对时拒绝应用内安装，提示手动下载，和
  macOS 现在的行为一致。
- 下载顺序是先 `url`，失败再试 `mirrors`。首期 `mirrors` 为空。
- 启动时清理不属于存活进程、且超过 24 小时的 `.MoonlightUpdate-*` 和
  `MoonlightPortableUpdate-*` 工作目录。名字对得上的符号链接和 junction 不动，也不跟随。
- 现有的挂载、暂存、回滚脚本不动。

### 2.5 代码结构

| 文件 | 职责 |
|---|---|
| `app/backend/updatemanifest.h/.cpp`（新） | 信封解析、验签、payload 校验、平台条目选择。全部是纯函数，平台和架构作为入参，在任何系统上都能测到全部分支 |
| `app/backend/updatefeed.h/.cpp`（新） | 多源取流、超时预算、缓存读写、失败分类。`QNetworkAccessManager` 由外部注入 |
| `app/backend/autoupdatechecker.cpp` | 瘦成接线层，保留旧 API 路径作兜底。对外接口有小改，见“实现记录” |
| `scripts/build-update-manifest.py`（新） | CI 里生成清单、签名、写 `SHA256SUMS.txt` |
| `tests/update_manifest/`、`tests/update_feed/`（新） | 见测试计划 |

Steam Link 的工具链是 Qt 5.14。新代码不能用它没有的接口，比如 5.15 才有的
`setTransferTimeout`。超时沿用现有的定时器写法。

## 3. 发布流程

都在 `build.yml` 的 `release` job 里，排在“上传资产”之后：

1. **确认资产就绪**。用 `gh release view --json assets` 核对每个产物：存在、状态是
   `uploaded`、`digest` 与本地算出的 sha256 一致。不一致就让 job 失败。
2. **生成清单**。`scripts/build-update-manifest.py` 按确定的文件名找齐资产，算大小和
   sha256，写 payload，签名，同时输出 `SHA256SUMS.txt`。缺任何一个预期的资产就报错。
3. **上传清单**。清单是这次发布写入的最后一个资产。这样新客户端看到一个清单时，它
   描述的安装包一定已经都在了。
4. **自检**。把清单下载回来，用仓库里的公钥验签，确认版本号等于 tag。

几个细节：

- 预发布版不生成清单。客户端本来就不提示预发布版。
- 按 tag 重建的流程（`workflow_dispatch` 加 `publish_release`）会替换资产，所以同样走
  这几步，清单用覆盖上传。
- 同步到 CDN 是后续阶段。清单用 5 到 10 分钟的短缓存，发布后主动刷新。

另外两项属于流程加固，可以晚一点做：

- **每日巡检**。一个定时 workflow：从每个源取清单，验签，和最新稳定版比对，对每个
  安装包地址发 HEAD 请求。有不一致就报到一张跟踪 issue，写法和 `upstream-status.yml`
  一样。
- **先构建后发布**。现在是先发布 release 再构建。改成推 tag 后构建，创建草稿 release，
  传完资产和清单再发布。这样 `releases/latest` 在一切就绪之前不会变，旧客户端的那
  17–27 分钟空窗也就没了。代价是发布操作和现在不同。

## 4. 上线顺序

| 阶段 | 内容 | 依赖与影响 | 规模（粗估） |
|---|---|---|---|
| 1 发布侧 | 清单生成、签名、最后上传、自检 | 对现有客户端零影响：多出来的 `.json` 资产不匹配任何后缀，旧客户端会忽略 | workflow 约 60 行，脚本约 250 行，Python 测试 |
| 2 客户端 | 取流（带全部计划中的源）、缓存、失败文案、摘要强制、残留清理 | 依赖阶段 1 已合入。随下一个版本发布，之后的客户端不再依赖 API | C++ 约 700–900 行，两个测试目录 |
| 3 大陆分发 | 把清单同步到 CDN | 纯发布侧，不需要再发客户端。前提是阶段 2 写代码之前已经定下源地址 | 小 |
| 4 流程加固 | 每日巡检；可选的先构建后发布 | 可选 | 巡检约 80 行 |

阶段 1 和阶段 2 是核心，建议一起做进下一个版本。阶段 2 的客户端一次带上全部源地址：
CDN 那条在阶段 3 完成前返回 404，并行取流时会被自动忽略。这样阶段 3 只动发布侧。
如果决定不用 CDN，就在阶段 2 写代码之前把那条地址去掉。

现有客户端（6.5.11 及更早）仍然走 API，它们的问题只有升级后才消失，升级前只能引导
手动下载。

MirrorChyan 作为大陆的安装包镜像值得评估，但需要官方资源 ID，中继现在又是一个产品只有
一条资产规则，而本项目有七个安装包。清单里的 `mirrors` 字段是预留的接入口，等那边
理顺了再加，不需要改客户端。

## 5. 测试计划

- `tests/update_manifest`（C++，不联网）：信封解析；签名通过、payload 被改、密钥不对、
  签名截断；缺字段、类型错、未知字段可接受、不认识的主版本拒绝；全平台的条目选择矩阵；
  版本比较与不降级；`os_min` 不满足时不提示。
- `tests/update_feed`（C++，本地起 HTTP 服务）：几个源并行且版本不同时取高的，其余请求
  被取消；1 秒宽限期的上限；单个源返回 200、404、403、429、500、超时、畸形响应时都不
  影响其他源；在线结果比缓存旧时保留缓存；全部出局时的原因归类；总时限；缓存的过期
  语义；旧 API 的触发条件。
- 同一个目录下的 Python 测试：资产发现、缺资产报错、sha256、签名、`SHA256SUMS.txt`。
  挂在现有的 `version-tests` job 里。
- CI 注册：按 [tests/README.md](../tests/README.md) 的约定加进 `run-test.bat` 的循环。
- 实机验收：大陆直连无代理；共享出口（本机现状）；断网和 DNS 失败时的文案与缓存；
  macOS 应用内升级及回滚；Windows 便携版应用内升级；本地起一个服务返回假签名，确认被拒。

## 6. 风险与对策

| 风险 | 对策 |
|---|---|
| 签名私钥泄露或丢失 | 客户端只认内置证书表。换新密钥、发一版移除旧证书即可作废。私钥离线备份一份 |
| 资产齐了但清单没传上 | 客户端退回旧 API，或提示到发布页手动下载。每日巡检会发现 |
| CDN 缓存了旧清单 | 客户端在几个源里取版本最高的，只要有一个源是新的就能拿到新版。清单仍用 5 到 10 分钟的短缓存 |
| 并行请求多发了流量 | 清单只有几 KB，每次检查多发两三个请求，可以忽略 |
| GitHub 的 `latest/download` 行为变化 | 还有 CDN 源和旧 API。清单里的 `url` 不依赖它 |
| 上游合并冲突 | 核心逻辑在新文件里。`autoupdatechecker.cpp` 增加的是接线代码，冲突面集中在这一处 |
| 新方案上线前的旧客户端 | 无解，只能手动下载。发布页和官网保持直链 |

## 7. 需要你确认的事

1. 签名是否从第一天启用。建议启用。启用需要你生成密钥对、把私钥放进仓库的 Actions
   secret 并离线备份。
2. 清单是否同步到 `alkaidlab.cn` 和 `alkaidlab.com`。这决定客户端里带哪些源地址，要在
   阶段 2 写代码之前定下来。需要知道站点的部署方式和写权限在谁手里。
3. 是否把发布改成先构建后发布。
4. 失败文案和“发布页”链接的界面形态。

## 附：否决的备选

- **继续只用 GitHub API，加重试和退避**：额度按出口 IP 计算，客户端自己救不了自己。
- **客户端里内置 token**：配额变成所有用户共享的一个池，而且 token 会泄露。
- **把网页端点 `expanded_assets` 当主路径**：那是未公开的接口，HTML 结构随时会变。它只适合
  当临时补丁，不适合当长期方案。
- **自建动态更新接口**：要维护服务端。静态清单加 CDN 已经够用，将来要做灰度再上。

## 8. 实现记录（2026-12-03）

阶段 1、阶段 2 已按本稿实现，与设计稿一致的要点不再重复，这里只记偏差和落地细节：

- **`autoupdatechecker.cpp` 没有做到“只减不增”**：清单、旧接口兜底和总时限的接线都放在
  这个文件里。对外接口也有改动：`onUpdateCheckFailed()` 多了原因参数，新增
  `onUpdateCheckUsedCache`、`canInstallUpdate()` 和 `releasePageUrl()`，去掉了没有调用方的
  `supportsInAppUpdate()`。
- **客户端源列表只带了一条 GitHub 清单地址**。设计里说阶段 2 一次带上全部源（含 CDN 占位），
  实际先只发 GitHub 一条：CDN 地址属于阶段 3 的决策，没定下来之前写死一条 404 地址只会
  给每次检查增加一次无效请求。加源只需改 `updatefeed.cpp` 的常量。
- `mirrors` 字段解析时按未知字段忽略，不使用。
- 摘要强制已全平台落实：没有合法 sha256 时 `installUpdate()` 直接拒绝并提示手动下载；
  `verifyUpdateArchive()` 对空摘要兜底失败。
- 残留清理按设计落实：工作目录名里带 pid 和创建时间，启动时删除“创建超过 24 小时且
  所属进程已不在”的 `.MoonlightUpdate-*`（macOS）/ `MoonlightPortableUpdate-*`（Windows）。
- 失败文案与界面形态按预览选项定稿：状态行按原因给文案（offline/timeout/rejected/
  server/invalid），下面给「发布页」HardLink；缓存回答“已是最新”时写成“截至 YYYY-MM-DD
  已是最新版本”。启动自动检查失败仍静默。
- 测试与 CI：`tests/update_manifest`（C++，Windows + macOS；python unittest 在 version-tests
  的 Ubuntu 上跑）和 `tests/update_feed`（Windows + macOS，本机随机端口 HTTP 源）已注册进
  `build.yml` 与 `build-macos.yml`。
- 发布侧的签名单步依赖 Actions secret `UPDATE_SIGNING_KEY_PEM`（私钥 PEM 全文）；secret
  缺失时 workflow 明确报错并停止。清单和 `SHA256SUMS.txt` 最后上传，上传后经公共 URL
  自检一遍签名。
- 前置条件：当前最新 release 里还没有清单资产，客户端在下一个正式 release 之前会一直
  404 → 走旧 API 兜底；旧 API 限流时沿用原有失败提示。
- 混合的 HTTP 失败（例如一个源 404、另一个 429）整类归不了因时按“非网络层”处理：优先
  `NotFound`，其次 `Rejected`，不再落到 `Offline`——否则调用方会把本来可用的旧接口也跳过。
- 缓存保存的是验签通过的信封原文，读出时按当前信任表和 `assetKey` 重新验签解析：证书
  撤销/轮换后旧缓存自动失效，条目也按当前构建重新选择。
- 旧接口兜底与清单源共用同一个 15 秒总预算；清单用掉的时间会从旧接口的超时里扣掉，
  用完就以 `timeout` 结束，不再追加一轮等待。
