/*
 * K210 hardware definitions for TOPPERS/FMP3
 *
 * Derived from the PolarFire SoC chip layer and the Phase 0 K210 probe.
 */
#ifndef TOPPERS_K210_H
#define TOPPERS_K210_H

/*
 * n is the processor ID (1 origin)
 */
#define CLINT_MSIP(pid)       (uint32_t *)(0x02000000UL + (((pid) - 1) * 4UL))
#define MTIMER_MTIMECMP(pid)  (uint64_t *)(0x02004000UL + (((pid) - 1) * 8UL))
#define MTIMER_MTIME          (uint64_t *)(0x0200BFF8UL)

/*
 * PLIC
 */
#define PLIC_BASE  ULONG_C(0x0C000000)
#define PLIC_TNUM_INTNO    UINT_C(64)

/*
 * UARTHS (Maixduino USB serial on IO4/IO5)
 */
#define K210_UARTHS_BASE        0x38000000UL
#define K210_UARTHS_TXDATA      0x00UL
#define K210_UARTHS_RXDATA      0x04UL
#define K210_UARTHS_TXCTRL      0x08UL
#define K210_UARTHS_RXCTRL      0x0CUL
#define K210_UARTHS_IE          0x10UL
#define K210_UARTHS_IP          0x14UL
#define K210_UARTHS_DIV         0x18UL
#define K210_UARTHS_TXEN        0x00000001UL
#define K210_UARTHS_RXEN        0x00000001UL
#define K210_IRQ_UARTHS         33U

/*
 * FPIOA
 */
#define K210_FPIOA_BASE         0x502B0000UL
#define K210_FPIOA_IO(pin)      (K210_FPIOA_BASE + ((pin) * 4UL))
#define K210_FUNC_UARTHS_RX     18U
#define K210_FUNC_UARTHS_TX     19U

/*
 * SYSCTL
 */
#define K210_SYSCTL_BASE        0x50440000UL
#define K210_SYSCTL_PLL0        (K210_SYSCTL_BASE + 0x08UL)
#define K210_SYSCTL_CLK_SEL0    (K210_SYSCTL_BASE + 0x20UL)
#define K210_SYSCTL_CLK_EN_PERI (K210_SYSCTL_BASE + 0x2CUL)
#define K210_SYSCTL_CLK_EN_PERI_FPIOA (1UL << 20)

#endif /* TOPPERS_K210_H */
