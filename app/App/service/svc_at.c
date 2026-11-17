/** @file svc_at.c
 * @brief Service 命令表；F103C8/QV，项目独立实现，不带旧业务命令。
 */
#include "svc_at.h"
#include <string.h>
/** @brief 匹配完整ASCII命令并返回SvcCommand；不执行硬件动作，由调用方解释结果。 */
SvcCommand SVC_At_Parse(const char *line)
{
    static const struct
    {
        const char *text;
        SvcCommand command;
    } table[] = {{"AT", SVC_CMD_AT}, {"IAP VERSION", SVC_CMD_VERSION}, {"IAP BOOT", SVC_CMD_BOOT}};
    for (unsigned i = 0; i < sizeof(table) / sizeof(table[0]); ++i)
    {
        if (!strcmp(line, table[i].text))
        {
            return table[i].command;
        }
    }
    return SVC_CMD_UNKNOWN;
}
