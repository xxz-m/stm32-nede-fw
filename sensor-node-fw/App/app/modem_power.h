/* App层：4G周期供电与单调在线期限；STM32F103 / QV，状态由AO_Modem独占。 */
#ifndef APP_MODEM_POWER_H
#define APP_MODEM_POWER_H
#include <stdbool.h>
#include <stdint.h>
typedef enum { MODEM_POWER_OFF, MODEM_POWER_STARTING, MODEM_POWER_ONLINE, MODEM_POWER_DRAIN } ModemPowerState;
typedef struct {
    ModemPowerState state;
    uint64_t now, budget, normal_until, hold_until, drain_until, progress_until;
    uint32_t last_tick;
    bool published, recovering, work_pending;
} ModemPower;
/** @brief 初始化相对时钟；不依赖RTC UTC，不改变采样主周期。 */
void App_ModemPower_Init(ModemPower *, uint32_t tick);
/** @brief 累计32位毫秒回绕并检查期限，调用间隔必须小于一次完整回绕。 */
void App_ModemPower_Tick(ModemPower *, uint32_t tick);
/** @brief 所属AO提交历史/采样/持久确认快照；只更新忙标志，不续进展期限。 */
void App_ModemPower_Work(ModemPower *, bool pending);
/** @brief 仅OFF接受新一轮，合并已在线或收尾中的请求。 */
bool App_ModemPower_Wake(ModemPower *);
/** @brief 每次发布成功刷新末条通信窗口与补传进展期限；待发清空后才按窗口下线。 */
void App_ModemPower_Published(ModemPower *);
/** @brief 在线故障另开有限恢复预算，保留原在线期限。 */
void App_ModemPower_Link(ModemPower *, bool ready);
/** @brief 次数耗尽或窗口到期进入收尾；不立即重新上电。 */
void App_ModemPower_Drain(ModemPower *);
/** @brief 所属AO命令回调：写分钟覆盖旧期限，0恢复原正常窗口。 */
bool App_ModemPower_Hold(void *context, uint16_t minutes);
/** @brief 所属AO命令回调：向上取整的临时在线剩余分钟。 */
uint16_t App_ModemPower_Remaining(void *context);
/** @brief 收尾到终态后清除本轮期限；不改正常采样主时钟。 */
void App_ModemPower_Off(ModemPower *);
#endif
