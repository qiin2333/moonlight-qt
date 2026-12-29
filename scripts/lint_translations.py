#!/usr/bin/env python3
"""只读检查 Qt 翻译，默认检查简繁中文。返回 0 表示通过，1 表示发现问题，2 表示检查失败。"""

import argparse
from collections import Counter, defaultdict
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]
LANGUAGES = ROOT / "app" / "languages"
# 土耳其语的 100% 写作 %100，不能把它的前缀误读成 %10。
PLACEHOLDER = re.compile(r"%L?(?:[1-9][0-9]?(?![0-9])|n)")

# 只豁免完整名称，不能忽略包含这些词的按钮、提示或说明。
TERMS = {
    "HDR", "HDR10", "HDR10+", "HDR Vivid", "HLG", "PQ", "SDR",
    "AV1", "AVC", "H.264", "H.265", "HEVC", "HEVC (H.265)", "YUV 4:4:4",
    "FPS", "Mbps", "Hz", "kHz", "USB", "IPv4", "IPv6", "PC", "UUID: %1",
    "Moonlight", "Sunshine", "PyroWave", "DualSense", "EasyTier", "AlkaidLab",
    "Windows", "Windows x64 / ARM64", "macOS", "Linux", "iOS", "Android", "HarmonyOS",
    "EasyTier (GPL-3.0)", "usbipdcpp (LGPL-3.0)", "Bilibili", "Natpierce", "nits", "V-Sync",
}
SPEC = re.compile(r"(?:\d+|%[1-9]\d?)(?:p|K|x| (?:FPS|Mbps|Hz|kHz|bytes))")


def optional(context, source):
    # main.qml 用它比较 Qt 原生快捷键名称，不是设置页标题。
    return ((context, source) == ("QShortcut", "Settings")
            or source in TERMS or SPEC.fullmatch(source) is not None
            or not any(ch.isalpha() for ch in PLACEHOLDER.sub("", source)))


def find_lupdate(explicit):
    name = "lupdate.exe" if os.name == "nt" else "lupdate"
    # PATH 里可能先找到不支持新版 QML 语法的 Qt 5（例如 Conda 自带的版本）。
    if explicit:
        candidates = [explicit]
    elif os.getenv("QT_ROOT_DIR"):
        candidates = [Path(os.environ["QT_ROOT_DIR"]) / "bin" / name]
    else:
        candidates = [shutil.which(tool) for tool in ("lupdate6", "lupdate-qt6", "lupdate")]
        candidates.extend((Path.home() / "Qt").glob(f"6.*/*/bin/{name}"))
    for tool in filter(None, candidates):
        version = subprocess.run([tool, "-version"], capture_output=True)
        if b"lupdate version 6." in version.stdout + version.stderr:
            return tool
    raise ValueError("找不到 Qt 6 lupdate，请用 --lupdate 指定路径")


def messages(root, *, inactive=False):
    for context in root.findall("context"):
        for message in context.findall("message"):
            translation = message.find("translation")
            status = translation.get("type") if translation is not None else None
            if (status in ("obsolete", "vanished")) != inactive:
                continue
            key = (context.findtext("name"), message.findtext("source"),
                   message.findtext("comment", ""))
            yield key, message


def extract(tool):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "source.ts"
        # 即使 QML 解析失败，lupdate 也可能生成不完整的 TS 并返回 0。
        run = subprocess.run(
            [tool, "app", "-extensions", "c,cpp,h,hpp,mm,qml,js,ui",
             "-silent", "-locations", "absolute", "-ts", path],
            cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        )
        if run.returncode or b"error:" in run.stdout.lower():
            raise ValueError(run.stdout.decode(errors="replace").strip() or "lupdate 执行失败")
        result = {}
        for key, message in messages(ET.parse(path)):
            for location in message.findall("location"):
                file = (path.parent / location.get("filename")).resolve().relative_to(ROOT)
                location.set("filename", file.as_posix())
            result[key] = message
        if not result:
            raise ValueError("未提取到任何翻译条目")
        if not any(loc.get("filename").endswith(".qml") for msg in result.values()
                   for loc in msg.findall("location")):
            raise ValueError("未提取到 QML 翻译条目，请检查 lupdate 是否支持 QML")
        return result


def check(sources, root, unused=False):
    catalog = {}
    for key, message in messages(root):
        if key in catalog and key in sources and not unused:
            yield key, "重复"
        catalog[key] = message.find("translation")

    if unused:
        for key in catalog.keys() - sources.keys():
            yield key, "疑似废弃"
        return

    for key in sources:
        context, source, _ = key
        translation = catalog.get(key)
        if translation is None:
            if not optional(context, source):
                yield key, "缺失"
            continue
        forms = translation.findall("numerusform") or [translation]
        texts = ["".join(form.itertext()) for form in forms]
        if translation.get("type") == "unfinished" or not all(t.strip() for t in texts):
            if not optional(context, source):
                yield key, "未完成"
        elif any(Counter(PLACEHOLDER.findall(t)) != Counter(PLACEHOLDER.findall(source))
                 for t in texts):
            yield key, "占位符不匹配"


def print_stats(sources, languages, issues):
    required = Counter(c for c, s, _ in sources if not optional(c, s))
    failed = {(key, lang) for (key, _), langs in issues.items() for lang in langs
              if not optional(*key[:2])}
    counts = Counter(key[0] for key, _ in failed)
    print("模块                            必译 Key   通过/应有（按语言计）")
    for context in sorted({key[0] for key in sources}):
        total = required[context] * len(languages)
        if total:
            passed = total - counts[context]
            print(f"{context:32} {required[context]:4}       {passed}/{total}  ({passed / total:.1%})")
    total = sum(required.values()) * len(languages)
    print(f"合计 {sum(required.values())} 个必译 Key，{total - len(failed)}/{total} 通过")


def parse_args(description, update=False):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("languages", nargs="*", help="语言代码，如 zh_CN ja")
    parser.add_argument("--all", action="store_true", help="选择所有语言")
    if not update:
        mode = parser.add_mutually_exclusive_group()
        mode.add_argument("--unused", action="store_true", help="仅列出源码中未提取到的 Key，需人工核实动态调用")
        mode.add_argument("--stats", action="store_true", help="按模块汇总必译条目的覆盖情况")
    parser.add_argument("--lupdate", help="Qt 6 lupdate 可执行文件路径")
    args = parser.parse_args()
    files = {p.stem[4:]: p for p in LANGUAGES.glob("qml_*.ts")}
    if args.all and args.languages:
        parser.error("--all 不能与语言代码同时使用")
    if args.all or (update and not args.languages):
        languages = sorted(files)
    else:
        languages = sorted(set(args.languages or ["zh_CN", "zh_TW"]))
    if not files or not set(languages) <= files.keys():
        parser.error("可用语言：" + ", ".join(sorted(files)))

    return args, {lang: files[lang] for lang in languages}


def lint(sources, files, unused=False, stats=False):
    languages = list(files)
    issues = defaultdict(list)
    numbered = []
    for lang, path in files.items():
        root = ET.parse(path)
        if not unused and root.find(".//location[@line]") is not None:
            numbered.append(lang)
        for issue in check(sources, root, unused):
            issues[issue].append(lang)
    print("检查语言：" + ", ".join(languages))
    if numbered:
        print("翻译文件含源码行号，请运行 python scripts/update_translations.py " + " ".join(numbered))
    if stats:
        print_stats(sources, languages, issues)
        return int(bool(issues or numbered))
    if unused and issues:
        print("以下条目未被 lupdate 提取，请先核实动态引用。")
    for (key, problem), langs in sorted(issues.items()):
        context, source, comment = key
        suffix = f" ({comment})" if comment else ""
        other = sorted(set(languages) - set(langs))
        affected = ", ".join(langs)
        if other and len(other) < len(langs):
            affected = f"除 {', '.join(other)} 外的 {len(langs)} 种语言"
        where = "app/languages"
        if key in sources:
            loc = sources[key].find("location")
            where = f"{loc.get('filename')}:{loc.get('line')}"
        print(f"{where} [{context}] {problem} [{affected}] {source!r}{suffix}")
    print(f"{len(sources)} 个源码条目，{len(languages)} 种语言，"
          f"{len({key for key, _ in issues})} 个条目有问题")
    return int(bool(issues or numbered))


def main():
    args, files = parse_args(__doc__)
    return lint(extract(find_lupdate(args.lupdate)), files, args.unused, args.stats)


if __name__ == "__main__":
    if os.name == "nt":
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stderr.reconfigure(encoding="utf-8")
    try:
        sys.exit(main())
    except (OSError, ValueError, ET.ParseError) as error:
        print(f"检查失败：{error}", file=sys.stderr)
        sys.exit(2)
