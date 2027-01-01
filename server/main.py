"""冷链监测仪后端（FastAPI）。

接口契约见 docs/API_CONTRACT.md：
  GET  /api/health
  GET  /api/history?limit=50
  GET  /api/alarms?limit=100
  POST /api/control
  WS   /ws/realtime
  GET  /                -> web/index.html（相对路径 ../web，可用 WEB_DIR 覆盖）

启动：
  python main.py                      # 默认 127.0.0.1:8000；无云凭据自动回退 simulator
  python main.py --simulator          # 强制本地仿真
  python main.py --simulator --port 8010
  uvicorn main:app --host 0.0.0.0 --port 8000
"""
from __future__ import annotations

import argparse
import asyncio
import logging
import math
import os
import sys
from contextlib import asynccontextmanager
from pathlib import Path
from typing import Any, Optional

SERVER_DIR = Path(__file__).resolve().parent
if str(SERVER_DIR) not in sys.path:
    sys.path.insert(0, str(SERVER_DIR))

from fastapi import FastAPI, Query, Request, WebSocket, WebSocketDisconnect  # noqa: E402
from fastapi.exceptions import RequestValidationError  # noqa: E402
from fastapi.responses import FileResponse, JSONResponse  # noqa: E402
from fastapi.staticfiles import StaticFiles  # noqa: E402
from pydantic import BaseModel, ConfigDict, field_validator, model_validator  # noqa: E402

import aliyun_iot  # noqa: E402
import db as db_mod  # noqa: E402
from pipeline import Broadcaster, Pipeline  # noqa: E402
from simulator import Simulator  # noqa: E402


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

# ---------------------------------------------------------------------------
# 配置与运行状态
# ---------------------------------------------------------------------------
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


def _start_simulator() -> None:
    sim = Simulator(PIPELINE, interval=SIM_INTERVAL)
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


app = FastAPI(title="冷链监测仪后端", version="1.0.0", lifespan=lifespan)


# ---------------------------------------------------------------------------
# 参数校验模型
# ---------------------------------------------------------------------------
class ControlRequest(BaseModel):
    model_config = ConfigDict(extra="forbid")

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
        f = float(v)
        if not math.isfinite(f):
            raise ValueError("必须为有限数字")
        return f

    @model_validator(mode="after")
    def _check_values(self) -> "ControlRequest":
        if self.cmd_lock_state is not None and self.cmd_lock_state not in (0, 2):
            raise ValueError("cmd_lock_state 仅允许 0(重新布防) 或 2(远程解锁)")
        if self.cmd_buzzer is not None and self.cmd_buzzer not in (0, 1):
            raise ValueError("cmd_buzzer 仅允许 0(消音) 或 1(测试鸣叫)")
        if self.temp_max is not None and not (-40.0 <= self.temp_max <= 125.0):
            raise ValueError("temp_max 超出合理范围 [-40, 125]")
        if self.temp_min is not None and not (-40.0 <= self.temp_min <= 125.0):
            raise ValueError("temp_min 超出合理范围 [-40, 125]")
        if self.tilt_max is not None and not (0.0 <= self.tilt_max <= 180.0):
            raise ValueError("tilt_max 超出合理范围 [0, 180]")
        if self.temp_min is not None and self.temp_max is not None and self.temp_min >= self.temp_max:
            raise ValueError("temp_min 必须小于 temp_max")
        if all(v is None for v in (self.cmd_lock_state, self.cmd_buzzer, self.temp_max, self.temp_min, self.tilt_max)):
            raise ValueError("至少提供一个字段：cmd_lock_state / cmd_buzzer / temp_max / temp_min / tilt_max")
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
        return JSONResponse(status_code=400, content={"ok": False, "sent": {}, "cloud": None, "error": err})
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


def _dispatch_control(items: dict[str, Any]) -> dict[str, Any]:
    """下发控制：有云凭据走 SetDeviceProperty；simulator 下同步作用到仿真设备。"""
    cloud_result: Optional[dict[str, Any]] = None
    if aliyun_iot.openapi_configured(CONFIG):
        cloud_result = aliyun_iot.set_device_property(CONFIG, items)

    sim: Optional[Simulator] = RUNTIME.get("sim")
    if cloud_result is not None:
        if cloud_result.get("ok") and sim is not None:
            sim.apply_control(items)
        return cloud_result

    # 无云凭据
    if sim is not None:
        applied = sim.apply_control(items)
        return {
            "ok": True,
            "cloud": {"simulated": True, "mode": "simulator", "applied": applied,
                      "note": "未配置阿里云 OpenAPI 凭据，指令仅作用于本地仿真设备"},
            "error": None,
        }
    missing = [k for k in ("accessKeyId", "accessKeySecret", "productKey", "deviceName")
               if not str(CONFIG.get(k) or "").strip()]
    return {"ok": False, "cloud": None, "error": f"阿里云凭据缺失: {', '.join(missing)}"}


@app.post("/api/control")
async def api_control(body: ControlRequest) -> dict[str, Any]:
    sent = body.model_dump(exclude_none=True)
    result = await asyncio.to_thread(_dispatch_control, dict(sent))
    ok = bool(result.get("ok"))
    error = result.get("error")
    if ok:
        await asyncio.to_thread(PIPELINE.record_control, sent)
    resp: dict[str, Any] = {"ok": ok, "sent": sent, "cloud": result.get("cloud")}
    if not ok:
        resp["error"] = error or "下发失败"
    return resp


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
                "telemetry": DATABASE.get_last_telemetry(),
                "alarms": DATABASE.query_alarms(50),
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