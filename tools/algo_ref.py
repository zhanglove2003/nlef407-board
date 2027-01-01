#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tools/algo_ref.py — 冷链监测仪算法 Python 参考实现（与 firmware/algo/algo_core.c 逐行对应）

用法：
  python tools/algo_ref.py                 # 打印数值用例表到 stdout
  python tools/algo_ref.py --out FILE      # 写入 firmware/host_test/expected_cases.md
  python tools/algo_ref.py --auth          # 仅打印鉴权用例（占位三元组，非真实密钥）

注意：修改 firmware/algo/algo_core.c 的公式时必须同步修改本文件，
并重新生成 expected_cases.md，再用 gcc 编译 firmware/host_test/test_algo.c 验证一致。
"""
import argparse
import hashlib
import hmac
import math
import sys

FILTER_N = 5
IMPACT_HIGH_G = 2.2
IMPACT_LOW_G = 0.3
TILT_CONFIRM_COUNT = 3

ALARM_NONE, ALARM_TEMP, ALARM_HUMI, ALARM_TILT, ALARM_IMPACT = 0, 1, 2, 3, 4


class MovAvg:
    """N=5 环形滑动平均，与 C 版 algo_movavg_push 完全一致：
    写入 -> idx=(idx+1)%N -> count=min(count+1,N) -> 按 buf[0..count-1] 顺序求和 / count"""

    def __init__(self, n=FILTER_N):
        self.n = n
        self.buf = [0.0] * n
        self.count = 0
        self.idx = 0

    def push(self, x):
        self.buf[self.idx] = x
        self.idx = (self.idx + 1) % self.n
        if self.count < self.n:
            self.count += 1
        s = 0.0
        for i in range(self.count):
            s += self.buf[i]
        return s / float(self.count)


def accel_metrics(ax, ay, az):
    accel_g = math.sqrt(ax * ax + ay * ay + az * az)
    pitch = math.atan2(ax, math.sqrt(ay * ay + az * az)) * 180.0 / math.pi
    roll = math.atan2(ay, math.sqrt(ax * ax + az * az)) * 180.0 / math.pi
    tilt = max(abs(pitch), abs(roll))
    return {
        "ax": ax, "ay": ay, "az": az,
        "accel_g": accel_g, "pitch": pitch, "roll": roll, "tilt_angle": tilt,
    }


def is_impact(accel_g, high_g=IMPACT_HIGH_G, low_g=IMPACT_LOW_G):
    return 1 if (accel_g > high_g or accel_g < low_g) else 0


class TiltCounter:
    def __init__(self):
        self.over_count = 0

    def update(self, tilt_angle, tilt_max, confirm_count=TILT_CONFIRM_COUNT):
        if tilt_angle > tilt_max:
            self.over_count += 1
        else:
            self.over_count = 0
        return 1 if self.over_count >= confirm_count else 0


def classify_alarm(temp_filtered, humidity, tilt_confirmed, accel_g,
                   temp_min=2.0, temp_max=30.0, humi_min=0.0, humi_max=100.0,
                   high_g=IMPACT_HIGH_G, low_g=IMPACT_LOW_G):
    if accel_g > high_g or accel_g < low_g:
        return ALARM_IMPACT
    if tilt_confirmed:
        return ALARM_TILT
    if temp_filtered < temp_min or temp_filtered > temp_max:
        return ALARM_TEMP
    if humidity < humi_min or humidity > humi_max:
        return ALARM_HUMI
    return ALARM_NONE


def aliyun_auth(pk, dn, ds, ts="2524608000000", region="cn-shanghai"):
    """阿里云 IoT MQTT 鉴权参数（与 firmware/algo/aliyun_auth.c 完全一致）"""
    client_id = "%s|securemode=3,signmethod=hmacsha256,timestamp=%s|" % (dn, ts)
    username = "%s&%s" % (dn, pk)
    content = "clientId%sdeviceName%sproductKey%stimestamp%s" % (dn, dn, pk, ts)
    password = hmac.new(ds.encode("utf-8"), content.encode("utf-8"), hashlib.sha256).hexdigest()
    host = "%s.iot-as-mqtt.%s.aliyuncs.com" % (pk, region)
    return {
        "client_id": client_id, "username": username, "password": password,
        "host": host, "content": content,
    }


# ---------------------------------------------------------------------------
# 用例定义（C 版 test_algo.c 使用同一组输入）
# ---------------------------------------------------------------------------
MOVAVG_INPUTS = [25.0, 26.5, 24.8, 30.2, 22.0, 25.0, 24.0, 40.0, 24.5, 24.5]

ACCEL_CASES = [
    ("水平静止", 0.0, 0.0, 1.0),
    ("绕Y前倾30°", 0.5, 0.0, 0.8660254),
    ("绕X侧倾-30°", 0.0, -0.5, 0.8660254),
    ("三轴合成", 0.3, 0.4, 0.8),
    ("向上撞击2.6g", 0.0, 0.0, 2.6),
    ("失重0.2g", 0.0, 0.0, 0.2),
    ("边界2.2g", 0.0, 0.0, 2.2),
    ("45°倾斜", 0.70710678, 0.0, 0.70710678),
]

TILT_SEQ = [20.0, 40.0, 40.0, 36.0, 35.0, 40.0, 40.0, 40.0, 10.0]
TILT_MAX = 35.0

ALARM_CASES = [
    # (名称, temp_f, humi, tilt_confirmed, accel_g, temp_min, temp_max, humi_min, humi_max, 期望)
    ("正常25C", 25.0, 50.0, 0, 1.0, 2.0, 30.0, 20.0, 90.0, ALARM_NONE),
    ("温度下限边界2.0", 2.0, 50.0, 0, 1.0, 2.0, 30.0, 20.0, 90.0, ALARM_NONE),
    ("温度上限边界30.0", 30.0, 50.0, 0, 1.0, 2.0, 30.0, 20.0, 90.0, ALARM_NONE),
    ("温度过低1.9", 1.9, 50.0, 0, 1.0, 2.0, 30.0, 20.0, 90.0, ALARM_TEMP),
    ("温度过高30.1", 30.1, 50.0, 0, 1.0, 2.0, 30.0, 20.0, 90.0, ALARM_TEMP),
    ("湿度过低19.9", 25.0, 19.9, 0, 1.0, 2.0, 30.0, 20.0, 90.0, ALARM_HUMI),
    ("撞击>2.2g", 25.0, 50.0, 0, 2.3, 2.0, 30.0, 20.0, 90.0, ALARM_IMPACT),
    ("失重<0.3g", 25.0, 50.0, 0, 0.25, 2.0, 30.0, 20.0, 90.0, ALARM_IMPACT),
    ("倾倒确认", 25.0, 50.0, 1, 1.0, 2.0, 30.0, 20.0, 90.0, ALARM_TILT),
    ("温度+倾倒(倾倒优先)", 35.0, 50.0, 1, 1.0, 2.0, 30.0, 20.0, 90.0, ALARM_TILT),
    ("温度+湿度(温度优先)", 35.0, 10.0, 0, 1.0, 2.0, 30.0, 20.0, 90.0, ALARM_TEMP),
    ("撞击+倾倒(撞击优先)", 35.0, 10.0, 1, 2.5, 2.0, 30.0, 20.0, 90.0, ALARM_IMPACT),
]

# 占位三元组（仅用于算法自检，不是真实设备凭据）
AUTH_PK = "a1TESTKEY000"
AUTH_DN = "coldchain_test01"
AUTH_DS = "dummy_device_secret_for_host_test_only"
AUTH_TS = "2524608000000"
AUTH_REGION = "cn-shanghai"


def render_markdown():
    out = []
    w = out.append
    w("# 算法数值用例表（Python 参考实现自动生成）\n")
    w("> 由 `python tools/algo_ref.py --out firmware/host_test/expected_cases.md` 生成；")
    w("> 与 `firmware/algo/algo_core.c`、`firmware/algo/aliyun_auth.c` 使用同一组输入与同一套公式。")
    w("> 主机侧 C 自检程序 `firmware/host_test/test_algo.c` 以 1e-6 误差逐项比对下表数值。\n")

    w("## 1. N=5 滑动平均滤波（输入温度序列，单位 ℃）\n")
    w("| 步 | 输入 raw | 窗口样本数 | 输出 filtered |")
    w("|---:|---:|---:|---:|")
    ma = MovAvg()
    for i, x in enumerate(MOVAVG_INPUTS, 1):
        y = ma.push(x)
        w("| %d | %.2f | %d | %.6f |" % (i, x, ma.count, y))
    w("")

    w("## 2. 三轴加速度 → 合加速度 / pitch / roll / tilt_angle（单位 g、°）\n")
    w("| 用例 | ax | ay | az | accel_g | pitch | roll | tilt_angle | 撞击(>2.2或<0.3) |")
    w("|---|---:|---:|---:|---:|---:|---:|---:|---:|")
    for name, ax, ay, az in ACCEL_CASES:
        m = accel_metrics(ax, ay, az)
        w("| %s | %.4f | %.4f | %.4f | %.6f | %.4f | %.4f | %.4f | %d |" % (
            name, ax, ay, az, m["accel_g"], m["pitch"], m["roll"], m["tilt_angle"],
            is_impact(m["accel_g"])))
    w("")

    w("## 3. 倾斜连续越界判定（tilt_max=35.0°，连续 3 次确认）\n")
    w("| 序号 | tilt_angle | 连续越界计数 | 确认倾倒 |")
    w("|---:|---:|---:|---:|")
    tc = TiltCounter()
    for i, a in enumerate(TILT_SEQ, 1):
        c = tc.update(a, TILT_MAX, TILT_CONFIRM_COUNT)
        w("| %d | %.1f | %d | %d |" % (i, a, tc.over_count, c))
    w("")

    w("## 4. 告警类型判定（优先级：撞击4 > 倾倒3 > 温度1 > 湿度2 > 无0）\n")
    w("| 用例 | temp_filtered | humidity | tilt_confirmed | accel_g | alarm_type |")
    w("|---|---:|---:|---:|---:|---:|")
    for name, tf, hu, tilc, ag, tmin, tmax, hmin, hmax, exp in ALARM_CASES:
        got = classify_alarm(tf, hu, tilc, ag, tmin, tmax, hmin, hmax)
        assert got == exp, (name, got, exp)
        w("| %s | %.2f | %.1f | %d | %.2f | %d |" % (name, tf, hu, tilc, ag, got))
    w("")

    w("## 5. 阿里云 MQTT 鉴权自检（占位三元组，非真实密钥）\n")
    a = aliyun_auth(AUTH_PK, AUTH_DN, AUTH_DS, AUTH_TS, AUTH_REGION)
    w("- SHA256(\"abc\") = `%s`" % hashlib.sha256(b"abc").hexdigest())
    w("- HMAC-SHA256(key=\"Jefe\", msg=\"what do ya want for nothing?\") = `%s`" %
      hmac.new(b"Jefe", b"what do ya want for nothing?", hashlib.sha256).hexdigest())
    w("- 占位三元组：pk=`%s` dn=`%s` ts=`%s` region=`%s`" % (AUTH_PK, AUTH_DN, AUTH_TS, AUTH_REGION))
    w("- 签名原文 content = `%s`" % a["content"])
    w("- clientId = `%s`" % a["client_id"])
    w("- username = `%s`" % a["username"])
    w("- password(HMAC-SHA256) = `%s`" % a["password"])
    w("- mqttHost = `%s`" % a["host"])
    w("")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=None, help="写入 markdown 文件路径")
    ap.add_argument("--auth", action="store_true", help="仅打印鉴权用例")
    args = ap.parse_args()

    if args.auth:
        a = aliyun_auth(AUTH_PK, AUTH_DN, AUTH_DS, AUTH_TS, AUTH_REGION)
        for k in ("client_id", "username", "password", "host"):
            print("%s=%s" % (k, a[k]))
        return 0

    md = render_markdown()
    if args.out:
        with open(args.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(md + "\n")
        print("written:", args.out)
    else:
        sys.stdout.write(md + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())