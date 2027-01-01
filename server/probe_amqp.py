r"""真实阿里云 AMQP 建链探针（在装有 qpid-proton 的 Linux 主机上运行）。

复用 aliyun_iot.py 的配置加载与新版公共实例鉴权拼装，用 proton.Container 连接
amqpHost:5671（TLS，SNI=host），建立 receiver 到 queueName/consumerGroupId，
保持指定秒数，打印：TCP/TLS/AMQP 连接是否成功、receiver attach 是否成功、收到消息数量、
以及所有错误 condition 原文。全程不打印任何密钥明文。

用法：
    python3 probe_amqp.py [--seconds 60]                 # 读取 ../cloud/aliyun_env.json 或 ALIYUN_ENV_PATH
    ALIYUN_ENV_PATH=/root/coldchain_amqp/aliyun_env.json python3 probe_amqp.py --seconds 60
"""
from __future__ import annotations

import argparse
import json
import ssl
import sys
import time

import aliyun_iot

try:
    from proton.handlers import MessagingHandler
    from proton.reactor import Container
except Exception as exc:  # noqa: BLE001
    print("FATAL: qpid-proton 未安装:", exc)
    sys.exit(2)


def _cond_text(cond) -> str:
    if cond is None:
        return "None"
    try:
        return f"name={cond.name!r} description={cond.description!r}"
    except Exception:  # noqa: BLE001
        return repr(cond)


class Probe(MessagingHandler):
    def __init__(self, cfg: dict, seconds: float, tls_verify: bool = True):
        super().__init__(auto_accept=True, auto_settle=True)
        self.cfg = cfg
        self.seconds = seconds
        self.tls_verify = tls_verify
        self.consumer = aliyun_iot.AliyunAmqpConsumer(cfg, lambda p, t: None)
        self.connected = False
        self.attached = False
        self.messages = 0
        self.events: list[str] = []
        self.errors: list[str] = []
        self.finished = False
        self.conn = None
        self.started_at = time.time()

    def _ev(self, text: str) -> None:
        line = f"[{time.strftime('%H:%M:%S')}] {text}"
        self.events.append(line)
        print(line, flush=True)

    def on_start(self, event):
        self.started_at = time.time()
        auth = self.consumer.build_auth()
        self.host = auth["host"]
        self.port = int(auth["port"])
        self.address = self.consumer._receive_address()
        self._ev(f"connecting amqps://{self.host}:{self.port} vhost={auth['remoteHost']} address={self.address} tls_verify={self.tls_verify}")
        # 复用 aliyun_iot 的版本兼容连接逻辑（amqps URL + SSLDomain + sni=host + SASL PLAIN）
        self.conn = aliyun_iot.connect_proton(event.container, self.host, self.port, auth, tls_verify=self.tls_verify)
        event.container.create_receiver(self.conn, self.address)
        event.container.schedule(self.seconds, self)

    def on_timer_task(self, event):
        if not self.finished:
            self.finished = True
            print("\n===== PROBE SUMMARY =====", flush=True)
            print(json.dumps(self.summary(), ensure_ascii=False, indent=2), flush=True)
            try:
                if getattr(self, "conn", None) is not None:
                    self.conn.close()
            except Exception:  # noqa: BLE001
                pass
            event.container.stop()

    def summary(self) -> dict:
        return {
            "connected": self.connected,
            "receiver_attached": self.attached,
            "messages_received": self.messages,
            "elapsed_sec": round(time.time() - self.started_at, 2),
            "errors": self.errors,
            "events": self.events,
        }

    def on_connection_opened(self, event):
        self.connected = True
        self._ev("EVENT on_connection_opened (SASL 鉴权通过, AMQP 连接已建立)")

    def on_session_opened(self, event):
        self._ev("EVENT on_session_opened")

    def on_sender_opened(self, event):
        self._ev("EVENT on_sender_opened")

    def on_link_opened(self, event):
        if getattr(event, "receiver", None) is not None and event.receiver is not None:
            self.attached = True
            self._ev(f"EVENT on_link_opened receiver attached: name={event.receiver.name!r} source={event.receiver.source!r}")
        else:
            self._ev("EVENT on_link_opened")

    def on_message(self, event):
        self.messages += 1
        if self.messages <= 5:
            body = event.message.body
            self._ev(f"MESSAGE #{self.messages} body_type={type(body).__name__} len={len(body) if hasattr(body, '__len__') else '?'}")

    def on_connection_error(self, event):
        self.errors.append(f"on_connection_error: {_cond_text(getattr(event, 'connection', None) and event.connection.remote_condition)}")
        self._ev("ERROR " + self.errors[-1])

    def on_session_error(self, event):
        self.errors.append(f"on_session_error: {_cond_text(getattr(event, 'session', None) and event.session.remote_condition)}")
        self._ev("ERROR " + self.errors[-1])

    def on_link_error(self, event):
        link = getattr(event, "link", None)
        self.errors.append(f"on_link_error: {_cond_text(getattr(link, 'remote_condition', None))}")
        self._ev("ERROR " + self.errors[-1])

    def on_transport_error(self, event):
        cond = getattr(getattr(event, "transport", None), "condition", None)
        self.errors.append(f"on_transport_error: {_cond_text(cond)}")
        self._ev("ERROR " + self.errors[-1])
        try:
            event.connection.close()
        except Exception:  # noqa: BLE001
            pass

    def on_connection_closed(self, event):
        conn = getattr(event, "connection", None)
        self._ev(f"EVENT on_connection_closed remote_condition={_cond_text(getattr(conn, 'remote_condition', None))}")
        if conn is not None and conn.remote_condition is not None:
            self.errors.append(f"on_connection_closed remote_condition: {_cond_text(conn.remote_condition)}")
        if not self.finished:
            self.finished = True
            try:
                event.container.stop()
            except Exception:  # noqa: BLE001
                pass

    def on_disconnected(self, event):
        self._ev("EVENT on_disconnected")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--seconds", type=float, default=60.0)
    parser.add_argument("--insecure", action="store_true", help="关闭 TLS 证书校验（仅调试）")
    args = parser.parse_args()

    cfg = aliyun_iot.load_config()
    if not aliyun_iot.amqp_configured(cfg):
        print("FATAL: AMQP 配置不完整")
        return 2
    handler = Probe(cfg, args.seconds, tls_verify=not args.insecure)
    handler.started_at = time.time()
    try:
        Container(handler).run()
    except Exception as exc:  # noqa: BLE001
        handler.errors.append(f"container exception: {type(exc).__name__}: {exc}")
        print("CONTAINER EXCEPTION:", type(exc).__name__, exc, flush=True)
    if not handler.finished:
        print("\n===== PROBE SUMMARY =====")
        print(json.dumps(handler.summary(), ensure_ascii=False, indent=2))
    sys.stdout.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())