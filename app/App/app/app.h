/** @file app.h
 * @brief App 装配接口；F103C8、QP/C 6.9.1 QV，移植源框架风格。
 */
#ifndef APP_H
#define APP_H
#include <stdint.h>
extern const uint32_t App_firmwareVersion;
/** @brief 构造并启动全部 AO，注册 sink，最后开放接收。 */
void App_start(void);
#endif
