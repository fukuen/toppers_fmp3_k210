/*
 * TOPPERS/FMP3 K210 SIO driver (UARTHS, non-TECS)
 *
 * The Maixduino USB serial bridge is on IO4/IO5 and is driven by UARTHS.
 * Output is polled; the TX/RX watermark interrupts are available for the
 * serial service callbacks.
 */
#include <kernel.h>
#include <sil.h>
#include <t_syslog.h>
#include "target_syssvc.h"
#include "target_serial.h"

#define K210_UART_BAUD  115200UL

typedef struct sio_port_control_block {
    uintptr_t base;
    EXINF     exinf;
    bool_t    opened;
    uint_t    cbrtn;
} SIOPCB;

static SIOPCB siopcb_table[TNUM_SIOP];

/* ------------------------------------------------------------------ */
/* UARTHS initialisation                                              */
/* ------------------------------------------------------------------ */
static uint32_t
k210_pll0_freq(void)
{
    uint32_t pll = sil_rew_mem((uint32_t *)K210_SYSCTL_PLL0);
    uint32_t nr = (pll & 0x0000000FUL) + 1UL;
    uint32_t nf = ((pll & 0x000003F0UL) >> 4) + 1UL;
    uint32_t od = ((pll & 0x00003C00UL) >> 10) + 1UL;

    if (nr == 0UL || od == 0UL) {
        return 26000000UL;
    }
    return (26000000UL / nr) * nf / od;
}

static uint32_t
k210_cpu_freq(void)
{
    uint32_t sel = sil_rew_mem((uint32_t *)K210_SYSCTL_CLK_SEL0);

    if ((sel & 0x1UL) == 0UL) {
        return 26000000UL;
    }
    return k210_pll0_freq() / (2UL << ((sel & 0x6UL) >> 1));
}

static void
k210_fpioa_set_function(uint32_t pin, uint32_t function)
{
    uint32_t value = sil_rew_mem((uint32_t *)K210_FPIOA_IO(pin));

    value = (value & ~0xFFUL) | (function & 0xFFUL);
    sil_wrw_mem((uint32_t *)K210_FPIOA_IO(pin), value);
}

static void
uarths_initialize(void)
{
#ifdef UARTHS_DIV
    uint32_t div = (UARTHS_DIV);
#else
    uint32_t cpu = k210_cpu_freq();
    uint32_t div = (cpu / K210_UART_BAUD);
    if (div > 0UL) {
        div -= 1UL;
    }
#endif

    if (div == 0UL || div > 0xFFFFUL) {
        div = 225UL;
    }

    sil_wrw_mem((uint32_t *)K210_SYSCTL_CLK_EN_PERI,
                sil_rew_mem((uint32_t *)K210_SYSCTL_CLK_EN_PERI)
                | K210_SYSCTL_CLK_EN_PERI_FPIOA);

    k210_fpioa_set_function(4U, K210_FUNC_UARTHS_RX);
    k210_fpioa_set_function(5U, K210_FUNC_UARTHS_TX);

    sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_DIV), div);
    sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_TXCTRL),
                K210_UARTHS_TXEN);
    sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_RXCTRL),
                K210_UARTHS_RXEN);
    sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IE), 0U);

    for (volatile uint32_t i = 0; i < 10000UL; i++) {
        __asm__ volatile("nop");
    }
}

static void
uarths_terminate(void)
{
    while ((sil_rew_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_TXDATA))
            & 0x80000000UL) != 0UL) {
        /* wait for the TX FIFO to drain */
    }
    sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IE), 0U);
    /*
     * ここで TXCTRL を落とすと，FIFO に残っている最後の数バイトが
     * 送信されず，終了ログの末尾が欠ける．target_exit() はそのまま
     * ループするため，TX は有効なままにして FIFO を吐き出させる．
     */
    sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_RXCTRL), 0U);
}

/* ------------------------------------------------------------------ */
/* SIO API                                                            */
/* ------------------------------------------------------------------ */
void
sio_initialize(EXINF exinf)
{
    uint_t i;

    (void)exinf;
    for (i = 0U; i < TNUM_SIOP; i++) {
        siopcb_table[i].base = K210_UARTHS_BASE;
        siopcb_table[i].exinf = 0;
        siopcb_table[i].opened = false;
        siopcb_table[i].cbrtn = 0U;
    }
    uarths_initialize();
}

void
sio_terminate(EXINF exinf)
{
    (void)exinf;
    uarths_terminate();
}

void
sio_isr(EXINF exinf)
{
    uint32_t ip = sil_rew_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IP));
    SIOPCB *p_siopcb = &siopcb_table[0];

    (void)exinf;
    if ((ip & 0x1UL) != 0UL) {
        sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IP), 0x1UL);
        if ((p_siopcb->cbrtn & SIO_RDY_SND) != 0U) {
            sio_irdy_snd(p_siopcb->exinf);
        }
    }
    if ((ip & 0x2UL) != 0UL) {
        sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IP), 0x2UL);
        if ((p_siopcb->cbrtn & SIO_RDY_RCV) != 0U) {
            sio_irdy_rcv(p_siopcb->exinf);
        }
    }
}

SIOPCB *
sio_opn_por(ID siopid, EXINF exinf)
{
    SIOPCB *p_siopcb = &siopcb_table[siopid - 1];

    /*
     *  target_fput_log が先にポートを開き，その後で serial ドライバが
     *  同じポートを開く．exinf を常に更新しないと，受信割込みで
     *  sio_irdy_rcv(NULL) を呼んでしまう．
     */
    p_siopcb->exinf = exinf;
    p_siopcb->opened = true;
    (void)ena_int(INTNO_SIO);
    return p_siopcb;
}

void
sio_cls_por(SIOPCB *p_siopcb)
{
    (void)dis_int(INTNO_SIO);
    p_siopcb->opened = false;
    p_siopcb->cbrtn = 0U;
    sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IE), 0U);
}

bool_t
sio_snd_chr(SIOPCB *p_siopcb, char c)
{
    (void)p_siopcb;

    /*
     *  K210 の UARTHS は TX ウォータマーク割込みの信頼性が確認できて
     *  いないため，FIFO に空きができるまでポーリングする．1文字あたり
     *  最大でも約87us（115200bps）なので，CPUロック中でも実用上問題
     *  ない．これにより送信側は割込みに依存しない．
     */
    while ((sil_rew_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_TXDATA))
            & 0x80000000UL) != 0UL) {
        /* TX FIFO full */
    }
    sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_TXDATA),
                (uint32_t)(uint8_t)c);
    return true;
}

int_t
sio_rcv_chr(SIOPCB *p_siopcb)
{
    uint32_t rx;

    (void)p_siopcb;
    rx = sil_rew_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_RXDATA));
    if ((rx & 0x80000000UL) != 0UL) {
        return -1;
    }
    return (int_t)(rx & 0xFFUL);
}

void
sio_ena_cbr(SIOPCB *p_siopcb, uint_t cbrtn)
{
    p_siopcb->cbrtn |= cbrtn;
    if ((cbrtn & SIO_RDY_RCV) != 0U) {
        sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IE),
                    sil_rew_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IE))
                    | 0x2UL);
    }
    if ((cbrtn & SIO_RDY_SND) != 0U) {
        sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IE),
                    sil_rew_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IE))
                    | 0x1UL);
    }
}

void
sio_dis_cbr(SIOPCB *p_siopcb, uint_t cbrtn)
{
    uint32_t ie;

    p_siopcb->cbrtn &= ~cbrtn;
    ie = sil_rew_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IE));
    if ((cbrtn & SIO_RDY_RCV) != 0U) {
        ie &= ~0x2UL;
    }
    if ((cbrtn & SIO_RDY_SND) != 0U) {
        ie &= ~0x1UL;
    }
    sil_wrw_mem((uint32_t *)(K210_UARTHS_BASE + K210_UARTHS_IE), ie);
}
