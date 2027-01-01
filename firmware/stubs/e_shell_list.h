/*
 * firmware/stubs/e_shell_list.h — 主机侧语法检查用最小 stub
 * 真实文件：device/board/newland/nlef407/example/A0_e_shell_list/e_shell_list.h
 * 已核对真实 struct E_SHELL_T 字段与 E_SHELL_STACK_SIZE；ohos_init.h 的 APP_FEATURE_INIT
 * 在 stub 中简化为 constructor 注册。
 */
#ifndef E_SHELL_LIST_H
#define E_SHELL_LIST_H

#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include "cmsis_os2.h"

#define SC_MAX_SIZE 16
#define DE_MAX_SIZE (SC_MAX_SIZE * 4)
#define E_SHELL_STACK_SIZE (64 * 1024)

typedef void (*E_CMD_TTASK)(void);
typedef void (*E_CMD_ETASK)(void);

struct E_SHELL_T {
    osThreadId_t threadId;
    bool isNoBlock;
    bool isAutoRun;
    uint16_t stackSize;
    E_CMD_TTASK entryTask;
    E_CMD_ETASK exitTask;
    char shellCmd[SC_MAX_SIZE];
    char describe[DE_MAX_SIZE];
    struct E_SHELL_T *next;
};

void AddNewExampleShellCmd(struct E_SHELL_T *newTask);

/* 对应 commonlibrary/utils_lite/include/ohos_init.h 的 APP_FEATURE_INIT(func) */
#ifndef APP_FEATURE_INIT
#define APP_FEATURE_INIT(func)                                     \
    static void __attribute__((constructor, used)) __init_##func(void) \
    {                                                              \
        func();                                                    \
    }
#endif

#endif /* E_SHELL_LIST_H */