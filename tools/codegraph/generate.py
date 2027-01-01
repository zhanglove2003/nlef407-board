#!/usr/bin/env python3
"""Index the nlef407 application using the repository's host headers and libclang."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re
import shutil
import tempfile

import clang_index as cx
from render import graphml, overview

ROOT = Path(__file__).resolve().parents[2]
BUILD = "firmware/BUILD.gn"
PRIVATE = "device_triples.h"
CONFIG = {"firmware/include/app_config.h", "firmware/device_triples.example.h"}
# CXCursorKind values in clang-c/Index.h
FUNCTION, TYPE_REF, REF, CALL = 8, 43, 101, 103
MACRO, EXPAND, INCLUDE = 501, 502, 503
TYPES = {2: "struct", 3: "union", 5: "enum", 20: "typedef"}
API_GROUP = {
    "i2c_if.h": "HDF I2C", "gpio_if.h": "HDF GPIO", "pwm_if.h": "HDF PWM",
    "oled.h": "OLED", "audio.h": "WM8978 / I2S", "cmsis_os2.h": "CMSIS-RTOS2",
    "e_shell_list.h": "e_shell", "mqtt_api.h": "MQTT", "hdf_log.h": "HDF log",
    "iot_mqtt.c": "Wi-Fi",
}


def gn_list(text, key):
    """Read this board's literal GN lists. Never execute GN expressions."""
    matches = re.findall(r"(?m)^\s*" + key + r"\s*=\s*\[([^\]]*)\]", text)
    if not matches or (key == "sources" and len(matches) != 1):
        raise ValueError(f"Expected a literal GN {key} list")
    body = matches[0]
    entries = re.findall(r'"([a-zA-Z0-9_./-]+)"', body)
    if (not entries or re.sub(r'"[a-zA-Z0-9_./-]+"|[,\s]', "", body)
            or any(Path(v).is_absolute() or ".." in Path(v).parts for v in entries)
            or re.search(r"(?m)^\s*" + key + r"\s*[+-]=", text)):
        raise ValueError(f"Unsupported GN expression in {key}")
    return entries


def role(path):
    if path == BUILD:
        return "build"
    if path in CONFIG:
        return "config"
    if "/host_test/" in path:
        return "test"
    if "/stubs/" in path:
        return "stub"
    if path.endswith("/voice_prompts.h"):
        return "generated"
    return "production" if path.endswith(".c") else "header"


class Graph:
    def __init__(self, base):
        self.base = base
        self.nodes = {}
        self.edges = set()
        self.lines = {}
        self.ranges = defaultdict(list)

    def node(self, uid, kind, name, **attrs):
        self.nodes[uid] = dict(id=uid, kind=kind, name=name, **attrs)
        return uid

    def link(self, src, kind, dst, path="", line=0, col=0):
        self.edges.add((src, kind, dst, path, line, col))

    def files(self, root):
        # Keep private headers outside the compiler's search paths, even when
        # invoked on a machine with a provisioned device.
        for src in sorted(root.rglob("*")):
            if src.name == PRIVATE or (src.suffix not in (".c", ".h") and src.name != "BUILD.gn"):
                continue
            if not src.is_file() or src.is_symlink():
                continue
            path = "firmware/" + src.relative_to(root).as_posix()
            to = self.base / path
            to.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, to)
            self.lines[path] = to.read_text(encoding="utf-8-sig").splitlines()
            self.node("file:" + path, "file", src.name, path=path, role=role(path),
                      lines=len(self.lines[path]))
            child = "file:" + path
            for parent in Path(path).parents:
                if parent == Path("."):
                    break
                folder = self.node("dir:" + parent.as_posix(), "directory", parent.name,
                                   path=parent.as_posix())
                self.link(folder, "contains", child)
                child = folder

        gn = re.sub(r"(?m)#.*$", "", "\n".join(self.lines[BUILD]))
        sources = gn_list(gn, "sources")
        for file in sources:
            path = "firmware/" + file
            if path not in self.lines or role(path) != "production":
                raise ValueError(f"Missing or invalid GN source {path}")
            line = gn[:gn.index('"' + file + '"')].count("\n") + 1
            self.link("file:" + BUILD, "builds", "file:" + path, BUILD, line)
        for path in self.lines:
            if role(path) == "production" and path[9:] not in sources:
                self.nodes["file:" + path]["role"] = "unbuilt"
            if not path.endswith(".c"):
                continue
            for line, text in enumerate(self.lines[path], 1):
                if re.match(r'^\s*#\s*include\s*"device_triples\.h"', text):
                    target = self.node("private:" + PRIVATE, "private_header", PRIVATE)
                    self.link("file:" + path, "optional_include", target, path, line)

        fw = self.base / "firmware"
        flags = ["-std=c99", "-DSTM32F407xx", "-D__LITEOS_M__",
                 "-Werror=implicit-function-declaration", "-I" + str(fw / "stubs")]
        flags += ["-I" + str(fw / inc) for inc in gn_list(gn, "include_dirs")]
        tests = sorted((fw / "host_test").rglob("*.c"))
        for unit in [fw / src for src in sources] + tests:
            cx.walk(unit, flags, self.collect)
        self.config_aliases()

    def config_aliases(self):
        # A simple '#define A B' emits no separate expansion of B in
        # libclang's preprocessing record. Resolve active config aliases only.
        configs = {node["name"]: uid for uid, node in self.nodes.items()
                   if node["kind"] == "config"}
        for uid, node in self.nodes.items():
            if node["kind"] != "macro":
                continue
            path, line = node["path"], node["line"]
            source = self.lines[path][line - 1]
            alias = re.fullmatch(r"\s*#\s*define\s+\w+\s+(\w+)\s*(?://.*|/\*.*\*/)?", source)
            if alias and alias[1] in configs:
                self.link(uid, "aliases", configs[alias[1]], path, line, alias.start(1) + 1)

    def local(self, file):
        if file and file.is_relative_to(self.base):
            path = file.relative_to(self.base).as_posix()
            if path in self.lines:
                return path
        return None

    def function_id(self, cursor):
        if cx.linkage(cursor) == 2:  # CXLinkage_Internal
            path = self.local(cursor.site[0])
            if path:
                return "fn:" + path + ":" + cursor.name
        return "fn:" + cursor.name

    def type_id(self, cursor):
        path = self.local(cursor.site[0])
        if path and cursor.name and cursor.kind in TYPES:
            return f"type:{path}:{TYPES[cursor.kind]}:{cursor.name}"

    def declaration(self, cursor, path, line):
        name = cursor.name
        src = "file:" + path
        if cursor.kind in TYPES:
            uid = self.type_id(cursor)
            if uid and (cursor.kind == 20 or cx.definition(cursor)):
                self.node(uid, "type", name, path=path, line=line, role=TYPES[cursor.kind])
                self.link(src, "defines", uid, path, line)
        elif cursor.kind == FUNCTION:
            uid = self.function_id(cursor)
            if role(path) == "stub" or not cx.definition(cursor):
                if name == "hdf_stub_log":
                    return
                if uid not in self.nodes:
                    group = API_GROUP.get(Path(path).name, "external")
                    self.node(uid, "interface", name, path=path, line=line, role=group)
                    self.link(uid, "belongs_to", self.node("api:" + group, "subsystem", group),
                              path, line)
                self.link(src, "declares", uid, path, line)
            elif name.startswith("__init_") and "APP_FEATURE_INIT" in self.lines[path][line - 1]:
                self.node(uid, "entry", "APP_FEATURE_INIT", path=path, line=line)
                self.link(src, "defines", uid, path, line)
            else:
                self.node(uid, "function", name, path=path, line=line, end=cursor.last_line,
                          role=role(path))
                self.ranges[path].append((line, cursor.last_line, uid))
                self.link(src, "defines", uid, path, line)
        elif cursor.kind == MACRO and not re.search(r"_H_?$", name):
            kind = "config" if path in CONFIG else "macro"
            uid = self.node("macro:" + path + ":" + name, kind, name, path=path, line=line)
            self.link(src, "defines", uid, path, line)

    def collect(self, cursors):
        local = []
        for cur in cursors:
            file, line, col = cur.site
            path = self.local(file)
            if not path:
                continue
            local.append((cur, path, line, col))
            self.declaration(cur, path, line)
        for cur, path, line, col in local:
            src = "file:" + path
            if cur.kind == INCLUDE:
                dest = self.local(cx.file_path(cx.included(cur)))
                target = ("file:" + dest if dest else
                          self.node("header:" + cur.name, "system_header", cur.name))
                self.link(src, "includes", target, path, line)
            elif cur.kind == EXPAND:
                origin = self.local(cx.referenced(cur).site[0])
                uid = f"macro:{origin}:{cur.name}"
                if uid in self.nodes:
                    owner = next((fn for start, end, fn in self.ranges[path]
                                  if start <= line <= end), src)
                    kind = "uses_config" if origin in CONFIG else "uses_macro"
                    self.link(owner, kind, uid, path, line, col)
            elif cur.kind == FUNCTION and cur.name != "hdf_stub_log":
                self.body(cur, self.function_id(cur), path)
            elif cur.kind in TYPES or cur.kind == 9:  # global VarDecl
                if role(path) == "generated" and cur.kind == 9:
                    continue  # skip the large audio byte initializers
                self.body(cur, self.type_id(cur) or src, path)

    def body(self, cur, owner, path, call=""):
        for child in cur.children():
            if child.kind in (REF, TYPE_REF, CALL):
                target = cx.referenced(child)
                _, line, col = child.site
                if child.kind == TYPE_REF:
                    uid = self.type_id(target)
                    if uid and uid != owner:
                        self.link(owner, "uses_type", uid, path, line, col)
                elif child.kind == CALL:
                    if target.kind != FUNCTION:
                        self.link(owner, "indirect", self.node("unknown", "unresolved", "indirect"),
                                  path, line, col)
                    elif target.name != "hdf_stub_log":
                        uid = self.function_id(target)
                        if uid not in self.nodes:
                            # Clang can attribute an implicit builtin declaration
                            # to the first use of a libc macro in the main file.
                            if target.name.startswith("__builtin_"):
                                self.node(uid, "external", target.name, role="compiler builtin")
                            elif not self.local(target.site[0]):
                                self.node(uid, "external", target.name, role="C runtime")
                        edge = "registers" if self.nodes[owner]["kind"] == "entry" else "calls"
                        self.link(owner, edge, uid, path, line, col)
                elif target.kind == FUNCTION:
                    # A function address is not a direct call. Only label the
                    # scheduling and callback patterns used by these board APIs.
                    if call == "osThreadNew" and target.name != call:
                        self.link(owner, "starts_thread", self.function_id(target), path, line, col)
                    elif re.search(r"\.(entryTask|exitTask|cb|disconnect_cb)\s*=\s*&?\s*"
                                   + re.escape(target.name) + r"\b", self.lines[path][line - 1]):
                        self.link(owner, "registers", self.function_id(target), path, line, col)
            self.body(child, owner, path, child.name if child.kind == CALL else call)

    def export(self):
        # A prototype can precede its definition in another translation unit.
        edges = []
        for src, kind, dst, path, line, col in sorted(self.edges):
            if src not in self.nodes or dst not in self.nodes:
                raise ValueError(f"Unresolved endpoint {src} -> {dst}")
            if kind == "belongs_to" and self.nodes[src]["kind"] != "interface":
                continue
            edge = dict(source=src, kind=kind, target=dst)
            if path:
                edge.update(path=path, line=line)
            if col:
                edge["column"] = col
            edges.append(edge)
        used = {e["target"] for e in edges}
        nodes = [n for uid, n in sorted(self.nodes.items())
                 if n["kind"] != "subsystem" or uid in used]
        return dict(schema=1, profile="nlef407-c99-host-stubs-example", nodes=nodes, edges=edges)


def build():
    with tempfile.TemporaryDirectory(prefix="firmware-index-") as temp:
        graph = Graph(Path(temp))
        graph.files(ROOT / "firmware")
        return graph.export()


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--out", type=Path, default=ROOT / "docs/codegraph")
    cli.add_argument("--check", action="store_true", help="compare existing files without writing")
    args = cli.parse_args()
    data = build()
    files = {"firmware.json": json.dumps(data, ensure_ascii=False, indent=2) + "\n",
             "firmware.graphml": graphml(data), "overview.svg": overview(data)}
    if not args.check:
        args.out.mkdir(parents=True, exist_ok=True)
    stale = []
    for name, text in files.items():
        file = args.out / name
        content = text.encode("utf-8")
        if args.check:
            if not file.is_file() or file.read_bytes() != content:
                stale.append(name)
        else:
            file.write_bytes(content)
    for key in ("nodes", "edges"):
        print(key, len(data[key]), dict(sorted(Counter(x["kind"] for x in data[key]).items())))
    if stale:
        raise SystemExit("Missing or stale: " + ", ".join(stale))
    print("Verified" if args.check else "Generated", ", ".join(files))


if __name__ == "__main__":
    main()
