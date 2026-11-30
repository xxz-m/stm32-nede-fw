/* App层：独立诊断报文，不推进历史队首；STM32F103/QV。 */
#ifndef MODEM_FAULT_H
#define MODEM_FAULT_H
#include "modem_component.h"
#include <stdint.h>
void App_ModemFault_Try(ModemComponent *c,uint32_t *attempted);
void App_ModemFault_Consume(ModemComponent *c,uint32_t attempted);
#endif
