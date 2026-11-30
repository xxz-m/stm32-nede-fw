/* App层：System独占健康协调状态；AO之间只传不可变事件，STM32F103/QV。 */
#ifndef APP_HEALTH_H
#define APP_HEALTH_H
#include "qpc.h"
#include <stdbool.h>
#include <stdint.h>
typedef struct { QEvt super; uint32_t epoch; } AppHealthRequest;
typedef struct { QEvt super; uint32_t epoch,last; uint8_t owner,needed; } AppHealthReply;
bool App_Health_Request(QEvt const *e,unsigned owner,bool needed,uint32_t last);
bool App_Health_System(QEvt const *e);
bool App_Health_CanSleep(void);
#endif
