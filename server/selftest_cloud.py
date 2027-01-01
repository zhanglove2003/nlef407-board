r"""阿里云接入自检脚本（使用真实 cloud/aliyun_env.json，不打印任何密钥明文）。

用法：
    .\venv\Scripts\python.exe selftest_cloud.py            # OpenAPI 实调 + AMQP 鉴权拼装打印
    .\venv\Scripts\python.exe selftest_cloud.py --openapi-only
    .\venv\Scripts\python.exe selftest_cloud.py --amqp-only

检查点：
  1) 用真实凭据调用 SetDeviceProperty 向设备下发 {"cmd_buzzer": 0}：
     期望返回业务错误（如 iot.device.NotOnline / 设备未激活），
     若出现 SignatureDoesNotMatch / InvalidAccessKeyId / Forbidden 等则说明签名或实例参数有误。
  2) 按当前 env 打印 AMQP 连接参数拼装结果（host/port/vhost/username/password 长度），
     其中 AccessKeyId 脱敏、password 只打印长度，供人工核对新版公共实例规范。
  3) 另用独立实现重算 password 签名并与 build_auth() 结果比对，确保签名串为 authId=<AK>&timestamp=<ms>。
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import hmac
import json
import sys

import aliyun_iot

# 命中这些错误码说明是「认证/签名/实例参数」问题，而非设备离线类业务错误
AUTH_ERROR_CODES = {
    "SignatureDoesNotMatch",
    "InvalidAccessKeyId.NotFound",
    "InvalidAccessKeyId",
    "InvalidAccessKeyId.Inactive",
    "Forbidden",
    "Forbidden.RAM",
    "InvalidAuthId",
    "InvalidInstanceId",
    "InvalidConsumerGroupId",
    "Unauthorized",
}


def mask(value: str, keep: int = 4) -> str:
    v = str(value or "")
    if not v:
        return "<空>"
    if len(v) <= keep:
        return v[:1] + "***"
    return v[:keep] + "***"


def section(title: str) -> None:
    print("\n" + "=" * 12 + " " + title + " " + "=" * 12)


def check_amqp(cfg: dict) -> None:
    section("AMQP 连接参数（新版公共实例规范）")
    ready = aliyun_iot.amqp_configured(cfg)
    print("配置来源            :", cfg.get("_source") or "<无>", "| 文件存在:", cfg.get("_file_exists"))
    print("amqp_configured     :", ready)
    print("qpid-proton 可用    :", aliyun_iot.PROTON_AVAILABLE,
          ("| " + aliyun_iot.PROTON_IMPORT_ERROR) if not aliyun_iot.PROTON_AVAILABLE else "")

    # 用固定时间戳组装，便于与阿里云文档逐段比对
    fixed_ts = "1798420827317"
    consumer = aliyun_iot.AliyunAmqpConsumer(cfg, lambda p, t: None)
    auth = consumer.build_auth(timestamp=fixed_ts)

    ak_id = str(cfg.get("accessKeyId") or "")
    ak_secret = str(cfg.get("accessKeySecret") or "")
    masked_user = auth["username"].replace(ak_id, mask(ak_id, 6)) if ak_id else auth["username"]

    print("host                :", auth["host"])
    print("port                :", auth["port"], "(TLS, SNI=host, 证书校验=%s)" % consumer.tls_verify)
    print("virtual_host        :", auth["remoteHost"], "  (<uid>.<clientId>)")
    print("username (已脱敏)   :", masked_user)
    print("password            : <隐藏> 长度=%d 字符 (base64 of 20 字节 HMAC-SHA1)" % len(auth["password"]))
    print("receiver address    :", consumer._receive_address())
    print("clientId            :", auth["clientId"])
    print("iotInstanceId 已拼入 :", "iotInstanceId=" in auth["username"])

    # 独立复算 password
    sign_content = f"authId={ak_id}&timestamp={fixed_ts}"
    expected = base64.b64encode(
        hmac.new(ak_secret.encode("utf-8"), sign_content.encode("utf-8"), hashlib.sha1).digest()
    ).decode("ascii")
    same = expected == auth["password"]
    print("签名串模板          : authId=<AccessKeyId>&timestamp=<毫秒>  (timestamp=%s)" % fixed_ts)
    print("password 独立复算一致:", same)


def check_openapi(cfg: dict, timeout: float = 15.0) -> bool:
    section("OpenAPI SetDeviceProperty 实调（Items={\"cmd_buzzer\":0}）")
    if not aliyun_iot.openapi_configured(cfg):
        print("配置不完整，无法调用（需要 accessKeyId/accessKeySecret/productKey/deviceName）")
        return False
    region = cfg.get("regionId") or "cn-shanghai"
    print("endpoint 候选       :", " , ".join(aliyun_iot.openapi_endpoints(region)))
    print("Version/Action      : 2018-01-20 / SetDeviceProperty")
    print("ProductKey/Device   : %s / %s" % (mask(cfg.get("productKey", ""), 4), cfg.get("deviceName", "")))
    print("IotInstanceId       : %s" % (cfg.get("iotInstanceId") or "<空，不传>"))
    print("Items               : %s" % json.dumps({"cmd_buzzer": 0}, ensure_ascii=False))

    res = aliyun_iot.set_device_property(cfg, {"cmd_buzzer": 0}, timeout=timeout)
    cloud = res.get("cloud")
    print("实际使用 endpoint   :", res.get("endpoint"))
    print("ok                  :", res.get("ok"))
    print("error               :", res.get("error"))
    print("cloud 返回体        :", json.dumps(cloud, ensure_ascii=False) if cloud is not None else None)

    ok_business = False
    if isinstance(cloud, dict):
        code = str(cloud.get("Code") or "")
        if res.get("ok") is True:
            print("结论                : 下发成功（设备在线并已接收）")
            ok_business = True
        elif code and code not in AUTH_ERROR_CODES:
            print("结论                : 返回业务错误 %s（非签名/凭据错误）→ 签名与实例参数正确" % code)
            ok_business = True
        else:
            print("结论                : 命中认证类错误 %s → 需检查签名或实例参数" % (code or res.get("error")))
    else:
        print("结论                : 未拿到结构化响应（网络/解析异常），无法判定")
    return ok_business


def main() -> int:
    parser = argparse.ArgumentParser(description="阿里云接入自检（不输出密钥明文）")
    parser.add_argument("--openapi-only", action="store_true")
    parser.add_argument("--amqp-only", action="store_true")
    parser.add_argument("--timeout", type=float, default=15.0)
    args = parser.parse_args()

    cfg = aliyun_iot.load_config()
    print("阿里云配置自检  env 路径:", aliyun_iot.resolve_env_path())
    fields = ("productKey", "deviceName", "deviceSecret", "regionId", "accessKeyId", "accessKeySecret",
              "iotInstanceId", "uid", "amqpHost", "amqpPort", "consumerGroupId", "clientId", "queueName")
    print("字段填充情况        :", {k: ("set" if str(cfg.get(k) or "").strip() else "empty") for k in fields})

    if not args.openapi_only:
        check_amqp(cfg)
    if not args.amqp_only:
        check_openapi(cfg, timeout=args.timeout)
    return 0


if __name__ == "__main__":
    sys.exit(main())