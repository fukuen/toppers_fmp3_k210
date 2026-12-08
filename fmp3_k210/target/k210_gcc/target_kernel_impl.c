/*
 * TOPPERS/FMP3 target-dependent kernel initialisation for K210 / Maixduino
 */
#include "kernel_impl.h"
#include <sil.h>
#include "riscv.h"
#include "k210_amp.h"

extern void sio_initialize(EXINF exinf);
extern void target_fput_initialize(void);

/*
 * Hardware initialisation, called by the common start.S on every hart
 * before the master/slave split.  Do not touch .data/.bss here.
 *
 * hart0 runs FMP3; hart1 runs the AMP monitor.  start.S has already
 * switched hart1 to its own stack at this point.
 */
void
hardware_init_hook(void)
{
    uint32_t hart = riscv_read_mhartid();

    if (hart != 0U) {
        k210_amp_secondary_main();      /* never returns */
    }

    /* All traps stay in M-mode. */
    __asm__ volatile("csrw mideleg, zero");
    __asm__ volatile("csrw medeleg, zero");
}

/*
 * Master processor initialisation before sta_ker().
 */
void
target_mprc_initialize(void)
{
    chip_mprc_initialize();
}

/*
 * Target-dependent initialisation (master only).
 */
void
target_initialize(PCB *p_my_pcb)
{
    chip_initialize(p_my_pcb);
    sio_initialize(0);
    target_fput_initialize();
    k210_amp_init();
}

/*
 * Default software_term_hook (weak).
 */
__attribute__((weak))
void
software_term_hook(void)
{
}

void
target_exit(void)
{
    software_term_hook();
    chip_terminate();
    while (true) {
        ;
    }
}

/*
 * Low-level system log output.
 */
#include "target_syssvc.h"
#include "target_serial.h"

static SIOPCB *p_siopcb_target_fput;

void
target_fput_initialize(void)
{
    p_siopcb_target_fput = sio_opn_por(SIOPID_FPUT, 0);
}

static void
k210_uart_fput(char c)
{
    while (!sio_snd_chr(p_siopcb_target_fput, c)) {
        sil_dly_nse(100);
    }
}

void
target_fput_log(char c)
{
    if (c == '\n') {
        k210_uart_fput('\r');
    }
    k210_uart_fput(c);
}

/*
 * ベアメタル（C ライブラリ非リンク）のため _sbrk は提供しない．
 */
