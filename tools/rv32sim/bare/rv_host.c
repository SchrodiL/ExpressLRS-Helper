/*
 * Minimal bare-metal host glue for rv32sim:
 *   - newlib system-call stubs (heap via _sbrk, console -> 0x10000000)
 *   - three main modes selected at compile time:
 *       default:        setjmp/longjmp js_yield; main() boots the real UI, runs
 *                       to RV_RUN_MS, then ebreak (static snapshot ELF)
 *       RV_SIMPLE_MAIN: main() calls rv_fragment_main() (drawing fragment ELF)
 *       RV_INTERACTIVE: main() does NOT boot; rv_step(deadline_ms) wraps
 *                       sim_run() in setjmp/longjmp so JS can step the firmware
 *                       through callFunction() with a fresh stack per call.
 *
 * This file is part of tools/rv32sim and does not modify the firmware or the
 * existing wasm simulator sources.
 */
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <setjmp.h>
#include <sys/stat.h>

extern char __heap_start;
extern char __heap_limit;

static char *s_brk;

void *_sbrk(ptrdiff_t inc)
{
    if (s_brk == NULL) {
        s_brk = &__heap_start;
    }
    char *old = s_brk;
    if (inc > 0 && (old + inc) > &__heap_limit) {
        errno = ENOMEM;
        return (void *)-1;
    }
    if (inc < 0 && (old + inc) < &__heap_start) {
        errno = EINVAL;
        return (void *)-1;
    }
    s_brk += inc;
    return old;
}

/* This newlib build expects __getreent() from a libgloss crt0 we do not link.
 * The NULL-returning implementation matches what the toolchain's link stub
 * provided; the paths used here (snprintf, malloc/calloc in the UI) work. */
struct _reent *__getreent(void) { return (struct _reent *)0; }

static volatile uint32_t *const RV_UART = (volatile uint32_t *)0x10000000u;

int _write(int fd, const void *buf, size_t n)
{
    const char *p = (const char *)buf;
    if (fd == 1 || fd == 2) {
        for (size_t i = 0; i < n; i++) {
            *RV_UART = (uint8_t)p[i];
        }
    }
    return (int)n;
}
int _read(int fd, void *buf, size_t n) { (void)fd; (void)buf; (void)n; return 0; }
int _close(int fd) { (void)fd; return -1; }
int _fstat(int fd, struct stat *st) { (void)fd; st->st_mode = S_IFCHR; return 0; }
int _isatty(int fd) { (void)fd; return 1; }
int _lseek(int fd, int off, int whence) { (void)fd; (void)off; (void)whence; return 0; }
int _kill(int pid, int sig) { (void)pid; (void)sig; errno = EINVAL; return -1; }
int _getpid(void) { return 1; }

#if defined(RV_INTERACTIVE)
/* ------------------------------------------------- interactive runtime seam */
/*
 * The interactive ELF is driven from JS through callFunction(): each call gets
 * a fresh stack from the interpreter, while all firmware/host state lives in
 * file-scope/static storage.  rv_step() wraps host.c's sim_run() in setjmp();
 * vTaskDelay() -> js_yield() longjmps back here at the virtual-time deadline,
 * so the abandoned v2_ui_task frames unwind without touching the JS side.
 */
extern void sim_run(uint32_t ms);
extern int sim_color_bg(void);

static jmp_buf s_step_jmp;
static volatile int s_step_active;

/* Returns 1 when vTaskDelay() yielded at the deadline, 0 if sim_run returned. */
uint32_t rv_step(uint32_t deadline_ms)
{
    s_step_active = 1;
    if (setjmp(s_step_jmp) == 0) {
        sim_run(deadline_ms);
        s_step_active = 0;
        return 0u;
    }
    s_step_active = 0;
    return 1u;
}

void js_yield(void)
{
    if (s_step_active) {
        longjmp(s_step_jmp, 1);
    }
    for (;;) {
        __asm__ volatile ("ebreak");
    }
}

/* host.c calls this sim_color_bg(); expose the spelling the JS API promises. */
uint32_t sim_theme_color_bg(void)
{
    return (uint32_t)sim_color_bg();
}

#elif !defined(RV_SIMPLE_MAIN)
/* ------------------------------------------------------- static UI seam */

extern void sim_boot(void);
extern void sim_run(uint32_t ms);

static jmp_buf s_yield_jmp;
static volatile int s_yield_armed;

void js_yield(void)
{
    if (s_yield_armed) {
        longjmp(s_yield_jmp, 1);
    }
    for (;;) {
        __asm__ volatile ("ebreak");
    }
}

#ifndef RV_RUN_MS
/* Monitor mode redraws every 100 ms (V2_UI_MONITOR_FRAME_MS); the first
 * completed frame lands at virtual t=105 ms. 200 ms leaves margin and yields
 * at the vTaskDelay boundary after that frame. */
#define RV_RUN_MS 200u
#endif
#endif

int main(void)
{
#if defined(RV_INTERACTIVE)
    /* No auto-boot: _start clears BSS, calls main() (which parks here), and the
     * startup code halts at ebreak. JS then invokes rv_step/sim_boot via
     * callFunction() from a fresh stack per call. */
    return 0;
#elif defined(RV_SIMPLE_MAIN)
    extern int rv_fragment_main(void);
    (void)rv_fragment_main();
    __asm__ volatile ("ebreak");
    for (;;) {}
#else
    sim_boot();
    s_yield_armed = 1;
    if (setjmp(s_yield_jmp) == 0) {
        sim_run((uint32_t)RV_RUN_MS);
    }
    s_yield_armed = 0;
    __asm__ volatile ("ebreak");
    for (;;) {}
#endif
}

/* If anything in newlib calls exit(), stop deterministically instead of spinning. */
void _exit(int status)
{
    (void)status;
    __asm__ volatile ("ebreak");
    for (;;) {}
}
