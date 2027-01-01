/*
 * device_triples.example.h — 阿里云 IoT 三元组模板（仅占位，不含真实密钥）
 *
 * 真实文件 firmware/device_triples.h 由 tools/gen_device_config.py 从
 * cloud/aliyun_env.json 自动生成，已被 .gitignore 忽略，禁止提交到仓库。
 * 若 software 目录暂未生成 device_triples.h，iot_mqtt.c 会自动回退包含本模板，
 * 仅用于保证工程可编译，连接阿里云会鉴权失败。
 *
 * 生成方式（在工程根目录执行）：
 *   python tools/gen_device_config.py
 * 或手工复制本文件为 device_triples.h 并填入现场三元组。
 */
#ifndef DEVICE_TRIPLES_H
#define DEVICE_TRIPLES_H

#define ALIYUN_PRODUCT_KEY   "YOUR_PRODUCT_KEY"     /* 阿里云物联网平台 ProductKey，如 a1xxxxxxxxx */
#define ALIYUN_DEVICE_NAME   "coldchain_device_01"  /* 设备名称 DeviceName（建议 <= 16 字符，主题长度受限） */
#define ALIYUN_DEVICE_SECRET "YOUR_DEVICE_SECRET"   /* 设备密钥 DeviceSecret，勿入库、勿外传 */
#define ALIYUN_REGION_ID     "cn-shanghai"          /* 地域 ID，如 cn-shanghai / cn-hangzhou */

#endif /* DEVICE_TRIPLES_H */