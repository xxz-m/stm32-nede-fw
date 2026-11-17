/** @file qv_port.h
 * @brief 仅测试：真实 QV 调度到空闲时返回测试驱动，不执行 WFI。
 */
#ifndef QV_PORT_H
#define QV_PORT_H
#include "qv.h"
#define QV_INIT() ((void)0)
#define QV_ARM_ERRATUM_838869() ((void)0)
#endif
