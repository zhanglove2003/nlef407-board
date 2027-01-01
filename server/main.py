"""冷链监测仪后端（FastAPI）。

接口契约见 docs/API_CONTRACT.md：
  GET  /api/health
  GET  /api/history?limit=50
  GET  /api/alarms?limit=100
  POST /api/control
  GET  /api/commands[/{cmd_id}]
  GET  /api/music/tracks, /api/music/stream/{track_id}
  WS   /ws/realtime
  GET  /, /console      -> web/index.html（相对路径 ../web，可用 WEB_DIR 覆盖）

启动：
  python main.py                      # 默认 127.0.0.1:8000；无云凭据自动回退 simulator
  python main.py --simulator          # 强制本地仿真
  python main.py --simulator --port 8010
  uvicorn main:app --host 0.0.0.0 --port 8000
"""
from __future__ import annotations

import argparse
import asyncio
import hmac
import logging
import math
import os
import re
import secrets
import sys
import time
import uuid
from contextlib import asynccontextmanager
from itertools import chain
from pathlib import Path
from typing import Any, Optional

SERVER_DIR = Path(__file__).resolve().parent
if str(SERVER_DIR) not in sys.path:
    sys.path.insert(0, str(SERVER_DIR))

from fastapi import APIRouter, FastAPI, Query, Request, WebSocket, WebSocketDisconnect  # noqa: E402
from fastapi.exceptions import RequestValidationError  # noqa: E402
from fastapi.responses import FileResponse, JSONResponse, Response, StreamingResponse  # noqa: E402
from fastapi.routing import APIRoute  # noqa: E402
from fastapi.staticfiles import StaticFiles  # noqa: E402
from pydantic import BaseModel, ConfigDict, Field, field_validator, model_validator  # noqa: E402

import aliyun_iot  # noqa: E402
import db as db_mod  # noqa: E402
from pipeline import DISPATCH_FAILED, Broadcaster, Pipeline  # noqa: E402
from simulator import Simulator  # noqa: E402

try:
    import audio_stream
except ImportError:
    audio_stream = None


def _env_bool(name: str, default: bool = False) -> bool:
    val = os.environ.get(name)
    if val is None:
        return default
    return val.strip().lower() in ("1", "true", "yes", "on")


def _parse_cli() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="冷链监测仪后端服务 (FastAPI)")
    parser.add_argument("--simulator", action="store_true", help="启用本地仿真设备（等效 SIMULATOR=1）")
    parser.add_argument("--host", default=None, help="监听地址，默认 127.0.0.1 或环境变量 HOST")
    parser.add_argument("--port", type=int, default=None, help="监听端口，默认 8000 或环境变量 PORT")
    args, _unknown = parser.parse_known_args()
    return args


_CLI = _parse_cli()
if _CLI.simulator:
    os.environ["SIMULATOR"] = "1"

ROOT_DIR = SERVER_DIR.parent
WEB_DIR = Path(os.environ.get("WEB_DIR") or (ROOT_DIR / "web")).resolve()

logging.basicConfig(
    level=os.environ.get("LOG_LEVEL", "INFO").upper(),
    format="%(asctime)s %(levelname)s [%(name)s] %(message)s",
)
LOG = logging.getLogger("coldchain.main")


def _env_int(name: str, default: int, minimum: int = 1, maximum: int = 2**31 - 1) -> int:
    try:
        value = int(os.environ.get(name, default))
        if minimum <= value <= maximum:
            return value
    except ValueError:
        pass
    LOG.warning("%s 配置无效，使用默认值", name)
    return default


# ---------------------------------------------------------------------------
# 配置与运行状态
# ---------------------------------------------------------------------------
CONSOLE_TOKEN = os.environ.get("CONSOLE_TOKEN", "")
CONSOLE_BASE_URL = os.environ.get("CONSOLE_BASE_URL", "").rstrip("/")
MEDIA_DIR = Path(os.environ.get("MEDIA_DIR") or SERVER_DIR / "media").resolve()
COMMAND_TTL_MS = _env_int("COMMAND_TTL_MS", 10000, 1000, 60000)
MANUAL_TIMEOUT_MS = _env_int("MANUAL_TIMEOUT_MS", 60000, 1, 600000)
RATE_LIMIT_MAX = _env_int("RATE_LIMIT_MAX", 60)
RATE_LIMIT_WINDOW_S = _env_int("RATE_LIMIT_WINDOW_S", 10)
if not CONSOLE_TOKEN:
    LOG.warning("未配置 CONSOLE_TOKEN：仅允许本机访问控制与取流")
if audio_stream is None:
    LOG.warning("audio_stream 不可用，曲目清单与已知曲目取流将返回 503")

CONFIG: dict[str, Any] = aliyun_iot.load_config()
FORCE_SIMULATOR = _env_bool("SIMULATOR", False) or bool(_CLI.simulator)
try:
    SIM_INTERVAL = float(os.environ.get("SIM_INTERVAL") or os.environ.get("SIMULATOR_INTERVAL") or 0.5)
except ValueError:
    SIM_INTERVAL = 0.5

_amqp_ready = aliyun_iot.amqp_configured(CONFIG)
_proton_ok = aliyun_iot.PROTON_AVAILABLE
USE_SIMULATOR = FORCE_SIMULATOR or not (_amqp_ready and _proton_ok)

if FORCE_SIMULATOR:
    LOG.info("SIMULATOR=1：使用本地仿真设备")
elif not _amqp_ready:
    LOG.warning("阿里云 AMQP 配置缺失或不完整（cloud/aliyun_env.json / 环境变量），自动回退到 simulator 模式")
elif not _proton_ok:
    LOG.warning("qpid-proton 未安装（%s），无法消费阿里云 AMQP，自动回退到 simulator 模式",
                aliyun_iot.PROTON_IMPORT_ERROR)
else:
    LOG.info("阿里云 AMQP 消费端已配置：host=%s port=%s group=%s",
             CONFIG.get("amqpHost"), CONFIG.get("amqpPort"), CONFIG.get("consumerGroupId"))

DATABASE = db_mod.Database()
BROADCASTER = Broadcaster()
PIPELINE = Pipeline(DATABASE, BROADCASTER)
PIPELINE.restore()

RUNTIME: dict[str, Any] = {
    "simulator": USE_SIMULATOR,
    "sim": None,
    "consumer": None,
    "amqp_connected": False,
}


def _on_cloud_params(params: dict[str, Any], ts: Optional[str]) -> None:
    """AMQP 消费线程回调：设备属性 -> 入库 + 报警判定 + 广播。"""
    try:
        row, alarms = PIPELINE.ingest(params, ts)
        LOG.debug("云端遥测入库 id=%s lock=%s alarm=%s", row["id"], row["lock_state"], row["alarm_type"])
    except Exception:  # noqa: BLE001
        LOG.exception("处理云端遥测失败: %s", params)


def _on_amqp_status(connected: bool) -> None:
    RUNTIME["amqp_connected"] = bool(connected)
    LOG.info("AMQP 连接状态: %s", "已连接" if connected else "已断开")


def _track_ids() -> list[str]:
    if audio_stream is not None:
        return [track["id"] for track in audio_stream.list_tracks(MEDIA_DIR)]
    # 缺少编码模块时只判定存在性，不用请求路径拼文件名或读取媒体内容。
    return sorted({
        path.stem for pattern in ("*.wav", "*.json") for path in MEDIA_DIR.glob(pattern)
        if not path.is_symlink() and path.is_file() and re.fullmatch(r"[A-Za-z0-9_.-]{1,32}", path.stem)
    })


def _start_simulator() -> None:
    sim = Simulator(PIPELINE, interval=SIM_INTERVAL, manual_timeout_ms=MANUAL_TIMEOUT_MS,
                    track_ids=_track_ids(), stream_available=audio_stream is not None)
    RUNTIME["sim"] = sim
    RUNTIME["simulator"] = True
    sim.start()


@asynccontextmanager
async def lifespan(_app: FastAPI):
    loop = asyncio.get_running_loop()
    BROADCASTER.bind_loop(loop)
    if USE_SIMULATOR:
        _start_simulator()
    else:
        consumer = aliyun_iot.AliyunAmqpConsumer(CONFIG, on_params=_on_cloud_params, on_status=_on_amqp_status)
        RUNTIME["consumer"] = consumer
        if not consumer.start():
            LOG.warning("AMQP 消费端启动失败（%s），回退到 simulator 模式", consumer.last_error)
            RUNTIME["consumer"] = None
            _start_simulator()
    try:
        yield
    finally:
        sim = RUNTIME.get("sim")
        if sim is not None:
            sim.stop()
            sim.join(timeout=3)
        consumer = RUNTIME.get("consumer")
        if consumer is not None:
            consumer.stop()
        RUNTIME["amqp_connected"] = False
        LOG.info("后端服务已停止")


app = FastAPI(
    title="冷链监测仪后端", version="1.0.0", lifespan=lifespan,
    servers=[{"url": CONSOLE_BASE_URL}] if CONSOLE_BASE_URL else None,
)


# ---------------------------------------------------------------------------
# 参数校验模型
# ---------------------------------------------------------------------------
class ControlRequest(BaseModel):
    model_config = ConfigDict(extra="forbid")

    cmd_id: str = Field(default_factory=lambda: secrets.token_hex(8), pattern=r"^[A-Za-z0-9_-]{1,32}$")
    cmd_ttl_ms: int = Field(default=COMMAND_TTL_MS, strict=True, ge=1000, le=60000)
    state_version: int = Field(default=0, strict=True, ge=0, le=2147483647)
    cmd_led: Optional[int] = Field(default=None, strict=True, ge=0, le=1)
    cmd_fan: Optional[int] = Field(default=None, strict=True, ge=0, le=1)
    manual_timeout_ms: Optional[int] = Field(default=None, strict=True, ge=0, le=600000)
    cmd_music: Optional[int] = Field(default=None, strict=True, ge=0, le=3)
    cmd_track_id: Optional[str] = Field(default=None, pattern=r"^[A-Za-z0-9_.-]{1,32}$")
    cmd_volume: Optional[int] = Field(default=None, strict=True, ge=0, le=100)
    cmd_lock_state: Optional[int] = None
    cmd_buzzer: Optional[int] = None
    temp_max: Optional[float] = None
    temp_min: Optional[float] = None
    tilt_max: Optional[float] = None

    @field_validator("cmd_lock_state", "cmd_buzzer", mode="before")
    @classmethod
    def _check_int(cls, v: Any) -> Any:
        if v is None:
            return None
        if isinstance(v, bool):
            raise ValueError("必须为整数")
        if isinstance(v, int):
            return v
        if isinstance(v, float) and math.isfinite(v) and v.is_integer():
            return int(v)
        raise ValueError("必须为整数")

    @field_validator("temp_max", "temp_min", "tilt_max", mode="before")
    @classmethod
    def _check_number(cls, v: Any) -> Any:
        if v is None:
            return None
        if isinstance(v, bool) or not isinstance(v, (int, float)):
            raise ValueError("必须为数字")
        try:
            f = float(v)
        except OverflowError as exc:
            raise ValueError("必须为有限数字") from exc
        if not math.isfinite(f):
            raise ValueError("必须为有限数字")
        return f

    @model_validator(mode="after")
    def _check_values(self) -> "ControlRequest":
        if self.cmd_lock_state is not None and self.cmd_lock_state not in (0, 2):
            raise ValueError("cmd_lock_state 仅允许 0(重新布防) 或 2(远程解锁)")
        if self.cmd_buzzer is not None and self.cmd_buzzer not in (0, 1):
            raise ValueError("cmd_buzzer 仅允许 0(消音) 或 1(测试鸣叫)")
        if self.temp_max is not None and not (-40.0 < self.temp_max <= 125.0):
            raise ValueError("temp_max 超出合理范围 (-40, 125]")
        if self.temp_min is not None and not (-40.0 <= self.temp_min < 125.0):
            raise ValueError("temp_min 超出合理范围 [-40, 125)")
        if self.tilt_max is not None and not (5.0 <= self.tilt_max <= 90.0):
            raise ValueError("tilt_max 超出合理范围 [5, 90]")
        if self.temp_min is not None and self.temp_max is not None and self.temp_min >= self.temp_max:
            raise ValueError("temp_min 必须小于 temp_max")
        peripherals = (self.cmd_lock_state, self.cmd_buzzer, self.temp_max, self.temp_min,
                       self.tilt_max, self.cmd_led, self.cmd_fan)
        has_peripheral = any(value is not None for value in peripherals)
        if not has_peripheral and self.cmd_music is None and self.cmd_volume is None:
            raise ValueError("至少提供一个控制动作")
        if self.cmd_music is not None and has_peripheral:
            raise ValueError("播放命令须与其他外设控制分单")
        if self.cmd_music == 1 and not self.cmd_track_id:
            raise ValueError("播放必须提供 cmd_track_id")
        return self


# ---------------------------------------------------------------------------
# 异常处理：统一 400 JSON
# ---------------------------------------------------------------------------
def _format_validation_errors(exc: RequestValidationError) -> str:
    parts: list[str] = []
    for err in exc.errors():
        loc = ".".join(str(x) for x in err.get("loc", []) if x not in ("body", "query", "path"))
        msg = str(err.get("msg", "参数不合法")).replace("Value error, ", "")
        parts.append(f"{loc}: {msg}" if loc else msg)
    return "; ".join(parts) or "请求参数不合法"


@app.exception_handler(RequestValidationError)
async def validation_exception_handler(request: Request, exc: RequestValidationError) -> JSONResponse:
    err = "参数错误: " + _format_validation_errors(exc)
    if request.url.path.rstrip("/") == "/api/control":
        return JSONResponse(status_code=400, content={"ok": False, "sent": {}, "cloud": None,
                                                     "error": err, "detail": err})
    detail = [
        {"loc": [str(x) for x in e.get("loc", [])], "msg": str(e.get("msg", "")), "type": str(e.get("type", ""))}
        for e in exc.errors()
    ]
    return JSONResponse(status_code=400, content={"ok": False, "error": err, "detail": detail})


# ---------------------------------------------------------------------------
# HTTP API
# ---------------------------------------------------------------------------
@app.get("/api/health")
async def api_health() -> dict[str, Any]:
    return {
        "ok": True,
        "amqp_connected": bool(RUNTIME.get("amqp_connected", False)),
        "db_rows": DATABASE.count_telemetry(),
        "last_ts": DATABASE.last_ts(),
        "simulator": bool(RUNTIME.get("simulator", False)),
    }


@app.get("/api/history")
async def api_history(limit: int = Query(default=50, ge=1, le=2000)) -> dict[str, Any]:
    items = DATABASE.query_history(limit)
    return {"items": items, "count": len(items)}


@app.get("/api/alarms")
async def api_alarms(limit: int = Query(default=100, ge=1, le=5000)) -> dict[str, Any]:
    items = DATABASE.query_alarms(limit)
    return {"items": items}


@app.get("/api/commands")
def api_commands(limit: int = Query(default=50, ge=1, le=500)) -> dict[str, Any]:
    return {"commands": DATABASE.list_commands(limit)}


def _error(status: int, detail: str) -> JSONResponse:
    return JSONResponse(status_code=status, content={"ok": False, "detail": detail})


@app.get("/api/commands/{cmd_id}")
def api_command(cmd_id: str) -> Any:
    return DATABASE.get_command(cmd_id) or _error(404, "command_not_found")


@app.get("/api/music/tracks")
def api_music_tracks() -> Any:
    if audio_stream is None:
        return _error(503, "audio_unavailable")
    return {"tracks": audio_stream.list_tracks(MEDIA_DIR)}


# 仅在事件循环线程检查与更新计数；整个进程共用一个固定窗口，到期清除旧 IP。
_rate_counts: dict[str, int] = {}
_window_end = 0.0


def _rate_limited(ip: str) -> bool:
    global _window_end
    now = time.monotonic()
    if now >= _window_end:
        _rate_counts.clear()
        _window_end = now + RATE_LIMIT_WINDOW_S
    _rate_counts[ip] = _rate_counts.get(ip, 0) + 1
    return _rate_counts[ip] > RATE_LIMIT_MAX


class ConsoleRoute(APIRoute):
    """在解析请求体前保护控制与流路由，包含校验失败和鉴权失败的审计。"""

    def get_route_handler(self):
        handler = super().get_route_handler()

        async def guarded(request: Request) -> Response:
            ip = request.client.host if request.client else "unknown"
            action = "control" if request.method == "POST" else "music_stream"
            result = "error"
            try:
                if _rate_limited(ip):
                    result = "rate_limited"
                    return _error(429, result)
                if not CONSOLE_TOKEN and ip not in ("127.0.0.1", "::1", "localhost"):
                    action, result = "auth_local_only", "denied"
                    return _error(403, "未配置 CONSOLE_TOKEN：仅允许本机访问控制与取流")
                token = request.headers.get("X-Console-Token", "")
                if CONSOLE_TOKEN and not hmac.compare_digest(token.encode(), CONSOLE_TOKEN.encode()):
                    result = "unauthorized"
                    return _error(401, result)
                response = await handler(request)
                result = getattr(request.state, "result", str(response.status_code))
                return response
            except RequestValidationError:
                result = "invalid"
                raise
            finally:
                try:
                    await asyncio.to_thread(DATABASE.insert_audit, time.time(), ip, action,
                                            getattr(request.state, "cmd_id", ""), result)
                except Exception:  # 审计不可用不改变控制或流响应
                    LOG.exception("无法写入控制台审计记录")

        return guarded


console = APIRouter(route_class=ConsoleRoute)


@console.get("/api/music/stream/{track_id}")
def api_music_stream(track_id: str) -> Response:
    if audio_stream is None:
        if track_id not in _track_ids():
            return _error(404, "track_not_found")
        return _error(503, "audio_unavailable")
    path = audio_stream.resolve_track_path(MEDIA_DIR, track_id)
    if path is None:
        return _error(404, "track_not_found")
    blocks = audio_stream.iter_stream_blocks(path)
    try:
        first = next(blocks)  # 先验证能解码，避免已发送 200 响应头后才发现不可播放
    except (audio_stream.AdpcmError, OSError, StopIteration):
        return _error(503, "stream_unavailable")
    return StreamingResponse(chain((first,), blocks), media_type="application/octet-stream", headers={
        "X-Audio-Format": audio_stream.FORMAT_NAME,
        "X-Sample-Rate": str(audio_stream.SAMPLE_RATE),
        "X-Block-Samples": str(audio_stream.BLOCK_SAMPLES),
        "Cache-Control": "no-store",
    })


def _dispatch_control(sent: dict[str, Any], request_id: str) -> dict[str, Any]:
    """先登记 pending，保证同步模拟回执或快速上行不会被后写入的 pending 覆盖。"""
    sim: Optional[Simulator] = RUNTIME.get("sim")
    local = sim is not None and (FORCE_SIMULATOR or not aliyun_iot.openapi_configured(CONFIG))
    if ("temp_min" in sent) != ("temp_max" in sent):
        # 仅用于联动校验，不把另一侧作为新指令发送；未知时保留单值范围校验。
        if local:
            current = {"temp_min": sim.temp_min, "temp_max": sim.temp_max}
        else:
            # AMQP 回退到仿真时，模拟器的阈值不能作为真实云设备的已知配置。
            current = {} if sim is not None else (PIPELINE.last or {})
        low = sent.get("temp_min", current.get("temp_min"))
        high = sent.get("temp_max", current.get("temp_max"))
        if low is not None and high is not None and low >= high:
            raise RequestValidationError([{"loc": ("body",), "msg": "temp_min 必须小于 temp_max",
                                           "type": "value_error"}])
    device = "simulator" if local else CONFIG.get("deviceName", "")
    PIPELINE.record_control(sent, request_id, device, log_actions=False)
    cmd_id = sent["cmd_id"]
    duplicate = False
    if local:
        applied = sim.apply_control(sent)
        cloud = {"simulated": True, "mode": "simulator", "applied": applied,
                 "note": "指令仅作用于本地仿真设备"}
        ok = applied["cmd_result"] not in (2, 3)
        duplicate = applied["cmd_result"] == 5
    elif FORCE_SIMULATOR:
        ok, cloud, error = False, None, "模拟器尚未启动"
    else:
        # 真实下发只接受设备回执，不把仿真器的输出当作物理设备的回执。
        try:
            result = aliyun_iot.set_device_property(CONFIG, sent)
        except Exception:  # 下发异常同样可能晚于设备回执，且不能回显含签名的请求 URL。
            LOG.warning("云端下发异常，检查设备回执：cmd_id=%s", cmd_id)
            result = {"ok": False, "error": "云端下发异常"}
        ok = bool(result.get("ok"))
        cloud = result.get("cloud")
        error = result.get("error") or "下发失败"
    outcome = PIPELINE.finish_control(sent, ok and not duplicate, request_id)
    detail = "重复命令，保留首次回执" if duplicate else "已接收，等待设备回执"
    resp = {"ok": ok, "sent": sent, "cloud": cloud, "request_id": request_id, "cmd_id": cmd_id,
            "status": "pending", "detail": detail}
    if not ok:
        if local:
            status, reason = outcome["status"], outcome["reason"]
            message = "模拟器命令过期" if status == "expired" else "模拟器拒绝命令"
            error = f"{message}（reason={reason}）"
            resp.update(status=status, reason=reason, detail=error, error=error)
        else:
            # 与回执共用管道锁内的判定结果，迟到的 HTTP 错误不得覆盖设备状态。
            status = outcome["status"]
            if outcome["changed_to_failed"] or status == "failed":
                detail = error if FORCE_SIMULATOR else DISPATCH_FAILED
            elif status == "pending":
                detail = "本次云端下发失败，原命令仍等待设备回执"
            else:
                detail = f"云端下发失败，但设备已回执：{status}"
            resp.update(status=status, detail=detail, reason=outcome["reason"], error=error)
    return resp


@console.post("/api/control")
def api_control(request: Request, body: ControlRequest) -> dict[str, Any]:
    request.state.cmd_id = body.cmd_id
    if body.cmd_music == 1 and body.cmd_track_id not in _track_ids():
        raise RequestValidationError([{"loc": ("body", "cmd_track_id"),
                                       "msg": "曲目不存在", "type": "value_error"}])
    sent = body.model_dump(exclude_none=True)
    if body.cmd_led is not None or body.cmd_fan is not None:
        sent["manual_timeout_ms"] = body.manual_timeout_ms or MANUAL_TIMEOUT_MS
    response = _dispatch_control(sent, str(uuid.uuid4()))
    request.state.result = response["status"]
    return response


app.include_router(console)


# ---------------------------------------------------------------------------
# WebSocket：/ws/realtime
# ---------------------------------------------------------------------------
@app.websocket("/ws/realtime")
async def ws_realtime(websocket: WebSocket) -> None:
    await websocket.accept()
    try:
        # 连接后立即推一次快照（先发快照再注册，避免与广播并发写同一连接）
        snapshot = {
            "type": "snapshot",
            "data": {
                "telemetry": PIPELINE.last,
                "alarms": await asyncio.to_thread(DATABASE.query_alarms, 50),
                "commands": await asyncio.to_thread(DATABASE.list_commands, 20),
                "music": PIPELINE.music,
            },
        }
        await websocket.send_text(Broadcaster.dumps(snapshot))
        await BROADCASTER.register(websocket)
        while True:
            message = await websocket.receive()
            if message.get("type") == "websocket.disconnect":
                break
            text = (message.get("text") or "").strip()
            if text == "ping":
                await websocket.send_text(Broadcaster.dumps({"type": "pong", "data": {}}))
    except WebSocketDisconnect:
        pass
    except Exception:  # noqa: BLE001
        pass
    finally:
        BROADCASTER.unregister(websocket)


# ---------------------------------------------------------------------------
# 静态前端托管
# ---------------------------------------------------------------------------
@app.get("/console", include_in_schema=False)  # NFC 导航保留 ?d=，不从 URL 授予权限
@app.get("/", include_in_schema=False)
async def index() -> Any:
    idx = WEB_DIR / "index.html"
    if idx.is_file():
        return FileResponse(str(idx), media_type="text/html; charset=utf-8",
                            headers={"Cache-Control": "no-cache"})
    return JSONResponse({"ok": True, "message": "web/index.html 尚未就绪", "api": "/api/health",
                         "web_dir": str(WEB_DIR)})


if WEB_DIR.is_dir():
    app.mount("/", StaticFiles(directory=str(WEB_DIR), html=True), name="web")
else:
    LOG.warning("前端静态目录不存在: %s（仅提供 API；创建 web/index.html 后重启即可托管）", WEB_DIR)


if __name__ == "__main__":
    import uvicorn

    _host = _CLI.host or os.environ.get("HOST") or "127.0.0.1"
    _port = _CLI.port or int(os.environ.get("PORT") or 8000)
    uvicorn.run(app, host=_host, port=_port, log_level=os.environ.get("UVICORN_LOG_LEVEL", "info"))
