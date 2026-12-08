/*
 * TOPPERS/FMP3 K210 serial interface (non-TECS)
 */
#ifndef TOPPERS_CHIP_SERIAL_H
#define TOPPERS_CHIP_SERIAL_H

#include "k210.h"

#ifndef TOPPERS_MACRO_ONLY

#include <sil.h>

#define TNUM_SIOP   1U
#define SIO_RDY_SND 1U
#define SIO_RDY_RCV 2U

typedef struct sio_port_control_block SIOPCB;

extern void sio_initialize(EXINF exinf);
extern void sio_terminate(EXINF exinf);
extern void sio_isr(EXINF exinf);
extern SIOPCB *sio_opn_por(ID siopid, EXINF exinf);
extern void sio_cls_por(SIOPCB *p_siopcb);
extern bool_t sio_snd_chr(SIOPCB *p_siopcb, char c);
extern int_t sio_rcv_chr(SIOPCB *p_siopcb);
extern void sio_ena_cbr(SIOPCB *p_siopcb, uint_t cbrtn);
extern void sio_dis_cbr(SIOPCB *p_siopcb, uint_t cbrtn);
extern void sio_irdy_snd(EXINF exinf);
extern void sio_irdy_rcv(EXINF exinf);

#endif /* TOPPERS_MACRO_ONLY */
#endif /* TOPPERS_CHIP_SERIAL_H */
