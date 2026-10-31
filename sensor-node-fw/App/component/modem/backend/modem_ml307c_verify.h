/* Component内部层：度云ML307C持久配置核验；标准C/Port，不依赖HAL或QP。
 * 目标为ML307C-GC-RTU，核验失败交由核心回退完整连接计划。 */
#ifndef MODEM_ML307C_VERIFY_H
#define MODEM_ML307C_VERIFY_H
#include "modem_backend.h"
#define MODEM_ML307C_VERIFY_STEPS (11U)
extern ModemStep const Modem_Ml307cVerifyPlan[MODEM_ML307C_VERIFY_STEPS];
/** @brief 构造只读核验命令，不写入模组配置。 */
bool Modem_Ml307cVerifyBuild(ModemComponent *,uint8_t,char *,size_t);
/** @brief 核验当前步骤；缺字段、不一致或截断均拒绝复用。 */
bool Modem_Ml307cVerifyApply(ModemComponent *,uint8_t);
/** @brief 比对本条完整应答中的配置项或主题清单。 */
bool Modem_Ml307cVerifyConfig(ModemComponent const *,ModemOp);
/** @brief 完整扫描并标记本通道多余发布槽，解析失败不修改模组配置。 */
bool Modem_Ml307cPublishScan(ModemComponent *);
/** @brief 校验当前多余发布槽已被清空的精确回显。 */
bool Modem_Ml307cPublishPruned(ModemComponent const *);
#endif
