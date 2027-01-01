"""Deterministic GraphML and a compact, offline SVG of verified paths."""
from collections import Counter
from xml.etree import ElementTree as ET


def graphml(data):
    xml = ET.Element("graphml", xmlns="http://graphml.graphdrawing.org/xmlns")
    fields = {"node": ("id", "name", "kind", "role", "path", "line", "end", "lines"),
              "edge": ("kind", "path", "line", "column")}
    for scope, keys in fields.items():
        for key in keys:
            typ = "int" if key in ("line", "end", "lines", "column") else "string"
            name = {"id": "uid", "name": "label"}.get(key, key)
            ET.SubElement(xml, "key", {"id": scope[0] + key, "for": scope,
                                       "attr.name": name, "attr.type": typ})
    graph = ET.SubElement(xml, "graph", id="firmware", edgedefault="directed")
    ids = {n["id"]: f"n{i}" for i, n in enumerate(data["nodes"])}
    for scope in fields:
        for i, row in enumerate(data[scope + "s"]):
            if scope == "node":
                item = ET.SubElement(graph, scope, id=ids[row["id"]])
            else:
                item = ET.SubElement(graph, scope, id=f"e{i}", source=ids[row["source"]],
                                     target=ids[row["target"]])
            for key in fields[scope]:
                if key in row:
                    ET.SubElement(item, "data", key=scope[0] + key).text = str(row[key])
    ET.indent(xml)
    return '<?xml version="1.0" encoding="UTF-8"?>\n' + ET.tostring(xml, encoding="unicode") + "\n"


# Only draw routes for which each adjacent pair has a matching graph edge.
ROUTES = [
    ("系统启动", "APP_FEATURE_INIT ColdChainReg ColdChainEntry app_monitor_task"),
    ("温度采样", "monitor_sample sht3x_read i2c_read I2cTransfer"),
    ("网络订阅", "iot_mqtt_start mqtt_task mqtt_connect_once MqttApiSubscribe"),
    ("云端调参", "mqtt_connect_once property_set_callback handle_property_set app_monitor_set_temp_max"),
    ("语音播报", "voice_drv_init voice_task play_clip_blocking AudioPlayerStart"),
]
PALETTE = {"calls": "#126b76", "registers": "#955311", "starts_thread": "#6851ad"}
LABEL = {"calls": "调用", "registers": "注册", "starts_thread": "线程"}


def overview(data):
    nodes = {n["id"]: n for n in data["nodes"]}
    hops = {}
    for link in data["edges"]:
        if link["kind"] in PALETTE:
            key = nodes[link["source"]]["name"], nodes[link["target"]]["name"]
            hops.setdefault(key, link)
    svg = ET.Element("svg", xmlns="http://www.w3.org/2000/svg", width="1440", height="814",
                     viewBox="0 0 1440 814", role="img")
    ET.SubElement(svg, "title").text = "冷链监测仪固件 · 关键调用与注册路径"

    def element(tag, **props):
        return ET.SubElement(svg, tag, {k.replace("_", "-"): str(v) for k, v in props.items()})

    def text(x, y, value, size=16, color="#153246", bold=False, middle=False, mono=False):
        family = ("Consolas, DejaVu Sans Mono, monospace" if mono else
                  "Segoe UI, Microsoft YaHei, Noto Sans CJK SC, sans-serif")
        element("text", x=x, y=y, fill=color, font_size=size, font_family=family,
                font_weight=600 if bold else 400, text_anchor="middle" if middle else "start").text = value

    element("rect", width=1440, height=814, fill="#f1f6f8")
    element("rect", width=1440, height=142, fill="#112e40")
    element("rect", width=7, height=142, fill="#37ccb3")
    text(42, 43, "OPENHARMONY   /   LITEOS-M     •     NLEF407", 16, "#69dfcd", True)
    text(40, 100, "冷链监测仪固件   /   关键代码路径", 34, "#ffffff", True)
    counts = Counter(n["kind"] for n in nodes.values() if n.get("role") == "production")
    stats = [(counts["file"], "生产源文件"), (counts["function"], "生产函数"),
             (sum(e["kind"] == "calls" and nodes[e["source"]].get("role") == "production"
                  for e in data["edges"]), "直接调用点")]
    for i, (count, label) in enumerate(stats):
        x = 942 + 176 * i
        text(x, 74, str(count), 35, "#ffffff", True, True, True)
        text(x, 106, label, 16, "#b4cfd9", middle=True)
    text(40, 187, "节点下方标明定义或声明位置，箭头上方标明调用或注册位置。", 17, "#455f70")
    for i, (kind, color) in enumerate(PALETTE.items()):
        x = 958 + 155 * i
        element("circle", cx=x, cy=181, r=6, fill=color)
        text(x + 15, 187, {"calls": "直接调用", "registers": "入口或回调",
                           "starts_thread": "线程启动"}[kind], 16, color, True)
    for row, (title, names) in enumerate(ROUTES):
        y = 213 + row * 105
        element("rect", x=26, y=y, width=1388, height=93, rx=12, fill="white")
        text(48, y + 32, f"0{row+1}", 15, "#117378", True, mono=True)
        text(47, y + 63, title, 19, bold=True)
        element("path", d=f"M150 {y+18}v57", stroke="#d0dee5")
        keys = names.split()
        links = [hops.get(pair) for pair in zip(keys, keys[1:])]
        if not all(links) or any(a["target"] != b["source"] for a, b in zip(links, links[1:])):
            text(185, y + 54, "源码路径已改变，请在完整图谱中检查该链。", 18, "#955311")
            continue
        route = [nodes[links[0]["source"]]] + [nodes[hop["target"]] for hop in links]
        for i, item in enumerate(route):
            x = 280 + 331 * i
            label = item["name"]
            size = min(16, 351 // len(label))
            text(x, y + 43, label, size, "#153246", True, True, True)
            ref = item["path"].split("/")[-1] + "  L" + str(item["line"])
            text(x, y + 68, ref, 14, "#567084", middle=True, mono=True)
            if i == 3:
                continue
            link = links[i]
            color = PALETTE[link["kind"]]
            x += 165
            text(x, y + 32, LABEL[link["kind"]] + "  L" + str(link["line"]),
                 14, color, True, True)
            element("path", d=f"M{x-40} {y+48}h78m-8 -7l8 7l-8 7",
                    stroke=color, stroke_width=2, fill="none")
    text(40, 778, "静态分析  /  使用接口桩与示例配置。线程与回调的执行时序需在设备上确认。", 16, "#455f70")
    text(1030, 778, "firmware.json   +   firmware.graphml", 16, "#126b76", True, mono=True)
    ET.indent(svg)
    return ET.tostring(svg, encoding="unicode") + "\n"
