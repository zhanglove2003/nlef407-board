# Issue #2：音频链路独立核验

范围：`tree-8ce8d93ad0107eeb / fw-impl / task-25`；只读核对 task-14 的工作树快照，未改固件。

## 结论

两轮主机测试各 58/58，ARM 两个集成对象零告警。下表 26 项中 **23 项通过、2 项有限制、1 项存在跨端差异**。核验结果不等于整机已通过；NEXT 的 Python 模拟器行为仍有差异。

核心源 SHA-256：[audio_service.c:1](../firmware/audio_service.c#L1) `3b8af892b2a9c66d3cbf5fcb3dc8f430991707c9dd2e39e8dafd6cfdb91b4a10`，[voice_drv.c:1](../firmware/voice_drv.c#L1) `1750a110c0efc8ce7f382545cb6dec013664f45443f6ae235ce7fc15cf3bf3b7`。跨层证据取核验时快照，监测/MQTT 仍在并行接线。

## 按代码和契约核对

| 项目 | 结论 | 依据（文件:行号） | 备注 |
|---|---|---|---|
| 1. 块头布局 | 通过 | [ima_block_v1.md:7–21](../protocol/audio/ima_block_v1.md#L7-L21)、[audio_stream.py:18–23](../server/audio_stream.py#L18-L23)、[audio_stream.py:98–107](../server/audio_stream.py#L98-L107)、[ima_adpcm.c:45–76](../firmware/ima_adpcm.c#L45-L76) | 16 B 小端 `<2sBBHHHhBBH`。偏移 0..3：`AD`(41 44 hex)、版本 1、flags 仅 02/03（bit0 last、bit1 低半字节先）。 |
| 2. 字段与有效范围 | 通过 | [ima_adpcm.h:8–23](../firmware/ima_adpcm.h#L8-L23)、[ima_adpcm.c:20–75](../firmware/ima_adpcm.c#L20-L75) | 4 seq u16、6 采样率 u16=8000、8 N u16=1..1024、10 predictor i16、12 index u8=0..88、13 保留 u8=0、14 payload_len u16=(N+1)//2。最大块 528 B。 |
| 3. 码率与状态 | 通过 | [ima_block_v1.md:23–30](../protocol/audio/ima_block_v1.md#L23-L30)、[audio_stream.py:110–121](../server/audio_stream.py#L110-L121)、[audio_stream.py:266–267](../server/audio_stream.py#L266-L267)、[ima_adpcm.c:99–121](../firmware/ima_adpcm.c#L99-L121) | N=256：128 B 净载、144 B 整块、32 ms；4000/4500 B/s，含头 36000 bit/s，未计 HTTP/TCP。头状态不输出，奇数尾填充忽略。 |
| 4. 新流与坏块 | 通过 | [audio_service.c:499–509](../firmware/audio_service.c#L499-L509)、[audio_stream.c:20–35](../firmware/audio_stream.c#L20-L35)、[audio_stream.c:184–237](../firmware/audio_stream.c#L184-L237)、[test_audio.c:251–301](../firmware/host_test/test_audio.c#L251-L301) | 新开流 `as_start_fresh` 在 reset 后启用 strict；首块 seq/predictor/index=0，续块校验序号（65535→0）。先验再解，坏块零输出，不扫描猜边界；裸 `as_reset` 仅用于已知恢复边界。 |
| 5. 截断与尾块 | 通过 | [audio_service.c:343–355](../firmware/audio_service.c#L343-L355)、[audio_stream.c:78–95](../firmware/audio_stream.c#L78-L95)、[audio_stream.c:184–222](../firmware/audio_stream.c#L184-L222)、[test_audio.c:264–298](../firmware/host_test/test_audio.c#L264-L298) | 最后一次 poll 的字节先写环再 `as_finish`。短头/短载荷、缺 last、尾后字节报错；已播放的合法前缀不能撤回，v1 无校验和。 |
| 6. GET 与响应 | 通过 | [audio_service.c:43–48](../firmware/audio_service.c#L43-L48)、[audio_service.c:305–315](../firmware/audio_service.c#L305-L315)、[main.py:417–436](../server/main.py#L417-L436)、[audio_stream.py:18–21](../server/audio_stream.py#L18-L21) | `GET /api/music/stream/{track_id}`；响应 `application/octet-stream`，`X-Audio-Format: ima-adpcm-block-v1`、`X-Sample-Rate: 8000`、`X-Block-Samples: 256`。 |
| 7. 接收头校验 | 限制 | [stream_client.c:144–185](../firmware/stream_client.c#L144-L185)、[audio_service.c:332–341](../firmware/audio_service.c#L332-L341)、[API_CONTRACT.md:210–219](../docs/API_CONTRACT.md#L210-L219) | 只在 Content-Type 非空时比较；三个 X-* 响应头未解析。桩证实标识冲突仍收合法 v1 块。协议要求服务端提供，不能声称客户端也核验。 |
| 8. 令牌与访问控制 | 通过 | [stream_client.h:23–38](../firmware/stream_client.h#L23-L38)、[stream_client.c:47–91](../firmware/stream_client.c#L47-L91)、[main.py:383–397](../server/main.py#L383-L397)、[API_CONTRACT.md:254](../docs/API_CONTRACT.md#L254) | 仅非空才发 `X-Console-Token`，不进 URL；字段最多 39 个无空格可打印 ASCII 字节。服务端空令牌仅允许本机，默认配置的板端远程访问将得 403。明文仅限可信隔离网。 |
| 9. HTTP 定界 | 通过 | [stream_client.c:127–182](../firmware/stream_client.c#L127-L182)、[stream_client.c:208–314](../firmware/stream_client.c#L208-L314)、[test_audio.c:449–491](../firmware/host_test/test_audio.c#L449-L491) | 支持 Content-Length、chunked（拆片/尾头）和关闭定界；拒绝非 200、冲突长度、坏块长度及提前关闭，不把 TCP 分片当音频块。 |
| 10. 端点 | 通过 | [audio_service.c:74–119](../firmware/audio_service.c#L74-L119)、[app_config.h:46–51](../firmware/include/app_config.h#L46-L51)、[provision_service.c:83–112](../firmware/provision_service.c#L83-L112) | 仅 `http://IPv4[:port][/prefix]`，默认配置显式 :8000，省略端口走 80。NFC 导航另建 HTTPS authority；域名、HTTPS 或路径反代可能导航可用但音频不可用。 |
| 11. 配置与水位 | 通过 | [app_config.h:77–93](../firmware/include/app_config.h#L77-L93)、[audio_service.c:36–48](../firmware/audio_service.c#L36-L48)、[audio_service.c:407–413](../firmware/audio_service.c#L407-L413)、[AUDIO_STREAM_DESIGN.md:144–147](../docs/AUDIO_STREAM_DESIGN.md#L144-L147) | 环 16384 B，编译检查 2 的幂且 ≥528。音乐 60、提示 80。v1 使用固定 IMA_SAMPLE_RATE 8000，不跟随配置改采样率。2000 ms→ceil(16000/256)=63 块→9072 B/2016 ms（非 8000 B）。 |
| 12. 首播门槛 | 通过 | [audio_service.c:160–197](../firmware/audio_service.c#L160-L197)、[voice_drv.c:290–315](../firmware/voice_drv.c#L290-L315)、[audio_stream.c:129–148](../firmware/audio_stream.c#L129-L148) | 按含头字节数判断，非累计样本；变长块时不保证恰好 2 s。桩 62 块不启、63 块启动，短曲可在 HTTP EOF 后提前启动。 |
| 13. 回绕与背压 | 通过 | [audio_stream.c:68–127](../firmware/audio_stream.c#L68-L127)、[audio_service.c:316–355](../firmware/audio_service.c#L316-L355)、[test_audio.c:167–214](../firmware/host_test/test_audio.c#L167-L214) | 同锁保护环；两段 memcpy 与取模处理跨尾头和载荷。每次最多 min(余量,512)，环满/暂停/提示时等 10 tick，不计入空闲超时。 |
| 14. 欠载与排空 | 通过 | [audio_stream.c:240–277](../firmware/audio_stream.c#L240-L277)、[audio_service.c:179–219](../firmware/audio_service.c#L179-L219)、[voice_drv.c:260–334](../firmware/voice_drv.c#L260-L334)、[test_audio.c:217–245](../firmware/host_test/test_audio.c#L217-L245) | 欠载补零并回 PREFETCH；连续两次全静音回填可停止 DMA，非 EOF 时继续拉流再起播。正常结束要求音频排空及 HTTP EOF 同时成立。 |
| 15. 时钟与超时 | 通过 | [app_monitor.c:86–99](../firmware/app_monitor.c#L86-L99)、[app_monitor.c:764–786](../firmware/app_monitor.c#L764-L786)、[audio_service.c:321–336](../firmware/audio_service.c#L321-L336)、[audio_service.c:449–462](../firmware/audio_service.c#L449-L462) | 监测任务传入毫秒，tick 尝试取锁，忙则下次刷新；网络线程用 uint32_t 差值判空闲 ≥8000 ms（单次跨回绕有效）。100 ms 收发超时不当 EOF。 |
| 16. 唯一播放器 | 通过 | [BUILD.gn:13–21](../firmware/BUILD.gn#L13-L21)、[voice_drv.c:336–389](../firmware/voice_drv.c#L336-L389)、[voice_drv.c:393–425](../firmware/voice_drv.c#L393-L425)、[audio_service.c:368–424](../firmware/audio_service.c#L368-L424) | GN 已登记。`voice_task` 唯一执行 AudioInit、AudioPlayer*、音量写入及 DMA 回填；`music_net` 只经锁与回调交换状态。 |
| 17. 抢占与提示结束 | 通过 | [app_main.c:33–36](../firmware/app_main.c#L33-L36)、[app_monitor.c:303–307](../firmware/app_monitor.c#L303-L307)、[app_monitor.c:415–417](../firmware/app_monitor.c#L415-L417)、[voice_drv.c:454–472](../firmware/voice_drv.c#L454-L472)、[voice_drv.c:345–371](../firmware/voice_drv.c#L345-L371)、[audio_service.c:465–473](../firmware/audio_service.c#L465-L473) | 监测与启动走 `audio_service_play_prompt`，转投 `voice_drv_play`。报警优先，最后一段播完调用 `g_music->prompt(0)`；公开 `audio_service_on_prompt_done()` 是兼容空函数，不能靠外部调用触发恢复。 |
| 18. 仲裁恢复 | 通过 | [audio_arbiter.c:8–64](../firmware/audio_arbiter.c#L8-L64)、[audio_service.c:146–177](../firmware/audio_service.c#L146-L177)、[audio_service.c:200–205](../firmware/audio_service.c#L200-L205)、[test_audio.c:323–342](../firmware/host_test/test_audio.c#L323-L342) | `aa_prompt_begin` 暂停音乐，`aa_prompt_end` 仅对仍有播放意图者重新预缓冲，启动时 `aa_music_started`。中途 STOP/PAUSE 不自动复播。提示覆盖在途 DMA，不能承诺逐样本续播。 |
| 19. 仲裁与传输代次 | 通过 | [audio_arbiter.c:36–52](../firmware/audio_arbiter.c#L36-L52)、[audio_service.c:137–157](../firmware/audio_service.c#L137-L157)、[audio_service.c:317–349](../firmware/audio_service.c#L317-L349)、[audio_service.c:500–511](../firmware/audio_service.c#L500-L511) | 0/1 请求推进 music_epoch，PAUSE 不变；net_epoch 在 STOP/新流时递增，恢复同流不变。poll 前后双检，桩模拟 recv 期间切歌，旧体和 EOF 均未发布。 |
| 20. 命令与状态 | 通过 | [audio_service.h:11–32](../firmware/audio_service.h#L11-L32)、[API_CONTRACT.md:70–72](../docs/API_CONTRACT.md#L70-L72)、[API_CONTRACT.md:87–92](../docs/API_CONTRACT.md#L87-L92)、[audio_service.c:475–524](../firmware/audio_service.c#L475-L524) | 命令 0 停/1 播/2 暂停/3 NEXT；状态 0 停/1 播/2 暂停/3 预缓冲。volume=-1 保持，0..100 更新；单独设音量不接受 -1。 |
| 21. 暂停、切歌 | 通过 | [audio_service.c:484–511](../firmware/audio_service.c#L484-L511)、[voice_drv.c:281–299](../firmware/voice_drv.c#L281-L299)、[AUDIO_STREAM_DESIGN.md:195–197](../docs/AUDIO_STREAM_DESIGN.md#L195-L197) | PAUSE 保存位置、暂停拉取，HOLD 用 AudioPlayerPause；PLAY 同 ID 从暂停恢复，不重新开流。NEXT 指定 ID 新开流，缺 ID 时有当前曲则从头重播、无当前曲拒绝。 |
| 22. 轨道与回执 | 通过 | [audio_service.h:31–32](../firmware/audio_service.h#L31-L32)、[audio_service.c:536–543](../firmware/audio_service.c#L536-L543)、[app_monitor.c:201–205](../firmware/app_monitor.c#L201-L205)、[device_ctrl.c:116–130](../firmware/device_ctrl.c#L116-L130)、[app_monitor.c:467–481](../firmware/app_monitor.c#L467-L481)、[app_monitor.c:530–544](../firmware/app_monitor.c#L530-L544) | track_id 是借用指针，退出锁后立即复制，停止返回空串。预缓冲先 accepted；检测同 ID PLAYING 才 applied；终态不靠 GET 受理判断。 |
| 23. 错误区分 | 限制 | [cmd_meta.h:37–38](../firmware/cmd_meta.h#L37-L38)、[app_monitor.c:427–447](../firmware/app_monitor.c#L427-L447)、[app_monitor.c:501–511](../firmware/app_monitor.c#L501-L511)、[stream_client.c:127–142](../firmware/stream_client.c#L127-L142)、[audio_service.c:343–355](../firmware/audio_service.c#L343-L355) | API 同步失败均 -1；上层预检缺曲（含 NEXT 无当前曲）/点路径→7，非法字符或长度→2。流不可用→8；HTTP 404 与 503 同为 -4，无法凭服务层返回细分。 |
| 24. NEXT 跨端 | 差异 | [index.html:1676–1687](../web/index.html#L1676-L1687)、[index.html:1876–1882](../web/index.html#L1876-L1882)、[simulator.py:149–158](../server/simulator.py#L149-L158)、[simulator.py:182–192](../server/simulator.py#L182-L192) | Web 可定位当前曲时显式带下一 ID；页面离线模拟使用目标 ID。Python 模拟器 NEXT 自行按曲库轮转、忽略目标，不能认定完全对齐。 |
| 25. 混合命令 | 通过 | [API_CONTRACT.md:239–240](../docs/API_CONTRACT.md#L239-L240)、[app_monitor.c:420–447](../firmware/app_monitor.c#L420-L447)、[main.py:281–286](../server/main.py#L281-L286) | 已复核接线方修正：服务端与监测层都对四种音乐命令执行混单检查，非只检查 PLAY/NEXT。 |
| 26. 目标内存 | 通过 | [audio_service.c:53–72](../firmware/audio_service.c#L53-L72)、[audio_service.c:305–310](../firmware/audio_service.c#L305-L310)、[audio_stream.h:17–33](../firmware/audio_stream.h#L17-L33)、[voice_drv.c:28–30](../firmware/voice_drv.c#L28-L30)、[hw-integration-check.md:21–24](specs/hw-integration-check.md#L21-L24) | 目标布局、栈与 DMA 预算见下方；通过仅指计量有证据，不代表整机有足够余量。 |

## 缺陷、限制与复验点

1. **混合命令（源码已修）**：监测层原先遗漏 STOP/PAUSE；反馈接线方后，已改为 `has_music` 时统一检查。后续用 `cmd_music=0/2` 分别搭配 `cmd_buzzer=1` 联调，应为 rejected(2)/invalid_value(2)，外设不变化。
2. **NEXT 一致性**：给定曲库 A/B/C、当前 A，请求 NEXT 携带 C；固件和页面离线模拟选 C，Python 模拟器按当前分支会选 B。目标缺失时，设备重播当前曲而 Python 仍轮转。
3. **错误粒度**：无曲目 7 和不可用 8 由监测层预检及播放状态组合判定，并非音频门面返回 -7/-8。服务端 404/503 如需不同回执，需在 `sc_close` 前保留 `sc_status`；目前均归预缓冲失败 8。
4. **响应格式**：服务端发三项格式头，客户端以块内字段为准；若要求冲突时拒播，需增加响应头校验及负例。未见凭据进入 URL 或该链路日志。
5. **音量异常路径（条件风险）**：[voice_drv.c:345–359](../firmware/voice_drv.c#L345-L359) 中若 `AudioSPKvolSet` 持续返回非成功且目标值未变，循环只重试，回填、停播和提示可能被推迟。建议限次失败后仍推进调度；非实板复现。

## 实际执行与结果

通过 SSH 连接池到 `opi`，仅在 `~/host-scratch/fw-int-audio-verify/` 写入副本和编译产物；只读使用 SDK 头、配置和 Ninja 标志，未执行整机构建。主输入 15/15、向量 8/8 的 SHA-256 与工作树一致。

### 主机（GCC 11.4.0）

```sh
cd ~/host-scratch/fw-int-audio-verify
gcc -std=c99 -Wall -Wextra -Werror -O2 -I. -Iinclude host_test/test_audio.c ima_adpcm.c audio_stream.c audio_arbiter.c stream_client.c -lm -o test_audio && ./test_audio
gcc -std=c99 -Wall -Wextra -Werror -O2 -fsanitize=address,undefined -fno-omit-frame-pointer -I. -Iinclude host_test/test_audio.c ima_adpcm.c audio_stream.c audio_arbiter.c stream_client.c -lm -o test_audio_san && ./test_audio_san
```

| 构建运行 | 退出码 | SUMMARY 原文 |
|---|---:|---|
| 普通 | 0 | `==== SUMMARY: PASS=58 FAIL=0 ====` |
| ASan + UBSan | 0 | `==== SUMMARY: PASS=58 FAIL=0 ====` |

两次 stderr 为空。[test_audio.c:493–502](../firmware/host_test/test_audio.c#L493-L502) 覆盖编解码、压缩环、仲裁和 HTTP 解析，不包含板端线程、socket 或 DMA。

另用 GCC 标准输入临时拼入两组单线程桩（只在内存替换 lwIP 头/接口，使用 CMSIS 与播放器桩，无真实连接）。这些是本次观察，不是仓库回归用例：

- 集成桩 exit 0：`mock service checks=27 starts=4 stops=3 pauses=1`；检查 62/63 块门槛、暂停/同曲恢复、抢占、无目标 NEXT、切歌、短曲排空和坏 magic 不启动。
- 网络桩 exit 0：`network mock checks=19 closes=5`；从 UINT32_MAX−1500 起每次模拟推进 1000 ms，最后一次请求发送后 8000 ms 空闲报错；切歌期间的旧响应未入环。404/503 同报 -4；三项 X-* 冲突但体为合法 v1 时仍写入 20 B。

### 交叉编译（Arm GNU 14.2.1）

从 C8 模块的 `defines/include_dirs/cflags` 提取 -I/-D/-m*，按 OUT 展开相对路径，排除旧示例目录，去重后分别 86/9/4 项。实际编译和统计命令（在同一隔离目录）：

```sh
SDK=$HOME/ohos-nlef407/openharmony-v4.0-release
OUT=$SDK/out/nlef407/nlef407
NINJA=$OUT/obj/device/board/newland/nlef407/example/C8_coldchain/C8_coldchain.ninja
export PATH=$HOME/ohos-nlef407/env/bin:$HOME/ohos-nlef407/arm-gnu-toolchain-14.2.rel1-aarch64-arm-none-eabi/bin:$PATH
flags=$(python3 - "$OUT" "$NINJA" <<'PY'
import sys, shlex, pathlib
out=pathlib.Path(sys.argv[1]); cfg=pathlib.Path(sys.argv[2]).read_text().splitlines()
args=[]
for line in cfg:
    if not line.startswith(("defines = ","include_dirs = ","cflags = ")): continue
    for arg in shlex.split(line)[2:]:
        if arg.startswith("-I") and "C8_coldchain" not in arg: args.append("-I"+str((out/arg[2:]).resolve()))
        if arg.startswith(("-D","-m")): args.append(arg)
print(" ".join(dict.fromkeys(args)))
PY
)
arm-none-eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 -fstack-usage -I. -Iinclude $flags -imacros "$OUT/config.h" -c audio_service.c voice_drv.c
arm-none-eabi-size -A voice_drv.o audio_service.o
arm-none-eabi-nm -S -t d --size-sort audio_service.o
for f in voice_drv.su audio_service.su; do sort -k 2,2nr "$f" | awk 'NR<=5'; done
```

交叉编译退出 0，stderr 为空，0 warning / 0 error。字节数来自 ELF 节表，不把只读素材并入 `.text`；最大单栈帧来自 `-fstack-usage`。

| 对象 | .text | .data | .bss | .rodata + 字符串 | 最大单栈帧 |
|---|---:|---:|---:|---:|---|
| `audio_service.o` | 3176 | 0 | 21804 | 36 + 186 | `fetch_track` 672 B |
| `voice_drv.o` | 2076 | 12 | 20 | 91752 + 252 | `voice_task` 112 B |

另按相同编译选项编译四个纯 C 模块，退出 0；均无 `.bss/.data`。`next_block` 584 B、`as_pump` 88 B、`ima_decode_block` 36 B。栈帧不等于调用链峰值，不能当作余量。

## 内存归账（目标 ABI，单位 B）

- `nm` 与独立 `sizeof` 符号探针：环 16384 + 静态 HTTP client 1108 + endpoint 40 + g 4272 = **21804**。g 内含 stream 4184（其中 PCM stage 4096）、arbiter 24 与其余状态/对齐 64。`ima_block_t` 20、临时 payload 512 属于栈内数据，不另加到静态区。
- 服务静态 21804 + music_net 栈 4096 = **25900**。再计语音静态 32、原 voice_task 栈 3072，总计 **29004**；另有驱动从堆申请 2×8192 = 16384 DMA，合计 **45388**，不是单一内存池的增量。不含线程控制块、lwIP、互斥锁与分配器额外开销。
- [hw-integration-check.md:21–24](specs/hw-integration-check.md#L21-L24)、[hw-integration-check.md:37–39](specs/hw-integration-check.md#L37-L39)、[boot-log-20270101-175837.log:43–47](live/raw/boot-log-20270101-175837.log#L43-L47)、[boot-log-20270101-175837.log:57–61](live/raw/boot-log-20270101-175837.log#L57-L61)、[boot-log-20270101-175837.log:71–76](live/raw/boot-log-20270101-175837.log#L71-L76)：旧外部系统堆 1 MiB，原快照空闲 935660；主 RAM 128 KiB，旧链接布局理论剩余 77760；CCM 不能用于 DMA。旧账预留音频 21700，实测服务静态多 104。不能从主 RAM 和堆重复扣同一分配。
- 旧预算建议的 12288 B 环不是 2 的幂，现有编译检查会拒绝；8192 B 又低于 9072 B 标称水位。缩环前应重算预取和测量抖动，不能直接沿用旧建议。

## UNTESTED

WM8978 真实出声；2048 帧/128 ms 双缓冲回填、真实暂停续播及抢占时尾音；ESP-12F 与 MQTT 同开有效吞吐、抖动；音频/显示/传感器/报警线程并发与共享 I²C；断网、重连、恢复及实际鉴权；完整 Alink 回执；最终链接图、外扩堆地址、DMA 可达性和任务水位。
