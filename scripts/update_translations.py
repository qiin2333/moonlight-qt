#!/usr/bin/env python3
"""增量更新 Qt 翻译并检查，默认更新所有语言。需要 Python 3.9+ 和 Qt 6。"""

from copy import deepcopy
import os
from pathlib import Path
import sys
import xml.etree.ElementTree as ET

from lint_translations import ROOT, extract, find_lupdate, lint, messages, optional, parse_args


def update(path, sources):
    original = path.read_bytes()
    parser = ET.XMLParser(target=ET.TreeBuilder(insert_comments=True))
    root = ET.fromstring(original, parser)
    contexts = {c.findtext("name"): c for c in root.findall("context")}
    catalog = dict(messages(root))

    # Qt 相对位置可能省略文件名。先展开，避免清理行号后丢失旧条目的来源。
    previous = None
    for message in root.iter("message"):
        filename = previous
        for index, loc in enumerate(message.findall("location")):
            filename = loc.get("filename", filename)
            if not filename:
                raise ValueError(f"{path.name} 中的 location 缺少来源文件")
            if index == 0:
                previous = filename
            loc.set("filename", filename)
            loc.attrib.pop("line", None)

    added = 0
    for key, template in sources.items():
        context, source, _ = key
        message = catalog.get(key)
        if message is None:
            if optional(context, source):
                continue
            if context not in contexts:
                node = ET.SubElement(root, "context")
                ET.SubElement(node, "name").text = context
                contexts[context] = node
            message = deepcopy(template)
            contexts[context].append(message)
            added += 1

        # 同一文件多处引用只保留一次，避免代码移动改变条目顺序。
        filenames = {Path(os.path.relpath(ROOT / loc.get("filename"), path.parent)).as_posix()
                     for loc in template.findall("location")}
        for loc in message.findall("location"):
            message.remove(loc)
        for index, filename in enumerate(sorted(filenames)):
            message.insert(index, ET.Element("location", filename=filename))

    root[:] = sorted(root, key=lambda node: node.findtext("name", ""))
    ET.indent(root, space="    ")
    text = '<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>\n'
    text += ET.tostring(root, encoding="unicode", short_empty_elements=False) + "\n"
    if b"\r\n" in original:
        text = text.replace("\n", "\r\n")
    data = text.encode("utf-8")
    if data != original:
        path.write_bytes(data)
        print(f"{path.name} 已更新，新增 {added} 条")
    return catalog.keys() - sources.keys()


def main():
    args, files = parse_args(__doc__, update=True)
    sources = extract(find_lupdate(args.lupdate))
    unused = set()
    for path in files.values():
        unused.update(update(path, sources))
    if unused:
        print(f"保留 {len(unused)} 个疑似废弃条目，可用 lint_translations.py --all --unused 核实")
    return lint(sources, files)


if __name__ == "__main__":
    if os.name == "nt":
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stderr.reconfigure(encoding="utf-8")
    try:
        sys.exit(main())
    except (OSError, ValueError, ET.ParseError) as error:
        print(f"更新失败：{error}", file=sys.stderr)
        sys.exit(2)
