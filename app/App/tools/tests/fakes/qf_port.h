/** @file qf_port.h
 * @brief 仅测试的本机 QP 端口：保留真实 QEP/QF/QV，仅替换 CPU 临界区。
 */
#ifndef QF_PORT_H
#define QF_PORT_H
#define QF_MAX_ACTIVE 16U
#define QF_MAX_TICK_RATE 2U
#define QF_INT_DISABLE() ((void)0)
#define QF_INT_ENABLE() ((void)0)
#define QF_CRIT_ENTRY(dummy) ((void)0)
#define QF_CRIT_EXIT(dummy) ((void)0)
#define QF_CRIT_EXIT_NOP() ((void)0)
#define QF_LOG2(n_) ((uint_fast8_t)(32U - __builtin_clz((unsigned)(n_))))
#include "qep_port.h"
#include "qv_port.h"
#include "qf.h"
#endif
