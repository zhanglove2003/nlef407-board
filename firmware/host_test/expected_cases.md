# 算法数值用例表（Python 参考实现自动生成）

> 由 `python tools/algo_ref.py --out firmware/host_test/expected_cases.md` 生成；
> 与 `firmware/algo/algo_core.c`、`firmware/algo/aliyun_auth.c` 使用同一组输入与同一套公式。
> 主机侧 C 自检程序 `firmware/host_test/test_algo.c` 以 1e-6 误差逐项比对下表数值。

## 1. N=5 滑动平均滤波（输入温度序列，单位 ℃）

| 步 | 输入 raw | 窗口样本数 | 输出 filtered |
|---:|---:|---:|---:|
| 1 | 25.00 | 1 | 25.000000 |
| 2 | 26.50 | 2 | 25.750000 |
| 3 | 24.80 | 3 | 25.433333 |
| 4 | 30.20 | 4 | 26.625000 |
| 5 | 22.00 | 5 | 25.700000 |
| 6 | 25.00 | 5 | 25.700000 |
| 7 | 24.00 | 5 | 25.200000 |
| 8 | 40.00 | 5 | 28.240000 |
| 9 | 24.50 | 5 | 27.100000 |
| 10 | 24.50 | 5 | 27.600000 |

## 2. 三轴加速度 → 合加速度 / pitch / roll / tilt_angle（单位 g、°）

| 用例 | ax | ay | az | accel_g | pitch | roll | tilt_angle | 撞击(>2.2或<0.3) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 水平静止 | 0.0000 | 0.0000 | 1.0000 | 1.000000 | 0.0000 | 0.0000 | 0.0000 | 0 |
| 绕Y前倾30° | 0.5000 | 0.0000 | 0.8660 | 1.000000 | 30.0000 | 0.0000 | 30.0000 | 0 |
| 绕X侧倾-30° | 0.0000 | -0.5000 | 0.8660 | 1.000000 | 0.0000 | -30.0000 | 30.0000 | 0 |
| 三轴合成 | 0.3000 | 0.4000 | 0.8000 | 0.943398 | 18.5420 | 25.0873 | 25.0873 | 0 |
| 向上撞击2.6g | 0.0000 | 0.0000 | 2.6000 | 2.600000 | 0.0000 | 0.0000 | 0.0000 | 1 |
| 失重0.2g | 0.0000 | 0.0000 | 0.2000 | 0.200000 | 0.0000 | 0.0000 | 0.0000 | 1 |
| 边界2.2g | 0.0000 | 0.0000 | 2.2000 | 2.200000 | 0.0000 | 0.0000 | 0.0000 | 0 |
| 45°倾斜 | 0.7071 | 0.0000 | 0.7071 | 1.000000 | 45.0000 | 0.0000 | 45.0000 | 0 |

## 3. 倾斜连续越界判定（tilt_max=35.0°，连续 3 次确认）

| 序号 | tilt_angle | 连续越界计数 | 确认倾倒 |
|---:|---:|---:|---:|
| 1 | 20.0 | 0 | 0 |
| 2 | 40.0 | 1 | 0 |
| 3 | 40.0 | 2 | 0 |
| 4 | 36.0 | 3 | 1 |
| 5 | 35.0 | 0 | 0 |
| 6 | 40.0 | 1 | 0 |
| 7 | 40.0 | 2 | 0 |
| 8 | 40.0 | 3 | 1 |
| 9 | 10.0 | 0 | 0 |

## 4. 告警类型判定（优先级：撞击4 > 倾倒3 > 温度1 > 湿度2 > 无0）

| 用例 | temp_filtered | humidity | tilt_confirmed | accel_g | alarm_type |
|---|---:|---:|---:|---:|---:|
| 正常25C | 25.00 | 50.0 | 0 | 1.00 | 0 |
| 温度下限边界2.0 | 2.00 | 50.0 | 0 | 1.00 | 0 |
| 温度上限边界30.0 | 30.00 | 50.0 | 0 | 1.00 | 0 |
| 温度过低1.9 | 1.90 | 50.0 | 0 | 1.00 | 1 |
| 温度过高30.1 | 30.10 | 50.0 | 0 | 1.00 | 1 |
| 湿度过低19.9 | 25.00 | 19.9 | 0 | 1.00 | 2 |
| 撞击>2.2g | 25.00 | 50.0 | 0 | 2.30 | 4 |
| 失重<0.3g | 25.00 | 50.0 | 0 | 0.25 | 4 |
| 倾倒确认 | 25.00 | 50.0 | 1 | 1.00 | 3 |
| 温度+倾倒(倾倒优先) | 35.00 | 50.0 | 1 | 1.00 | 3 |
| 温度+湿度(温度优先) | 35.00 | 10.0 | 0 | 1.00 | 1 |
| 撞击+倾倒(撞击优先) | 35.00 | 10.0 | 1 | 2.50 | 4 |

## 5. 阿里云 MQTT 鉴权自检（占位三元组，非真实密钥）

- SHA256("abc") = `ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad`
- HMAC-SHA256(key="Jefe", msg="what do ya want for nothing?") = `5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843`
- 占位三元组：pk=`a1TESTKEY000` dn=`coldchain_test01` ts=`2524608000000` region=`cn-shanghai`
- 签名原文 content = `clientIdcoldchain_test01|securemode=3,signmethod=hmacsha256,timestamp=2524608000000|deviceNamecoldchain_test01productKeya1TESTKEY000timestamp2524608000000`
- clientId = `coldchain_test01|securemode=3,signmethod=hmacsha256,timestamp=2524608000000|`
- username = `coldchain_test01&a1TESTKEY000`
- password(HMAC-SHA256) = `8895f98d2594e6501455371e9ad5af31efd186c66c26027922a83252b3ba1c40`
- mqttHost = `a1TESTKEY000.iot-as-mqtt.cn-shanghai.aliyuncs.com`


## 6. 主机侧 C 自检编译运行实测输出

> 编译环境：Ubuntu 22.04 云主机 gcc 11.4.0（gcc -std=c99 -Wall -Wextra -O0 -I../algo test_algo.c ../algo/algo_core.c ../algo/aliyun_auth.c -lm -o test_algo），本机 Windows 无 C 编译器故在 Linux 云主机完成编译运行；同一份源码。

```text
==== coldchain algo host_test (algo_core.h ALGO_FILTER_N=5) ====

== 1. N=5 moving average ==
  step  1 raw=25.00 count=1 filtered=25.000000
  [PASS] movavg[1] filtered           got=25.000000 exp=25.000000
  [PASS] movavg[1] count              got=1 exp=1
  step  2 raw=26.50 count=2 filtered=25.750000
  [PASS] movavg[2] filtered           got=25.750000 exp=25.750000
  [PASS] movavg[2] count              got=2 exp=2
  step  3 raw=24.80 count=3 filtered=25.433333
  [PASS] movavg[3] filtered           got=25.433333 exp=25.433333
  [PASS] movavg[3] count              got=3 exp=3
  step  4 raw=30.20 count=4 filtered=26.625000
  [PASS] movavg[4] filtered           got=26.625000 exp=26.625000
  [PASS] movavg[4] count              got=4 exp=4
  step  5 raw=22.00 count=5 filtered=25.700000
  [PASS] movavg[5] filtered           got=25.700000 exp=25.700000
  [PASS] movavg[5] count              got=5 exp=5
  step  6 raw=25.00 count=5 filtered=25.700000
  [PASS] movavg[6] filtered           got=25.700000 exp=25.700000
  [PASS] movavg[6] count              got=5 exp=5
  step  7 raw=24.00 count=5 filtered=25.200000
  [PASS] movavg[7] filtered           got=25.200000 exp=25.200000
  [PASS] movavg[7] count              got=5 exp=5
  step  8 raw=40.00 count=5 filtered=28.240000
  [PASS] movavg[8] filtered           got=28.240000 exp=28.240000
  [PASS] movavg[8] count              got=5 exp=5
  step  9 raw=24.50 count=5 filtered=27.100000
  [PASS] movavg[9] filtered           got=27.100000 exp=27.100000
  [PASS] movavg[9] count              got=5 exp=5
  step 10 raw=24.50 count=5 filtered=27.600000
  [PASS] movavg[10] filtered          got=27.600000 exp=27.600000
  [PASS] movavg[10] count             got=5 exp=5

== 2. accel metrics ==
  level          accel=1.000000 pitch=0.0000 roll=0.0000 tilt=0.0000 impact=0
  [PASS] level accel_g                got=1.000000 exp=1.000000
  [PASS] level pitch                  got=0.000000 exp=0.000000
  [PASS] level roll                   got=0.000000 exp=0.000000
  [PASS] level tilt_angle             got=0.000000 exp=0.000000
  [PASS] level impact                 got=0 exp=0
  pitch+30       accel=1.000000 pitch=30.0000 roll=0.0000 tilt=30.0000 impact=0
  [PASS] pitch+30 accel_g             got=1.000000 exp=1.000000
  [PASS] pitch+30 pitch               got=30.000000 exp=30.000000
  [PASS] pitch+30 roll                got=0.000000 exp=0.000000
  [PASS] pitch+30 tilt_angle          got=30.000000 exp=30.000000
  [PASS] pitch+30 impact              got=0 exp=0
  roll-30        accel=1.000000 pitch=0.0000 roll=-30.0000 tilt=30.0000 impact=0
  [PASS] roll-30 accel_g              got=1.000000 exp=1.000000
  [PASS] roll-30 pitch                got=0.000000 exp=0.000000
  [PASS] roll-30 roll                 got=-30.000000 exp=-30.000000
  [PASS] roll-30 tilt_angle           got=30.000000 exp=30.000000
  [PASS] roll-30 impact               got=0 exp=0
  3-axis         accel=0.943398 pitch=18.5420 roll=25.0873 tilt=25.0873 impact=0
  [PASS] 3-axis accel_g               got=0.943398 exp=0.943398
  [PASS] 3-axis pitch                 got=18.541978 exp=18.542000
  [PASS] 3-axis roll                  got=25.087329 exp=25.087300
  [PASS] 3-axis tilt_angle            got=25.087329 exp=25.087300
  [PASS] 3-axis impact                got=0 exp=0
  impact 2.6g    accel=2.600000 pitch=0.0000 roll=0.0000 tilt=0.0000 impact=1
  [PASS] impact 2.6g accel_g          got=2.600000 exp=2.600000
  [PASS] impact 2.6g pitch            got=0.000000 exp=0.000000
  [PASS] impact 2.6g roll             got=0.000000 exp=0.000000
  [PASS] impact 2.6g tilt_angle       got=0.000000 exp=0.000000
  [PASS] impact 2.6g impact           got=1 exp=1
  freefall 0.2g  accel=0.200000 pitch=0.0000 roll=0.0000 tilt=0.0000 impact=1
  [PASS] freefall 0.2g accel_g        got=0.200000 exp=0.200000
  [PASS] freefall 0.2g pitch          got=0.000000 exp=0.000000
  [PASS] freefall 0.2g roll           got=0.000000 exp=0.000000
  [PASS] freefall 0.2g tilt_angle     got=0.000000 exp=0.000000
  [PASS] freefall 0.2g impact         got=1 exp=1
  edge 2.2g      accel=2.200000 pitch=0.0000 roll=0.0000 tilt=0.0000 impact=0
  [PASS] edge 2.2g accel_g            got=2.200000 exp=2.200000
  [PASS] edge 2.2g pitch              got=0.000000 exp=0.000000
  [PASS] edge 2.2g roll               got=0.000000 exp=0.000000
  [PASS] edge 2.2g tilt_angle         got=0.000000 exp=0.000000
  [PASS] edge 2.2g impact             got=0 exp=0
  tilt45         accel=1.000000 pitch=45.0000 roll=0.0000 tilt=45.0000 impact=0
  [PASS] tilt45 accel_g               got=1.000000 exp=1.000000
  [PASS] tilt45 pitch                 got=45.000000 exp=45.000000
  [PASS] tilt45 roll                  got=0.000000 exp=0.000000
  [PASS] tilt45 tilt_angle            got=45.000000 exp=45.000000
  [PASS] tilt45 impact                got=0 exp=0

== 3. tilt consecutive over-count (tilt_max=35, confirm=3) ==
  step 1 tilt=20.0 over_count=0 confirmed=0
  [PASS] tilt step 1                  got=0 exp=0
  step 2 tilt=40.0 over_count=1 confirmed=0
  [PASS] tilt step 2                  got=0 exp=0
  step 3 tilt=40.0 over_count=2 confirmed=0
  [PASS] tilt step 3                  got=0 exp=0
  step 4 tilt=36.0 over_count=3 confirmed=1
  [PASS] tilt step 4                  got=1 exp=1
  step 5 tilt=35.0 over_count=0 confirmed=0
  [PASS] tilt step 5                  got=0 exp=0
  step 6 tilt=40.0 over_count=1 confirmed=0
  [PASS] tilt step 6                  got=0 exp=0
  step 7 tilt=40.0 over_count=2 confirmed=0
  [PASS] tilt step 7                  got=0 exp=0
  step 8 tilt=40.0 over_count=3 confirmed=1
  [PASS] tilt step 8                  got=1 exp=1
  step 9 tilt=10.0 over_count=0 confirmed=0
  [PASS] tilt step 9                  got=0 exp=0

== 4. alarm classification priority ==
  normal 25C               alarm_type=0
  [PASS] normal 25C                   got=0 exp=0
  temp low edge 2.0        alarm_type=0
  [PASS] temp low edge 2.0            got=0 exp=0
  temp high edge 30.0      alarm_type=0
  [PASS] temp high edge 30.0          got=0 exp=0
  temp low 1.9             alarm_type=1
  [PASS] temp low 1.9                 got=1 exp=1
  temp high 30.1           alarm_type=1
  [PASS] temp high 30.1               got=1 exp=1
  humi low 19.9            alarm_type=2
  [PASS] humi low 19.9                got=2 exp=2
  impact 2.3g              alarm_type=4
  [PASS] impact 2.3g                  got=4 exp=4
  freefall 0.25g           alarm_type=4
  [PASS] freefall 0.25g               got=4 exp=4
  tilt confirmed           alarm_type=3
  [PASS] tilt confirmed               got=3 exp=3
  temp+tilt -> tilt        alarm_type=3
  [PASS] temp+tilt -> tilt            got=3 exp=3
  temp+humi -> temp        alarm_type=1
  [PASS] temp+humi -> temp            got=1 exp=1
  impact+tilt -> impact    alarm_type=4
  [PASS] impact+tilt -> impact        got=4 exp=4

== 5. SHA-256 / HMAC-SHA256 / Aliyun auth (dummy triples) ==
  [PASS] sha256(abc)                  len=64
  [PASS] hmac rfc4231 tc2             len=64
  [PASS] aliyun_build_mqtt_auth ret   got=0 exp=0
  [PASS] clientId                     len=76
  [PASS] username                     len=29
  [PASS] password                     len=64
  [PASS] mqttHost                     len=49

==== SUMMARY: PASS=88 FAIL=0 ====
```

