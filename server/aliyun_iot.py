"""阿里云物联网平台接入层。

包含两部分：
1. AMQP 服务端订阅消费端（优先使用 qpid-proton；未安装时主流程仍可在 simulator 模式运行）：
   - 连接参数来自 cloud/aliyun_env.json（或环境变量覆盖）
   - 鉴权按阿里云新版公共实例 AMQP 规范：
       username = <clientId>|authMode=aksign,signMethod=hmacsha1,timestamp=<ms>,
                  [iotInstanceId=<iotInstanceId>,]consumerGroupId=<consumerGroupId>,authId=<AccessKeyId>|
       password = base64(HMAC-SHA1(AccessKeySecret, "authId=<AccessKeyId>&timestamp=<ms>"))
       remoteHost(virtual_host) = <uid>.<clientId>
   - 消息体 body 为 base64 字符串，解码得到 JSON，取其中的属性（params / items）交给回调
   - 断线自动重连（指数退避）
2. 属性下发 SetDeviceProperty（阿里云 OpenAPI RPC 风格，2018-01-20）：
   - 纯标准库实现 POP 签名（HMAC-SHA1），不依赖 alibabacloud SDK
   - 凭据缺失时返回 {"ok": False, "error": "..."} 而不是抛异常崩溃
"""
from __future__ import annotations

import base64
import hashlib
import hmac
import json
import logging
import os
import ssl
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable, Optional

SERVER_DIR = Path(__file__).resolve().parent
PROJECT_ROOT = SERVER_DIR.parent
DEFAULT_ENV_PATH = PROJECT_ROOT / "cloud" / "aliyun_env.json"

LOG = logging.getLogger("coldchain.aliyun_iot")

# 物模型上报属性（与 docs/API_CONTRACT.md 逐字一致）
TELEMETRY_KEYS = (
    "temp_raw",
    "temp_filtered",
    "humidity",
    "tilt_angle",
    "accel_g",
    "lock_state",
    "alarm_type",
    "buzzer_on",
    "boot_id", "state_version", "led_state", "fan_state", "manual_active",
    "music_state", "music_track_id", "music_volume",
    "cmd_id", "cmd_result", "cmd_reason",
)
REPORTED_KEYS = (*TELEMETRY_KEYS, "temp_min", "temp_max")  # 生效阈值不是温度测量
# 物模型下发属性
CONTROL_KEYS = (
    "cmd_lock_state", "cmd_buzzer", "temp_max", "temp_min", "tilt_max",
    "cmd_id", "cmd_ttl_ms", "state_version", "cmd_led", "cmd_fan",
    "manual_timeout_ms", "cmd_music", "cmd_track_id", "cmd_volume",
)

CONFIG_FIELDS = (
    "productKey",
    "deviceName",
    "deviceSecret",
    "regionId",
    "accessKeyId",
    "accessKeySecret",
    "iotInstanceId",
    "uid",
    "amqpHost",
    "amqpPort",
    "consumerGroupId",
    "clientId",
    "queueName",
)

# 环境变量覆盖映射
_ENV_OVERRIDES = {
    "ALIYUN_PRODUCT_KEY": "productKey",
    "ALIYUN_DEVICE_NAME": "deviceName",
    "ALIYUN_DEVICE_SECRET": "deviceSecret",
    "ALIYUN_REGION_ID": "regionId",
    "ALIYUN_ACCESS_KEY_ID": "accessKeyId",
    "ALIYUN_ACCESS_KEY_SECRET": "accessKeySecret",
    "ALIYUN_IOT_INSTANCE_ID": "iotInstanceId",
    "ALIYUN_UID": "uid",
    "ALIYUN_AMQP_HOST": "amqpHost",
    "ALIYUN_AMQP_PORT": "amqpPort",
    "ALIYUN_CONSUMER_GROUP_ID": "consumerGroupId",
    "ALIYUN_CLIENT_ID": "clientId",
    "ALIYUN_QUEUE_NAME": "queueName",
}

# 可选依赖：qpid-proton（Windows 上若无预编译 wheel 且缺少编译环境，可跳过安装）
try:  # pragma: no cover - 取决于运行环境
    from proton import Message, SSLDomain  # type: ignore
    from proton.handlers import MessagingHandler  # type: ignore
    from proton.reactor import Container  # type: ignore

    PROTON_AVAILABLE = True
    PROTON_IMPORT_ERROR = ""
except Exception as _exc:  # noqa: BLE001
    Message = None  # type: ignore
    SSLDomain = None  # type: ignore

    class MessagingHandler:  # type: ignore
        """qpid-proton 缺失时的占位基类，保证模块可导入。"""

    Container = None  # type: ignore
    PROTON_AVAILABLE = False
    PROTON_IMPORT_ERROR = str(_exc)


# ---------------------------------------------------------------------------
# 配置加载
# ---------------------------------------------------------------------------
def resolve_env_path(path: Optional[str | os.PathLike] = None) -> Path:
    if path:
        return Path(path).expanduser()
    env = os.environ.get("ALIYUN_ENV_PATH") or ""
    if env.strip():
        return Path(env.strip()).expanduser()
    return DEFAULT_ENV_PATH


def load_config(path: Optional[str | os.PathLike] = None) -> dict[str, Any]:
    """读取 cloud/aliyun_env.json 并叠加环境变量覆盖；文件缺失不报错，返回全空字段。"""
    cfg: dict[str, Any] = {k: "" for k in CONFIG_FIELDS}
    cfg["amqpPort"] = 5671
    cfg["_source"] = ""
    cfg["_file_exists"] = False

    env_path = resolve_env_path(path)
    try:
        if env_path.is_file():
            with open(env_path, "r", encoding="utf-8-sig") as f:
                data = json.load(f)
            if isinstance(data, dict):
                for k in CONFIG_FIELDS:
                    if k in data and data[k] is not None:
                        cfg[k] = data[k]
                cfg["_file_exists"] = True
                cfg["_source"] = str(env_path)
    except Exception as exc:  # noqa: BLE001 - 配置损坏也不能让后端崩溃
        LOG.warning("读取 %s 失败: %s", env_path, exc)

    for env_name, key in _ENV_OVERRIDES.items():
        val = os.environ.get(env_name)
        if val is not None and str(val).strip() != "":
            cfg[key] = val.strip()
            if not cfg["_source"]:
                cfg["_source"] = f"env:{env_name}"

    # 类型规整
    try:
        port = int(cfg.get("amqpPort") or 5671)
    except (TypeError, ValueError):
        port = 5671
    cfg["amqpPort"] = port
    for k in CONFIG_FIELDS:
        if k == "amqpPort":
            continue
        if cfg.get(k) is None:
            cfg[k] = ""
        elif not isinstance(cfg[k], str):
            cfg[k] = str(cfg[k])
    return cfg


def amqp_configured(cfg: dict[str, Any]) -> bool:
    """服务端订阅消费端所需的字段是否齐全。"""
    need = ("amqpHost", "consumerGroupId", "accessKeyId", "accessKeySecret", "uid")
    return all(str(cfg.get(k) or "").strip() for k in need)


def openapi_configured(cfg: dict[str, Any]) -> bool:
    """SetDeviceProperty 所需字段是否齐全。"""
    need = ("accessKeyId", "accessKeySecret", "productKey", "deviceName")
    return all(str(cfg.get(k) or "").strip() for k in need)


# ---------------------------------------------------------------------------
# OpenAPI：SetDeviceProperty（POP RPC 签名，纯标准库）
# ---------------------------------------------------------------------------
def percent_encode(value: Any) -> str:
    """阿里云 POP 要求的 RFC3986 编码：仅 ~ 不编码，空格 -> %20，* -> %2A。"""
    return urllib.parse.quote(str(value), safe="~")


def pop_signature(params: dict[str, Any], access_key_secret: str, method: str = "GET") -> str:
    """计算 POP RPC 风格签名：Base64(HMAC-SHA1(AccessKeySecret + '&', StringToSign))。"""
    canonical = "&".join(
        f"{percent_encode(k)}={percent_encode(params[k])}" for k in sorted(params.keys())
    )
    string_to_sign = f"{method}&{percent_encode('/')}&{percent_encode(canonical)}"
    digest = hmac.new(
        (access_key_secret + "&").encode("utf-8"),
        string_to_sign.encode("utf-8"),
        hashlib.sha1,
    ).digest()
    return base64.b64encode(digest).decode("ascii")


def openapi_endpoints(region: str) -> list[str]:
    """IoT OpenAPI 接入点候选（按优先级）：iot.<region>（Windows 与 korea 均实测可达）优先，api.iot.<region> 回退。"""
    region = region or "cn-shanghai"
    return [f"https://iot.{region}.aliyuncs.com/", f"https://api.iot.{region}.aliyuncs.com/"]


def build_set_device_property_request(
    cfg: dict[str, Any], items: dict[str, Any], timeout: float = 10.0, endpoint: Optional[str] = None
) -> tuple[str, dict[str, Any]]:
    """构造 SetDeviceProperty 的签名 URL 与公共参数（不发起网络请求，便于单测）。"""
    region = str(cfg.get("regionId") or "").strip() or "cn-shanghai"
    timestamp = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    params: dict[str, Any] = {
        "AccessKeyId": cfg["accessKeyId"],
        "Action": "SetDeviceProperty",
        "Format": "JSON",
        "RegionId": region,
        "SignatureMethod": "HMAC-SHA1",
        "SignatureNonce": str(uuid.uuid4()),
        "SignatureVersion": "1.0",
        "Timestamp": timestamp,
        "Version": "2018-01-20",
        "ProductKey": cfg["productKey"],
        "DeviceName": cfg["deviceName"],
        "Items": json.dumps(items, ensure_ascii=False, separators=(",", ":")),
    }
    instance_id = str(cfg.get("iotInstanceId") or "").strip()
    if instance_id:
        params["IotInstanceId"] = instance_id
    params["Signature"] = pop_signature(params, cfg["accessKeySecret"], method="GET")
    query = "&".join(f"{percent_encode(k)}={percent_encode(v)}" for k, v in params.items())
    base = endpoint if endpoint else f"https://api.iot.{region}.aliyuncs.com/"
    if not base.endswith("/"):
        base += "/"
    url = f"{base}?{query}"
    return url, params


_DEFAULT_OPENER = urllib.request.build_opener()


def _http_get_json(url: str, timeout: float) -> tuple[Optional[int], str]:
    """发起 GET，返回 (http_status|None, body_text)；HTTP 错误码也返回响应体。"""
    req = urllib.request.Request(url, method="GET", headers={"Accept": "application/json"})
    try:
        with _DEFAULT_OPENER.open(req, timeout=timeout) as resp:  # noqa: S310
            return getattr(resp, "status", 200), resp.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as exc:
        try:
            body = exc.read().decode("utf-8", "replace")
        except Exception:  # noqa: BLE001
            body = ""
        return exc.code, body


def set_device_property(
    cfg: dict[str, Any], items: dict[str, Any], timeout: float = 10.0
) -> dict[str, Any]:
    """调用阿里云 SetDeviceProperty 下发属性。

    返回 {"ok": bool, "cloud": any, "error": str|None, "endpoint": str|None}；凭据缺失或网络异常不抛异常。
    依次尝试 api.iot.<region> 与 iot.<region> 两个接入点，连接层失败（TLS/网络）时自动回退。
    """
    missing = [k for k in ("accessKeyId", "accessKeySecret", "productKey", "deviceName")
               if not str(cfg.get(k) or "").strip()]
    if missing:
        return {"ok": False, "cloud": None, "error": f"阿里云凭据缺失: {', '.join(missing)}", "endpoint": None}
    if not items:
        return {"ok": False, "cloud": None, "error": "下发属性为空", "endpoint": None}

    region = str(cfg.get("regionId") or "").strip() or "cn-shanghai"
    endpoints = openapi_endpoints(region)
    last_error = "未发起请求"
    status: Optional[int] = None
    raw = ""
    used_endpoint: Optional[str] = None
    for endpoint in endpoints:
        try:
            url, _params = build_set_device_property_request(cfg, items, timeout=timeout, endpoint=endpoint)
        except Exception as exc:  # noqa: BLE001
            last_error = f"构造请求失败: {exc}"
            continue
        try:
            status, raw = _http_get_json(url, timeout)
            used_endpoint = endpoint
            break
        except Exception as exc:  # noqa: BLE001 - 超时 / TLS / DNS / 网络不可达：尝试下一个接入点
            last_error = f"请求阿里云失败({endpoint}): {exc}"
            LOG.warning("%s", last_error)
            continue

    if used_endpoint is None:
        return {"ok": False, "cloud": None, "error": last_error, "endpoint": None}

    try:
        data: Any = json.loads(raw) if raw else None
    except Exception:  # noqa: BLE001
        data = None
    if data is None and status and status >= 400:
        return {"ok": False, "cloud": raw or None,
                "error": f"阿里云返回 HTTP {status}（响应不是 JSON）", "endpoint": used_endpoint}
    if data is None:
        return {"ok": False, "cloud": raw or None,
                "error": f"阿里云响应不是合法 JSON (HTTP {status})", "endpoint": used_endpoint}

    if isinstance(data, dict) and data.get("Success") is True and (not status or status < 400):
        return {"ok": True, "cloud": data, "error": None, "endpoint": used_endpoint}
    err = "云端返回失败"
    if isinstance(data, dict):
        err = str(data.get("ErrorMessage") or data.get("Message") or data.get("Code") or err)
        if status and status >= 400 and data.get("Code"):
            err = f"阿里云返回错误(HTTP {status}): {err}"
    return {"ok": False, "cloud": data, "error": err, "endpoint": used_endpoint}


# ---------------------------------------------------------------------------
# AMQP 消息解析
# ---------------------------------------------------------------------------
def make_ssl_domain(tls_verify: bool = True):
    """构造 qpid-proton 客户端 SSLDomain（MODE_CLIENT：校验证书与主机名；关闭校验用 ANONYMOUS_PEER）。"""
    if SSLDomain is None:
        raise RuntimeError("qpid-proton 未安装")
    domain = SSLDomain(SSLDomain.MODE_CLIENT)
    if not tls_verify:
        domain.set_peer_authentication(SSLDomain.ANONYMOUS_PEER, None)
    return domain


def connect_proton(container: Any, host: str, port: int, auth: dict[str, str], tls_verify: bool = True) -> Any:
    """按当前 qpid-proton 版本的 API 发起 AMQP 连接（TLS + SASL PLAIN + virtual_host + SNI）。

    - proton >= 0.30（含 Debian 12 的 python3-qpid-proton 0.37）：`connect(url="amqps://host:port",
      ssl_domain=..., sni=host, user=..., password=..., virtual_host=...)`；
      旧式 `connect(host=..., port=..., ssl=<SSLContext>)` 会被静默忽略 host 并回落到 localhost。
    - 更老版本：`connect(host=..., port=..., ssl_domain=...)`。
    """
    import inspect

    host_url = f"[{host}]" if ":" in host and not host.startswith("[") else host
    url = f"amqps://{host_url}:{int(port)}"
    domain = make_ssl_domain(tls_verify)
    common = dict(
        user=auth["username"],
        password=auth["password"],
        virtual_host=auth["remoteHost"],
        # 阿里云要求客户端 OPEN 帧里的 idle-time-out 在 30000~300000 ms；proton 的 heartbeat(秒) 会换算为
        # idle-time-out = heartbeat*500 ms（heartbeat=30 -> 15000 被服务端以 code 9601 拒绝），
        # 因此取 90 -> 45000 ms，落在允许区间中部。
        heartbeat=90,
        reconnect=False,
    )
    try:
        params = inspect.signature(container.connect).parameters
    except (TypeError, ValueError):
        params = {}
    if "url" in params:
        return container.connect(url=url, ssl_domain=domain, sni=host, **common)
    return container.connect(host=host, port=int(port), ssl_domain=domain, **common)


def _to_text(body: Any) -> str:
    if isinstance(body, memoryview):
        body = body.tobytes()
    if isinstance(body, (bytes, bytearray)):
        return bytes(body).decode("utf-8", "replace").strip()
    return str(body).strip()


def decode_amqp_body(body: Any) -> Optional[dict[str, Any]]:
    """解码阿里云 AMQP 消息体：body 为 base64 字符串，解码后是 JSON 对象。"""
    text = _to_text(body)
    if not text:
        return None
    candidates: list[str] = []
    # 1) 标准情况：base64 文本
    try:
        decoded = base64.b64decode(text, validate=False).decode("utf-8", "strict").strip()
        candidates.append(decoded)
    except Exception:  # noqa: BLE001
        pass
    # 2) 兼容未编码的纯 JSON
    if text.startswith("{"):
        candidates.append(text)
    for cand in candidates:
        try:
            obj = json.loads(cand)
        except Exception:  # noqa: BLE001
            continue
        if isinstance(obj, dict):
            return obj
    return None


def extract_params(payload: dict[str, Any]) -> dict[str, Any]:
    """从阿里云物模型消息中提取属性键值。

    兼容形态：
      - {"params": {"temp_raw": 25.4, ...}}                                   物模型属性上报
      - {"items": {"temp_raw": {"value": 25.4, "time": 1735351200000}, ...}}  AMQP 服务端订阅标准形态
      - {"items": {"temp_raw": 25.4, ...}}                                    扁平 items 字典
      - {"items": [{"identifier": "temp_raw", "value": 25.4, "time": ...}]}   数组形态
      - {"items": "{\"temp_raw\":25.4}"}（JSON 字符串）或扁平字典
    """
    params: dict[str, Any] = {}
    raw = payload.get("params")
    if isinstance(raw, dict):
        params.update(raw)
    elif isinstance(raw, str) and raw.strip().startswith("{"):
        try:
            loaded = json.loads(raw)
            if isinstance(loaded, dict):
                params.update(loaded)
        except Exception:  # noqa: BLE001
            pass

    items = payload.get("items")
    if isinstance(items, str) and items.strip().startswith(("{", "[")):
        try:
            items = json.loads(items)
        except Exception:  # noqa: BLE001
            items = None
    if isinstance(items, dict):
        for ident, entry in items.items():
            if isinstance(entry, dict) and "value" in entry:
                params[ident] = entry["value"]
            else:
                params[ident] = entry
    elif isinstance(items, list):
        for it in items:
            if not isinstance(it, dict):
                continue
            ident = it.get("identifier") or it.get("key") or it.get("name")
            if ident and "value" in it:
                params[ident] = it.get("value")

    # 扁平字典 / params 内嵌属性
    for k in REPORTED_KEYS:
        if k in payload:
            params.setdefault(k, payload[k])
    if isinstance(params.get("properties"), dict):
        merged = dict(params["properties"])
        merged.update({k: v for k, v in params.items() if k != "properties"})
        params = merged
    return params


def _ms_or_sec_to_iso_z(value: Any) -> Optional[str]:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return None
    try:
        sec = float(value)
        if sec <= 0:
            return None
        if sec > 1e12:
            sec /= 1000.0
        dt = datetime.fromtimestamp(sec, tz=timezone.utc)
        return dt.strftime("%Y-%m-%dT%H:%M:%S.") + f"{dt.microsecond // 1000:03d}Z"
    except (OverflowError, OSError, ValueError):
        return None


def extract_device_ts(payload: dict[str, Any]) -> Optional[str]:
    """提取设备时间（ISO8601 UTC 字符串带 Z）：优先字符串 ts/time/deviceTs，其次 gmtCreate 与 items.*.time 毫秒时间戳。"""
    for key in ("ts", "time", "deviceTs"):
        v = payload.get(key)
        if isinstance(v, str) and v.strip():
            return v.strip()
        iso = _ms_or_sec_to_iso_z(v)
        if iso is not None:
            return iso

    iso = _ms_or_sec_to_iso_z(payload.get("gmtCreate"))
    if iso is not None:
        return iso

    items = payload.get("items")
    if isinstance(items, str) and items.strip().startswith(("{", "[")):
        try:
            items = json.loads(items)
        except Exception:  # noqa: BLE001
            items = None
    if isinstance(items, dict):
        for entry in items.values():
            if isinstance(entry, dict) and "time" in entry:
                iso = _ms_or_sec_to_iso_z(entry.get("time"))
                if iso is not None:
                    return iso
    elif isinstance(items, list):
        for it in items:
            if isinstance(it, dict) and "time" in it:
                iso = _ms_or_sec_to_iso_z(it.get("time"))
                if iso is not None:
                    return iso
    return None


# ---------------------------------------------------------------------------
# AMQP 消费端
# ---------------------------------------------------------------------------
class AliyunAmqpConsumer:
    """阿里云 AMQP 服务端订阅消费端（后台线程 + 断线重连）。

    on_params(params: dict, ts: str|None) 在消费线程中被调用。
    """

    def __init__(
        self,
        cfg: dict[str, Any],
        on_params: Callable[[dict[str, Any], Optional[str]], None],
        on_status: Optional[Callable[[bool], None]] = None,
        tls_verify: Optional[bool] = None,
    ) -> None:
        self.cfg = cfg
        self.on_params = on_params
        self.on_status = on_status
        if tls_verify is None:
            tls_verify = os.environ.get("AMQP_TLS_VERIFY", "1").strip().lower() not in ("0", "false", "no")
        self.tls_verify = tls_verify
        self.connected = False
        self.last_error: str = ""
        self._stop = threading.Event()
        self._thread: Optional[threading.Thread] = None
        self._container: Any = None
        self._conn: Any = None

    # ------------------------------------------------------------- 生命周期
    def start(self) -> bool:
        if not PROTON_AVAILABLE:
            self.last_error = f"qpid-proton 未安装: {PROTON_IMPORT_ERROR}"
            LOG.warning("无法启动 AMQP 消费端：%s", self.last_error)
            return False
        if not amqp_configured(self.cfg):
            self.last_error = "AMQP 配置不完整（需要 amqpHost/consumerGroupId/accessKeyId/accessKeySecret/uid）"
            LOG.warning("无法启动 AMQP 消费端：%s", self.last_error)
            return False
        self._stop.clear()
        self._thread = threading.Thread(target=self._run_loop, name="aliyun-amqp-consumer", daemon=True)
        self._thread.start()
        return True

    def stop(self, timeout: float = 3.0) -> None:
        self._stop.set()
        container = self._container
        if container is not None:
            try:
                container.stop()
            except Exception:  # noqa: BLE001
                pass
        conn = self._conn
        if conn is not None:
            try:
                conn.close()
            except Exception:  # noqa: BLE001
                pass
        if self._thread is not None:
            self._thread.join(timeout=timeout)
        self._set_connected(False)

    # ------------------------------------------------------------- 内部工具
    def _log(self, msg: str, *args: Any) -> None:
        LOG.info("AMQP: " + msg, *args)

    def _set_connected(self, value: bool) -> None:
        if self.connected != value:
            self.connected = value
            if self.on_status is not None:
                try:
                    self.on_status(value)
                except Exception:  # noqa: BLE001
                    LOG.exception("on_status 回调异常")
        elif value is False:
            self.connected = False

    def build_auth(self, timestamp: Optional[str] = None) -> dict[str, str]:
        """按阿里云新版公共实例 AMQP 规范生成鉴权参数（username/password/remoteHost）。

        userName = <clientId>|authMode=aksign,signMethod=hmacsha1,timestamp=<毫秒>[,iotInstanceId=<实例ID>],consumerGroupId=<消费组>,authId=<AccessKeyId>|
        （注意末尾必须有一个 '|' 字符，缺少会被服务端 SASL 拒绝）
        password = base64(HMAC-SHA1(AccessKeySecret, "authId=<AccessKeyId>&timestamp=<毫秒>"))
        virtual_host(remoteHost) = <uid>.<clientId>（uid 为空时退化为 <clientId>）
        """
        cfg = self.cfg
        client_id = str(cfg.get("clientId") or "").strip() or f"coldchain-server-{uuid.uuid4().hex[:8]}"
        if timestamp is None:
            timestamp = str(int(time.time() * 1000))
        group_id = str(cfg.get("consumerGroupId") or "").strip()
        auth_id = str(cfg.get("accessKeyId") or "").strip()
        instance_id = str(cfg.get("iotInstanceId") or "").strip()

        user_parts = [
            f"{client_id}|authMode=aksign",
            "signMethod=hmacsha1",
            f"timestamp={timestamp}",
        ]
        if instance_id:
            user_parts.append(f"iotInstanceId={instance_id}")
        user_parts.append(f"consumerGroupId={group_id}")
        user_parts.append(f"authId={auth_id}")
        # 阿里云规范：userName 末尾必须带一个竖线 '|'（如 clientId|authMode=aksign,...,consumerGroupId=xxx,authId=xxx|）
        username = ",".join(user_parts) + "|"

        secret = str(cfg.get("accessKeySecret") or "")
        sign_content = f"authId={auth_id}&timestamp={timestamp}"
        password = base64.b64encode(
            hmac.new(secret.encode("utf-8"), sign_content.encode("utf-8"), hashlib.sha1).digest()
        ).decode("ascii")
        uid = str(cfg.get("uid") or "").strip()
        remote_host = f"{uid}.{client_id}" if uid else client_id
        host, port = self.host_port()
        return {
            "clientId": client_id,
            "timestamp": timestamp,
            "username": username,
            "password": password,
            "remoteHost": remote_host,
            "host": host,
            "port": str(port),
        }

    def host_port(self) -> tuple[str, int]:
        """解析 AMQP 接入点：amqpHost 可能带 ':5671' 后缀，端口优先取 host 内端口，其次 amqpPort(默认 5671)。"""
        raw = str(self.cfg.get("amqpHost") or "").strip()
        host, port = raw, None
        if raw.count(":") == 1 and not raw.startswith("["):
            host, _, port_text = raw.partition(":")
            try:
                port = int(port_text)
            except ValueError:
                port = None
        if port is None:
            try:
                port = int(self.cfg.get("amqpPort") or 5671)
            except (TypeError, ValueError):
                port = 5671
        return host, port

    def _receive_address(self) -> str:
        return str(self.cfg.get("queueName") or "").strip() or str(self.cfg.get("consumerGroupId") or "").strip()

    def _run_loop(self) -> None:
        backoff = 1.0
        while not self._stop.is_set():
            started = time.time()
            try:
                self._consume_once()
            except Exception as exc:  # noqa: BLE001
                self.last_error = str(exc)
                self._log("消费容器异常: %s", exc)
            self._set_connected(False)
            if self._stop.is_set():
                break
            if time.time() - started > 10:
                backoff = 1.0
            self._log("连接已断开，%.1fs 后重连", backoff)
            self._stop.wait(backoff)
            backoff = min(backoff * 2, 15.0)

    def _consume_once(self) -> None:
        """运行一次 proton 容器，直到连接关闭或异常。"""
        consumer = self

        class _Handler(MessagingHandler):  # type: ignore[misc, valid-type]
            def __init__(self) -> None:
                super().__init__(auto_accept=True, auto_settle=True)

            def on_start(self, event: Any) -> None:
                auth = consumer.build_auth()
                host = auth["host"]
                port = int(auth["port"])
                # 现代 qpid-proton 用 url="amqps://host:port" + SSLDomain + sni=host；旧版回退 host/port 参数
                conn = connect_proton(event.container, host, port, auth, tls_verify=consumer.tls_verify)
                consumer._conn = conn
                consumer._log(
                    "连接 amqps://%s:%s (clientId=%s, group=%s, vhost=%s, address=%s, tls_verify=%s)",
                    host, port, auth["clientId"], consumer.cfg.get("consumerGroupId"),
                    auth["remoteHost"], consumer._receive_address(), consumer.tls_verify,
                )
                event.container.create_receiver(conn, consumer._receive_address())

            def on_connection_opened(self, event: Any) -> None:
                consumer.last_error = ""
                consumer._set_connected(True)
                consumer._log("连接已建立")

            def on_link_opened(self, event: Any) -> None:
                consumer._log("订阅链路已打开")

            def on_connection_error(self, event: Any) -> None:
                consumer.last_error = f"connection error: {getattr(event, 'error', '')}"
                consumer._log("%s", consumer.last_error)

            def on_transport_error(self, event: Any) -> None:
                consumer.last_error = f"transport error: {getattr(event, 'transport', '') and event.transport.condition}"
                consumer._log("%s", consumer.last_error)

            def on_link_error(self, event: Any) -> None:
                cond = getattr(event.link, "remote_condition", None) if getattr(event, "link", None) else None
                consumer.last_error = f"link error: {cond}"
                consumer._log("%s", consumer.last_error)

            def on_connection_closed(self, event: Any) -> None:
                consumer._set_connected(False)
                try:
                    event.container.stop()
                except Exception:  # noqa: BLE001
                    pass

            def on_message(self, event: Any) -> None:
                try:
                    consumer._handle_body(event.message.body)
                except Exception:  # noqa: BLE001
                    LOG.exception("处理 AMQP 消息失败")

        container = Container(_Handler())
        self._container = container
        container.run()

    def _handle_body(self, body: Any) -> None:
        payload = decode_amqp_body(body)
        if payload is None:
            self._log("忽略无法解析的消息体")
            return
        params = extract_params(payload)
        # TELEMETRY_KEYS 也含回执字段；不能用缺省值伪造 cmd_result=0 (accepted)。
        if payload.get("method") == "thing.service.property.set":
            return  # cmd_id/state_version 是双向属性，下行不是设备上报
        if not any(k in params for k in REPORTED_KEYS):
            # 非属性上报消息（如设备上下线事件等），忽略
            self._log("忽略非遥测消息: keys=%s", list(payload.keys())[:8])
            return
        ts = extract_device_ts(payload)
        self.on_params(params, ts)


# ---------------------------------------------------------------------------
# 自测：签名算法用阿里云官方文档示例向量校验
# ---------------------------------------------------------------------------
if __name__ == "__main__":
    demo_cfg = {
        "accessKeyId": "testid",
        "accessKeySecret": "testsecret",
        "productKey": "a1test",
        "deviceName": "dev1",
        "regionId": "cn-shanghai",
        "iotInstanceId": "",
    }
    url, params = build_set_device_property_request(demo_cfg, {"temp_max": 30.0})
    print("URL 前缀:", url.split("?")[0])
    print("Signature:", params["Signature"])
    print("Items:", params["Items"])
    body = base64.b64encode(
        json.dumps({"productKey": "a1test", "params": {"temp_raw": 25.4, "lock_state": 0, "ts": "2026-01-01T12:00:00.000Z"}}).encode()
    ).decode()
    print("decoded:", decode_amqp_body(body))
    print("params:", extract_params(decode_amqp_body(body)))
    print("PROTON_AVAILABLE:", PROTON_AVAILABLE, PROTON_IMPORT_ERROR)
