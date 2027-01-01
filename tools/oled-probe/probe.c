/* OLED-01. No HAL, OS, interrupts, serial I/O, flash or heap. */
#include <stdint.h>

enum { TOP, MIDDLE, BOTTOM, STRIPES, CHECK_A, CHECK_B, BLACK };
enum { B = 1, C = 2, F = 5, CLK = 0, DC = 2, CS = 13, DIN = 11 };
enum { START = 0x0100, DARK = 0x0200, LIT = 0x0300, DONE = 0x600d,
       CLOCK_ERROR = 0xe001, TIMER_ERROR = 0xe002 };

#ifdef HOST_TRACE
/* The same SPI sender and sequencer feed a pin-level decoder on opi. */
#include <stdio.h>
#include <stdlib.h>
static unsigned waits;
static void status(unsigned value) { printf("S %x\n", value); }
static void pin(unsigned bank, unsigned bit, unsigned high)
{
    printf("P %u %u %u\n", bank, bit, high);
}
static int wait_ms(unsigned ms)
{
    printf("W %u\n", ms);
    ++waits;
    return !(getenv("FAIL_TIMER") && waits == 2);
}
static int clock_init(void) { return !getenv("FAIL_CLOCK"); }
static void gpio_init(void) { puts("G"); }
static void timer_stop(void) { puts("T"); }
#else
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define RCC_CR     REG(0x40023800u)
#define RCC_CFGR   REG(0x40023808u)
#define RCC_AHB1   REG(0x40023830u)
#define GPIO(b,off) REG(0x40020000u + (b)*0x400u + (off))
#define ST_CTRL    REG(0xe000e010u)
#define ST_LOAD    REG(0xe000e014u)
#define ST_VAL     REG(0xe000e018u)
extern volatile uint32_t __status;

static void status(unsigned value) { __status = value; }
static int clock_init(void)
{
    /* Use internal 16 MHz HSI. Change the AHB divider only after switching. */
    RCC_CR |= 1u;
    for (unsigned n = 1000000; !(RCC_CR & 2u); --n)
        if (!n) return 0;
    RCC_CFGR &= ~3u;
    for (unsigned n = 1000000; RCC_CFGR & 12u; --n)
        if (!n) return 0;
    RCC_CFGR &= ~0xf0u;
    return (RCC_CFGR & 0xffu) == 0;
}
static void timer_stop(void) { ST_CTRL = 0; }
static int wait_ms(unsigned ms)
{
    ST_LOAD = 16000u - 1u;
    ST_VAL = 0;
    ST_CTRL = 5u;                /* HCLK, no IRQ */
    while (ms--) {
        for (unsigned n = 50000; !(ST_CTRL & (1u << 16)); --n)
            if (!n) { timer_stop(); return 0; }
    }
    timer_stop();
    return 1;
}
static inline void pin(unsigned bank, unsigned bit, unsigned high)
{
    GPIO(bank, 0x18u) = 1u << (bit + (high ? 0u : 16u));
    __asm volatile ("nop; nop; nop; nop" ::: "memory");
}
static void output(unsigned bank, unsigned bit, unsigned idle)
{
    uint32_t pos = bit * 2u, mask = 3u << pos;
    pin(bank, bit, idle);                       /* preload before enabling */
    GPIO(bank, 0x04u) &= ~(1u << bit);          /* push-pull */
    GPIO(bank, 0x08u) &= ~mask;                 /* low slew, incl. PC13 */
    GPIO(bank, 0x0cu) &= ~mask;                 /* no pulls */
    GPIO(bank, 0x00u) = (GPIO(bank, 0x00u) & ~mask) | (1u << pos);
}
static void gpio_init(void)
{
    RCC_AHB1 |= (1u << B) | (1u << C) | (1u << F);
    (void)RCC_AHB1;
    output(C, CS, 1);
    output(B, DC, 1);
    output(B, CLK, 1);
    output(F, DIN, 0);
}
#endif

static void send_byte(unsigned data, uint8_t v)
{
    pin(B, DC, data);
    pin(C, CS, 0);
    for (unsigned mask = 128; mask; mask >>= 1) {
        pin(B, CLK, 0);
        pin(F, DIN, (v & mask) != 0);
        pin(B, CLK, 1);
    }
    pin(C, CS, 1);
    pin(B, DC, 1);
}
static void cmd(uint8_t v) { send_byte(0, v); }

#ifndef HOST_TRACE
/* Best effort on exceptions while lit. The CPU must still be executing. */
void emergency_off(void)
{
    if ((__status & 0xff00u) == LIT) {
        pin(C, CS, 1);
        cmd(0xae);
    }
}
#endif

/* Bit 0 is the top row of each page. All lit bits get the same drive. */
static uint8_t column(unsigned pattern, unsigned page, unsigned x)
{
    if (pattern <= BOTTOM) {
        if (x < 24 || x >= 104) return 0;
        if (page == 3 * pattern) return 0xf0;
        if (page == 3 * pattern + 1) return 0x0f;
    } else if (pattern == STRIPES) {
        return ((x & 31u) >= 12 && (x & 31u) < 20) ? 0xff : 0;
    } else if (pattern == CHECK_A || pattern == CHECK_B) {
        return (((x >> 3) ^ page ^ (pattern - CHECK_A)) & 1) ? 0xff : 0;
    }
    return 0;
}
static void paint(unsigned pattern)
{
    for (unsigned page = 0; page < 8; ++page) {
        cmd(0xb0u + page);
        cmd(0x02); cmd(0x10);                   /* vendor OledClear origin */
        for (unsigned x = 0; x < 128; ++x)
            send_byte(1, column(pattern, page, x));
    }
}
void probe(void)
{
    static const uint8_t setup[] = {
        0xae,0x02,0x10,0x40,0x81,0x48,0xa1,0xc8,0xa6,0xa8,0x3f,0xd3,
        0x00,0xd5,0x80,0xd9,0xf1,0xda,0x12,0xdb,0x40,0x20,0x02,0x8d,
        0x14,0xa4,0xa6
    };
    status(START);
    if (!clock_init()) { status(CLOCK_ERROR); return; }
    gpio_init();
    if (!wait_ms(150)) { cmd(0xae); status(TIMER_ERROR); return; }
    for (unsigned i = 0; i < sizeof setup; ++i) cmd(setup[i]);
    paint(BLACK);
    unsigned result = TIMER_ERROR;
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (unsigned frame = TOP; frame <= BLACK; ++frame) {
            unsigned id = 16 * pass + frame;
            paint(frame);                       /* display is OFF */
            status(LIT + id);
            cmd(0xaf);
            int ok = wait_ms(900);
            cmd(0xae);
            if (!ok) goto finish;
            status(DARK + id);
            if (!wait_ms(1300)) goto finish;
        }
    }
    result = DONE;
finish:
    paint(BLACK);
    cmd(0x8d); cmd(0x10); cmd(0xae);
    timer_stop();
    status(result);
}
#ifdef HOST_TRACE
int main(void) { probe(); return 0; }
#endif
