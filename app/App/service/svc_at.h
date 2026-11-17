/** @file svc_at.h
 * @brief Service 最小调试命令模型；F103C8/QV，无 HAL/QP 依赖。
 */
#ifndef SVC_AT_H
#define SVC_AT_H
typedef enum
{
    SVC_CMD_UNKNOWN, /**< 未匹配合法完整命令。 */
    SVC_CMD_AT, /**< 基本连通性检查，由Node回复OK。 */
    SVC_CMD_VERSION, /**< 查询当前App固件版本。 */
    SVC_CMD_BOOT /**< 请求升级，实际动作取决于构建模式。 */
} SvcCommand;
/** @brief 仅识别完整命令行，不执行任何硬件或活动对象操作。 */
SvcCommand SVC_At_Parse(const char *line);
#endif
