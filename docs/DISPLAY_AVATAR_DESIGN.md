# Issue #1：OLED 形象与状态显示设计

> 实现基线：NLEF407 / LiteOS-M，128×64 单色屏。本文区分独立显示模块、监测任务接入和实板证据。实屏列偏移、帧率及并发采样时延 **UNTESTED**。

## 1. 目标和审查结论

监测读数与报警优先。黑白形象使用几何图元，不存整段动画。屏幕仅反映业务状态，不改变声光控制、锁状态或遥测逻辑。

| 审查 | 决定 | 对应实现或边界 |
|---|---|---|
| 第一轮：驱动复用 | 保留厂商初始化和 GPIO 时序，应用合成像素并组织页命令 | §2、§5；不另写屏幕总线驱动 |
| 第一轮：单一所有者 | 仅监测任务操作画面和面板，不能让网络、音频或示例线程同时写屏 | §3；显示模块本身不加锁 |
| 第一轮：保护资源 | 保持 HDF、引脚、启动电平和复用配置 | §8 |
| 第二轮：优先级与反馈 | 报警 > 错误 > 业务文本 > 装饰；持续状态与限时事件分离 | §4；仅一个当前事件，无待播队列 |
| 第二轮：保留读数 | 分屏报警不全屏覆盖；文本模式不画形象 | §5，首行提示临时替换，不覆盖原始行缓存 |
| 第二轮：性能先测 | 标称节拍不是实测帧率 | §6、§7；先测单页，再叠加音频与 MQTT |

## 2. 现状与复用边界

### 2.1 仓库接入点

以下 C 源文件相对 `firmware/`。应用适配层的文本封装、显示模块的页刷新与厂商驱动是三个层次，不能混用两种画面来源。

| 位置 | 源码事实与接入约束 |
|---|---|
| `sensor_drv.h:13–15,57–60`、`sensor_drv.c:476–506` | 原 `oled_init` 调厂商初始化和清屏；`oled_show_line` 校验、截断/补齐 16 列后调 `OledShowString`，尚非新模块的文本接口 |
| `sensor_drv.c:511–553` | 统一初始化在 548 调 `oled_init`，I²C 打开失败可提前退出；首个显示 tick 之前需保证面板已初始化 |
| `stubs/oled.h:20–29` | 主机头已含 `OledWrByte`、定位与位图声明；测试内提供字节记录器，不需要真实 GPIO |
| `app_main.c:22–42` | `ColdChainEntry` 初始化监测、语音、MQTT 后进入监测循环，不应另建写屏线程 |
| `app_monitor.c:404–441` | 现按行缓存状态、温湿度、滤波温度与加速度、报警原因或倾角；接入新模块时需按模式先格式化，再逐行提交 |
| `app_monitor.c:447–494,521–579` | 声光与上报标志独立于绘图；开机四行是原业务逻辑，不是显示模块默认首帧 |
| `app_monitor.c:624–645`、`include/app_config.h:42–50,115–119` | 当前按键、分频采样、输出、离线日志与延时循环；基础 50 ms，标称采样 500 ms、上报 2 s |

### 2.2 厂商代码核对表

板端根目录 `device/board/newland/nlef407/liteos_m/drivers/oled/`，头文件为 `include/oled.h`（74 行）。

| 位置 | 接口或行为 | 取舍 |
|---|---|---|
| `oled.h:49–50,54` | 命令模式 0，数据模式 1；`void OledWrByte(uint8_t dat, uint8_t cmd)` | 只在所有者的页写入函数调用 |
| `oled.h:59,61–62,65` | `OledShowChar`、`OledShowString`；`void OledSetPos(uint8_t x, uint8_t y)`；`void OledDrawVerticalByte(uint8_t x, uint8_t y, uint8_t data)` | 不直接叠画 |
| `oled.h:66–69` | `void OledDrawBmp(uint8_t x0,uint8_t y0,uint8_t x1,uint8_t y1,uint8_t BMP[])`；另有直线、矩形、进度条 | 有现成绘图接口，但不承担合成 |
| `oled.c:20,46–76` | `oledBuf[8][128]`；数据模式同步写 `oledBuf[g_y][g_x]`，字节函数不加锁 | 应用帧是唯一构图依据，不回读厂商影子缓存 |
| `oled.c:78–85` | `OledSetPos` 低列用 `(x&0x0f)\|0x01`，强制置位使偶数列地址 +1；`OledClear` 另用 `0x02` | 不能把清屏常量当作已知物理补偿；不调用 `OledSetPos` |
| `oled.c:185–198` | `OledShowString` 加锁；x 为列，y 为起始页，8×16，x 每字加 8，x>120 换行，y>6 回卷 | 应用截断，不沿用回卷 |
| `oled.c:254–272` | `OledDrawBmp` 加锁，x 为列、y 为页，右下不含；外页内列，索引 `BMP[(page-y0)*(x1-x0)+x-x0]` | 仅备选：偶数 x0 同样偏移，且 `if(y>63) continue` 不保证 x1≤128、y1≤8 |
| `oled.c:276–324` | 直线接口按像素定位，覆盖写两字节 | 与逐像素保留邻位的目标冲突 |

`OledInit`、`OledClear` 自带锁，但锁不覆盖独立的 `OledWrByte` 序列。不能靠厂商 mutex 和另一个应用锁协调两条写路径。

## 3. 单一所有者和真实接口

### 3.1 显示管理器

`display.h:6–22` 声明如下。模式枚举以 SPLIT 为 0，TEXT 为 1。调用方传入毫秒时钟，不依赖隐藏的定时任务。

```c
typedef enum { DISPLAY_MODE_SPLIT = 0, DISPLAY_MODE_TEXT = 1 } display_mode_t;
void display_init(uint32_t now_ms);
void display_set_mode(display_mode_t m, uint32_t now_ms);
void display_set_lock_state(int lock_state, uint32_t now_ms);
void display_set_text_line(int line, const char *text);
void display_post_event(avatar_event_t ev, uint32_t now_ms, uint32_t duration_ms);
void display_tick(uint32_t now_ms);
int display_flush_page(int page);
int display_dirty_pages(void);
void display_get_fb(const oled_fb_t **out);
```

- `display.c:8–34` 静态保存发布帧 `g_fb`、合成帧 `g_frame`、形象、模式和四行文本。`display_init(now_ms)` 默认 SPLIT、布防、空文本、全 8 页脏，不初始化面板、不发字节。
- 仅合法且改变的模式标全脏；切换不清行缓存，`display_set_mode` 的时间参数当前未用。`display_set_lock_state` 只接受 0..2。
- `display_get_fb` 返回指向内部发布帧的只读指针，不复制；`display_dirty_pages` 返回页数而不是位掩码。不要跨任务持有可变画面的引用。
- `display_set_text_line`、状态和事件调用均为同步改内存，无成功回执、消息邮箱或锁。跨任务消息由上层串行交付，不能在 MQTT 回调直接调用写屏路径。

### 3.2 像素、图元和字形

`oled_fb.h:7–39` 中 `FB_WIDTH=128`、`FB_HEIGHT=64`、`FB_PAGES=8`。每个 `oled_fb_t` 有 `px[FB_PAGES][FB_WIDTH]` 和一个字节的 `dirty`。

```c
void fb_clear(oled_fb_t *fb);
void fb_mark_all_dirty(oled_fb_t *fb);
void fb_mark_page_dirty(oled_fb_t *fb, int page);
int fb_page_is_dirty(const oled_fb_t *fb, int page);
void fb_clear_dirty(oled_fb_t *fb, int page);

void fb_set_pixel(oled_fb_t *fb, int x, int y, int on);
int fb_get_pixel(const oled_fb_t *fb, int x, int y);
void fb_fill_rect(oled_fb_t *fb, int x, int y, int w, int h, int on);
void fb_fill_circle(oled_fb_t *fb, int cx, int cy, int r, int on);
void fb_fill_round_rect(oled_fb_t *fb, int x, int y, int w, int h, int r, int on);
void fb_line(oled_fb_t *fb, int x0, int y0, int x1, int y1, int on);
void fb_arc(oled_fb_t *fb, int cx, int cy, int r, int thickness,
            int start_deg, int end_deg, int on);
void fb_draw_char(oled_fb_t *fb, int x, int y, char c, int scale, int on);
void fb_draw_text(oled_fb_t *fb, int x, int y, const char *s, int scale, int on);
int fb_text_width(const char *s, int scale);
void fb_blit(oled_fb_t *dst, int dx, int dy, const oled_fb_t *src,
             int sx, int sy, int w, int h);
```

| 实现 | 关键语义 |
|---|---|
| `oled_fb.c:7–57` | 清空像素同时清空脏掩码。左上为原点，页 `y/8`，位 `y%8`，位 0 在顶；越界读 0、写忽略，合法写即标脏 |
| `oled_fb.c:59–179` | 矩形裁剪、圆与圆角矩形共用距离判定；负半径不画，圆角上限为短边减一再整除 2；直线裁掉屏外主轴步进 |
| `oled_fb.c:199–238` | 弧线自 +x 顺时针，传入起止角而非扫角；厚度向内，角差绝对值至少 360° 画环 |
| `font5x7.h:7–103`、`oled_fb.c:240–286` | `FONT5X7[95][5]` 覆盖 ASCII 0x20–0x7E。透明字形只改前景；无效字节不画像素但占一个步进；宽度不计末尾间隔 |
| `oled_fb.c:288–317` | `fb_blit` 在两幅帧缓冲间拷贝 0 和 1，同时裁剪源和目标，支持重叠自拷贝 |

### 3.3 形象

`avatar.h:6–27` 分离 `avatar_state_t` 与 `avatar_event_t`；`avatar_t` 保存当前状态、事件、截止时间，以及眨眼、事件抬眼、报警抖动、感叹号四个 Q8 缓动量（待机改为静止后不再保存呼吸、眼动、弹跳量）。

```c
void avatar_init(avatar_t *a, uint32_t now_ms);
void avatar_set_state(avatar_t *a, avatar_state_t st, uint32_t now_ms);
void avatar_post_event(avatar_t *a, avatar_event_t ev, uint32_t now_ms, uint32_t duration_ms);
void avatar_tick(avatar_t *a, uint32_t now_ms);
void avatar_render(const avatar_t *a, oled_fb_t *fb, int x0, int y0, int size);
```

`avatar.c:65–108` 以定点数逼近 `cur += (target-cur)*k`。50 ms 时常规系数为 64/256，快速分量乘三并限到 1；间隔达到 200 ms 直接跟上目标，不回放遗漏帧。只有 blink、eye_dy、shake、exclaim 四个量还在逐拍缓动，目标值均为离散状态（眨眼截止、事件有无、报警抖动相位）。

外观取自 [meowsora/bloub](https://github.com/meowsora/bloub) 的蓝色云朵：把官方 hero 图的云朵轮廓在 64×56 网格上逐行记录成左右列跨度（`avatar.c:193–204`，56 行），渲染时以 (32,32) 为中心按当前半宽/半高 `hw/hh` 最近邻重采样为横条填充（`cloud_body`，`avatar.c:220–242`）。眼睛是两枚 6×12 竖胶囊的镂空（左 (32,27)、右 (46,29)，随 `hw/hh` 缩放），眨眼时变为 8×2 横线，签收时改为 195°–345° 的 2 px 弯弧。报警感叹号镂空刻在云朵顶瓣的 10×14 框 (27,2)，嘴为 (38,44) 半径 4 的圆环；事件徽记画在右上角 (44,0) 的 20×13 挖空区，避免同云朵右瓣重叠。`avatar_render`（`avatar.c:244–285`）支持 64 或 128 的正方形视口并裁到物理边界；当前分屏只用左上角大小 64，TEXT 不调用绘制。

**2027-01-02 实板反馈后：待机姿态静止，不再连续重绘。** 旧版在布防待机做整朵云呼吸 ±2 px、眼球微动 ±2 px，签收后持续弹跳 0..4 px；每一次整数像素变化都改写全部 8 页，实板经 GPIO 位翻转重发整屏时呈自上而下的扫描感，用户要求去除。现在（`avatar_tick`，`avatar.c:72–108`）：布防待机与签收完成后都保持静止姿态，只有眨眼（随机 1.5–4.5 s 一次、持续 150 ms）、事件抬眼 ±1 px、事件徽记动画、报警抖动 ±2 px 和签收入场的一次性挤压还会改画面。云朵常态 59×53；签收入场 300 ms 内 63×49 → 55×57 → 59×53 后保持静止（`unlock_squash_q8`，`avatar.c:171–184`）；报警抖动 ±2 px，仍落在 `[0,64)` 内。`avatar_t` 不再保存呼吸/眼动/弹跳的 Q8 值（`avatar.h:15–27`）。

## 4. 状态、优先级和事件

基础状态沿用 `docs/API_CONTRACT.md:16–23`。显示不判定报警类型、不解锁，不以蜂鸣器是否静音推断报警结束。

| 优先级 | 触发 | 合成结果 |
|---|---|---|
| 1 报警 | `AVATAR_ALARM=1` | 两种模式的第 0 行强制 `ALARM!`；分屏左侧抖动、感叹号。保留第 1–3 行，报警原因需由业务层提供 |
| 2 错误 | `AVATAR_EV_ERROR` 未到期且无报警 | 第 0 行显示 `ERROR!`，分屏增加叹号标记；到期恢复最新缓存文字 |
| 3 业务文本 | `AVATAR_ARMED=0` 或 `AVATAR_UNLOCKED=2` | 四行文本；布防静止待机、只随机眨眼，签收 300 ms 入场挤压 + 弯月笑眼后静止 |
| 4 装饰 | 非错误的短事件 | 仅在分屏形象区显示徽记，不挤走文字 |

`display.c:63–86` 与 `avatar.c:33–63,72–108` 共同决定抢占和恢复：

1. 只有一个 `event`。同种活动事件重复投递不延期；允许的不同事件替换当前事件，不另存待播项。
2. `duration_ms` 由调用方决定，最长 `INT32_MAX` 毫秒；`AVATAR_EV_NONE` 显式取消。通过优先级过滤后，零时长也取消。
3. 进入报警清掉装饰，但保留错误。报警期间可以记录错误，装饰在报警或有效错误期间直接丢弃。解除后尚有效的错误可重新可见。
4. `avatar_tick` 在合成前处理到期，使用 32 位无符号差值跨回绕比较；切 TEXT 也继续计时。

`avatar.c:122–166` 的动作是小图标而非完整情节。事件触发属于上层策略，以下是接入约束，不代表业务端已经投递：

| 事件 | 实际图标 | 触发条件 |
|---|---|---|
| `AVATAR_EV_NET_REPORT` | 信封 | 发布接口成功，仅代表本地发布，不宣称 QoS 0 已到云 |
| `AVATAR_EV_LOADING` / `AVATAR_EV_MUSIC` | 三点 / 跳动音符 | 预缓冲与开始播放分开；点歌或切歌仅在实际开始后显示音符 |
| `AVATAR_EV_LED_TOGGLE` / `AVATAR_EV_FAN_TOGGLE` | 灯泡 / 星号 | 对应动作已应用；不是拉绳或跑动的逐帧动画 |
| `AVATAR_EV_BUZZER` | 双弧 | 一次短鸣开始，而非每个报警半周期 |

按 `docs/API_CONTRACT.md:94–106` 区分受理、执行和物理反馈。拒绝、超时、重复或过期命令不播成功动画。

## 5. 布局和页刷新

`display.c:43–61,88–109`：行号 0..3，非法行或空指针直接忽略。缓存最多 16 字节并追加 NUL。每次清合成帧再绘，不需空格覆盖旧尾。

| 模式 | 形象 | 文字坐标和容量 |
|---|---|---|
| `DISPLAY_MODE_SPLIT`（默认） | 左 64×64，即 x=0..63 | 右列 x=64..127，行槽 16 px，y=16×line+2；读数使用第 1、2 行槽（温度、湿度）居中 |
| `DISPLAY_MODE_TEXT` | 不绘制 | 4 行×16 字符，x=0，y=4+16×line，scale=1；不换行 |

分屏只由 `app_monitor.c` 写入两行：第 1 行槽 `温度`、第 2 行槽 `湿度`（其余槽清空），不显示倾角、正常或故障文字。`display_set_metric(line, label, value)` 的标签为 12×12 汉字，读数为同字号 12 px 的 DengXian 数字（`tools/gen_font_cn12.py` 生成 `font_cn12.h`，数字按基线对齐、不拉伸），字模只包含 `温 度 湿` 与 `0-9 % . - !`；汉字步进 12 px、数字 6 px、`.` 2 px、`-` 5 px，负值如 `-18.5` 仍能在 64 px 列内排下。TEXT 行仍按 5×7 字形、6 像素步进绘制；16 字符宽 95。TEXT 兼容行列数量，不是厂商 8×16 字库。
若保留旧开机文本，需显式选择 TEXT，随后再切 SPLIT，模块没有自动切换逻辑。报警和故障只改变左侧形象，不占用温湿度文字行。

### 5.1 脏页与列窗口判定

1. `display_tick` 先推进动画，再合成整帧；逐页比较 `g_frame.px` 和 `g_fb.px`，复制差异字节并记下该页变化列的最小列 `first` 和最大列 `last`（`display.c:135–158`）。
2. 比较前已带失效标记的页（`display_init`、`display_set_mode`、`display_set_text_line` 的行标记）按整页重发；这些标记不会被比较清除。行内容变化时标记 `2*line` 和 `2*line+1`，即使变化位于分屏被裁掉的后缀也可能触发整页重发。
3. 没有失效标记、只由比较发现差异的页，只重发 `[first, last]` 列窗口（`flush_window`，`display.c:114–124`）；每页一次。页面从 0 到 7 顺序遍历，当前 tick 发完所有脏页和窗口，无分帧预算。
4. 静态不变且无显式失效时零写入，仍发生合成与比较。2027-01-02 待机静止化以后，常态下只有眨眼、事件（抬眼 + 徽记）和报警抖动会产生流量。

### 5.2 页命令与列窗口

`display.c:126–133` 的 `display_flush_page` 可强制刷新干净页，非法页返回 0。始终从 x=0 发整页，返回 128 个数据字节，不含三个命令字节。

```c
OledWrByte((uint8_t)(0xb0 | page), 0);
OledWrByte(0x10, 0);
OledWrByte(0x00, 0);
for (int x = 0; x < FB_WIDTH; ++x) {
    OledWrByte(g_fb.px[page][x], 1);
}
fb_clear_dirty(&g_fb, page);
```

列窗口 `flush_window`（`display.c:114–124`）走同一字节通道，只把列指针起始换成 `first`，随后发 `last-first+1` 个数据字节：

```c
OledWrByte((uint8_t)(0xb0 | page), 0);
OledWrByte((uint8_t)(0x10 | ((first >> 4) & 0x0f)), 0);
OledWrByte((uint8_t)(0x00 | (first & 0x0f)), 0);
for (int x = first; x <= last; ++x) {
    OledWrByte(g_fb.px[page][x], 1);
}
```

高列只有 3 位（0x10..0x70）、低列 4 位，与整页命令的 `0x10`/`0x00` 编码一致；窗口只依赖列指针起始值，不依赖上一窗口从哪里结束。主机桩按「3 个命令字节 + 若干数据字节」逐段解码并回放整屏核对（`host_test/test_display.c:308–348`）。

刷新只用 `OledWrByte` 自写页 / 高列 / 低列命令，不使用 `OledSetPos` 或 `OledDrawBmp`。低列 `(x&0x0f)|0x01` 使偶列地址 +1，不能据此推导实屏固定偏移。

## 6. 刷新节奏及性能（**UNTESTED**）

模块不自限频。接入目标是 `app_monitor_task` 每次循环在 `monitor_outputs` 后调用一次 `display_tick`，而非每个 500 ms 采样周期才调。
`APP_TICK_MS=50` 时理论上限 20 FPS；当前工作后延时，实际间隔还含采样和刷新时间。20–30 FPS 未实测，30 FPS 需要改变调度，不能承诺。
用单调 32 位毫秒时间驱动动画，跨回绕计算时间差。每页 3 命令 + 128 数据，全屏 1048 字节，两份帧缓冲各 1025 字节（含脏掩码）。

**2027-01-02 扫描感整改后的主机桩流量（仅主机模拟，不是实板测量）**

- 布防待机 30 s（600 拍）：首帧整屏 1 次 1048 B，之后仅 11 次眨眼，每次 2 拍、每拍 3 个页窗口（页 2/3/4）共 67 B；其余拍零写入。旧版同状态 10 s 内约 20 次整屏重写 + 41 次三页眼动重写。
- 签收入场挤压结束（1 s 后）的 10 s：零写入。
- `test_animation_traffic` 200 拍（布防 80 → 报警 60 → 签收 60）：`idle=133 partial=2 full=65 pages=526 bytes=68906`；65 次整屏里 60 次是报警抖动（每拍 ±2 px 改整朵云）。旧版为 `idle=100 partial=16 full=84 pages=720 bytes=94320`。
- `test_priority` 100 拍混排：`bytes=14843`（旧版 57378）。

- 单页 128 B 数据 + 3 B 命令，每字节 8 位 GPIO 翻转传输。估算 `T页≈131×(8×T位+T字节固定)+T页固定`，T位含数据与时钟边沿；列窗口只发 `3+(last-first+1)` 字节，略省 `T页`。
- `T帧≈T合成+T比较+脏页数×T页`；全刷 8 页即 1048 B。帧和已发副本各 1024 B，另计位图、状态与消息。
- 先显示四角、奇偶竖线及页 0/7 边界，核对 x=0、1、126、127，无丢列或回卷；核对厂商影子索引始终在界内。
- 另核对列窗口：眨眼（页 2/3/4 各自的小窗口）和徽记刷新后，窗口两侧列无错位、无残影；若窗口起址在实屏有偏移，退回整页 `display_flush_page` 路径。
- 关闭装饰后重复单页写，记录多次总时长与次数；用高分辨率计时或逻辑分析仪测短周期，再测 1/4/8 脏页和零变化帧。
- 依次开启动画（眨眼/事件/报警）、MQTT 周期上报、音频流，注入报警；记录有效帧率、采样间隔偏差、报警到可见时延、欠载计数及 P95/最大值。

若刷新影响采样，优先降装饰更新频率，再评估分批刷新。现实现没有自动降帧或页调度器。

## 7. 主机覆盖与构建

`firmware/host_test/test_display.c` 的现有断言如下；这里列的是检查内容，不是本轮执行报告。

| 行号 | 检查 |
|---|---|
| 59–179 | 图元边界、哨兵、脏页、重叠拷贝、字形和缩放 |
| 181–275 | 动画缓动、待机静止（布防眨眼之间、签收挤压后两帧逐字节相同）、事件替换和过期、时钟回绕、64/128 视口裁剪 |
| 277–417 | 记录并回放页命令与数据（整页或列窗口，3 个命令字节 + 若干数据字节），重建整屏，检查首帧、零写、强刷、截断和模式切换 |
| 419–462 | 报警和错误覆盖后恢复最新文字，连续 100 tick 按字节重建并检查局刷 |
| 464–607 | 眨眼间隔；报警镂空感叹号只改 10×14 字形框、500 ms 翻转与回归；签收挤压 63×49 → 55×57 → 59×53；200 拍局刷按页对齐与列窗口流量统计 |

`docs/ACCEPTANCE.md:60–64,87–91`：D1/D2 还需留存边界读数对照帧与状态序列；D3 实板走 A2、A5、A6，保留视频及串口时间戳。
`firmware/BUILD.gn:7–23` 当前 7 个源文件未列 `display.c`、`avatar.c`、`oled_fb.c`。接入时需显式登记，板端用厂商头，不把主机 stub 编入固件。
整机编译仅走 `ssh opi '~/ohos-nlef407/build.sh'`；单独保留显示主机测试退出码和计数，不能用整机链接成功替代。

## 8. 风险和未决项

1. 低列 `|0x01` 是厂商实现问题；控制器物理列偏移、首末列效果 **UNTESTED**。不得先验添加 +1/+2。
2. 直接发命令不保证同步厂商内部游标。联调前核清 `g_x/g_y` 更新及连续页写边界；若可能越界，停止启用该路径，不混用两种定位。
3. `docs/HARDWARE_CONSTRAINTS.md:62–72,121–126`、`board-workspace/specs/conflicts.md:8`：PB2/D/C 复用 BOOT1，PB0 时钟、PB1 复位预留；保护启动电平，不改 HDF、引脚或上下拉。
4. 并发音频/MQTT 的采样延迟、可读性及掉帧 **UNTESTED**。若预算不足，优先保留报警与 TEXT 读数，关装饰，不改采样和报警周期。
5. 列窗口（`flush_window`）的起始列命令与整页一样自写 `0x10|high`/`0x00|low`，主机桩已逐字节回放核对；实屏窗口位置正确性 **UNTESTED**（2027-01-02 已烧录待看实物）。若实屏出现错列/残影，将 `display_tick` 的窗口分支改回 `display_flush_page(page)` 即可恢复整页刷新。
6. 报警状态仍按每拍 ±2 px 抖动整朵云（20 FPS 整屏重写），这是告警态的刻意效果；待机/签收已无整屏刷新。若后续要求报警态也静止，可改为只闪感叹号与嘴部。
