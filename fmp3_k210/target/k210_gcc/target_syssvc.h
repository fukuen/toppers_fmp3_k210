/*
 * System service target definitions for K210 / Maixduino
 */
#ifndef TOPPERS_TARGET_SYSSVC_H
#define TOPPERS_TARGET_SYSSVC_H

#ifdef TOPPERS_OMIT_TECS

#include "k210_kit.h"
#include "k210.h"

/*
 * Serial interface driver class
 */
#define CLS_SERIAL  CLS_PRC1

/*
 * Low-level system log character output
 */
extern void target_fput_log(char c);

/*
 * Number of serial ports
 */
#define TNUM_PORT  1

/*
 * UARTHS interrupt (PLIC source 33)
 */
#define INTNO_SIO   33
#define ISRPRI_SIO  1
#define INTPRI_SIO  (-4)
#define INTATR_SIO  TA_NULL

/*
 * SIO port used by the low-level output
 */
#define SIOPID_FPUT  1

/*
 * Trace log
 */
#ifdef TOPPERS_ENABLE_TRACE
#include "arch/tracelog/trace_log.h"
#endif /* TOPPERS_ENABLE_TRACE */

#endif /* TOPPERS_OMIT_TECS */

/*
 * Core common definitions
 */
#include "core_syssvc.h"

#endif /* TOPPERS_TARGET_SYSSVC_H */
