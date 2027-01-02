#ifndef TEST_PROV_SHELL_H
#define TEST_PROV_SHELL_H
#define E_SHELL_STACK_SIZE 4096
#define APP_FEATURE_INIT(fn) void (*host_registration)(void) = fn
struct E_SHELL_T {
    char shellCmd[64], describe[96];
    void (*entryTask)(void), (*exitTask)(void);
    int stackSize, isAutoRun, isNoBlock;
};
static inline void AddNewExampleShellCmd(struct E_SHELL_T *task) { (void)task; }
#endif
