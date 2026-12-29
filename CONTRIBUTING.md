# 提交 Checklist —— 什么能进 PR,什么不能

> 公开仓库面向所有人(含竞争对手与爬虫)。**拿不准的就不提交**,问维护者。

## ✅ 可以提交

- 代码、测试、构建脚本(qmake/.pro、CMake、CI workflow)
- 技术文档:docs/ 下的设计文档、SOP、架构说明
- vendored 依赖变更(submodule 指针、补丁、钉值;需与上游测试组合对齐)
- 修复明确问题、有复现方式的本地工具脚本(scripts/)
- 翻译与文案

## ❌ 禁止提交

- **业务与商业资料**:项目包、客户与部署文档、商务与运营材料 →
  放本地 `projects/`(已 gitignore),永不入库
- **密钥与凭据**:证书、token、密码、SSH key、`.env`;「示例里顺手填的真实值」也算
- **内网信息**:内网域名 / IP 段、网络拓扑、服务器清单、端口约定
- **本机环境**:IDE 与 agent 目录、`build/`、`libs/`、个人绝对路径
- **大文件与构建产物**:二进制、调试 dump、日志、Makefile/.o(曾毒化过构建)

## 提交前 30 秒自检

1. `git status` —— 新增文件清单里有没有「不该在这」的东西?
2. 对暂存内容 grep 一遍敏感词:
   `git diff --staged | grep -iE "token|secret|password|foundation|基地|内网|192\.168|10\."`
3. 单文件超过 1 MB?停下确认不是产物或资料包。
4. 文档里出现具体客户名 / 项目代号 / 服务器名?→ 移到本地 projects/ 或删掉。

## 更新翻译

新增或修改界面文案时，**只提供英文原文和中文译文即可提交 PR**，其余语言由仓库维护者补齐。
英文原文直接写在源码的 `qsTr()` 或 `tr()` 中，无需单独创建英文翻译文件。
中文可按你熟悉的语言版本提交，简体用 `zh_CN`，繁体用 `zh_TW`。

以简体中文为例，在仓库根目录运行以下命令。需要 Python 3.9+ 和 Qt 6 的 `lupdate`。

```sh
python scripts/update_translations.py zh_CN
```

这条命令只更新 `app/languages/qml_zh_CN.ts`。同时更新简繁中文时可传入 `zh_CN zh_TW`。
如果找不到 Qt 6，可用 `--lupdate` 指定可执行文件路径。

脚本按模块追加缺少的必译条目，保留已有译文和来源文件名，移除行号。
请用这个入口更新 `.ts`，直接运行 Qt 的 `lupdate` 会重新写入行号。
脚本完成写入后会自动检查。新条目标记为 `unfinished`，此时退出码 1 表示还有文案待处理。
填好译文、去掉对应的 `type="unfinished"` 后，运行下面的只读检查。

```sh
python scripts/lint_translations.py zh_CN
```

维护者可运行 `python scripts/update_translations.py` 更新全部语言，补齐译文后用
`python scripts/lint_translations.py --all` 检查全部语言。
旧文案不会自动删除。可用 `python scripts/lint_translations.py --all --unused` 查看清单，
确认没有动态引用后再删除。更新脚本只改 `.ts`，不编译 `.qm`。

## C++ 格式预检

修改 C/C++/Objective-C++ 文件后，先安装固定版本 `pipx install clang-format==21.1.8`。
提交并推送前运行 `bash scripts/cpp-format.sh --check`（默认比较 `origin/master` 的 merge-base）。
如需修复，运行 `bash scripts/cpp-format.sh --fix` 并检查 diff，再提交格式修复。
它与 CI 使用相同的改动行检查，不要求全量格式化历史代码。

## 历史案例

- 2026-09-18:一批业务项目材料曾误入 PR,发现后重写分支移除。
  `projects/` 因此整目录 gitignore —— 该目录下的东西**设计上就不进仓库**。
