/*============================================================================
 * svc_log.c —— 服务层：分级日志实现（异步）
 *
 * 层次定位：Service 层。只做「格式化 + 入队」，不等待、不发送。
 * 发送由 BSP 的环形队列 + USART1 发送中断完成（HAL_UART_Transmit_IT）。
 *===========================================================================*/
#include "svc_log.h"
#include "bsp.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/*--------------------------------------------------------------------------*/
/** @brief 等级前缀字符（单字符，节省输出宽度）。 */
static char const *lvlTag(svc_log_lvl_t lvl)
{
    switch (lvl)
    {
    case SVC_LOG_ERROR:
        return "E";
    case SVC_LOG_WARN:
        return "W";
    case SVC_LOG_INFO:
        return "I";
    case SVC_LOG_DEBUG:
        return "D";
    default:
        return "?";
    }
}

/*--------------------------------------------------------------------------*/
/**
 * @brief 格式化并异步输出一条日志。
 *
 * 输出形式：`[<等级> <上电毫秒>] <正文>\r\n`
 *
 * 说明：
 *   - 运行期再判一次等级，便于将来用变量动态调级；编译期已按
 *     APP_CFG_LOG_LEVEL 消除掉更低的等级，所以这里的判断几乎不会命中
 *   - 使用 vsnprintf（标准库，由工具链提供）；未使用浮点，不会引入
 *     printf 浮点支持带来的体积
 */
void SVC_Log_Printf(svc_log_lvl_t lvl, char const *fmt, ...)
{
    char buf[APP_CFG_LOG_FMT_BUF_SIZE];
    int n;
    va_list ap;

    if ((fmt == (char const *)0) || (lvl > SVC_LOG_DEBUG))
    {
        return;
    }

    /* 前缀：等级 + 上电毫秒，便于与示波器/逻辑分析仪对齐时间 */
    n = snprintf(buf, sizeof(buf), "[%s %lu] ", lvlTag(lvl), (unsigned long)BSP_uptimeMs());
    if (n < 0)
    {
        return;
    }
    if ((size_t)n >= sizeof(buf) - 3U)
    {
        n = (int)(sizeof(buf) - 4U); /* 前缀异常长时截断，保证后续仍安全 */
    }

    va_start(ap, fmt);
    (void)vsnprintf(&buf[n], sizeof(buf) - (size_t)n - 2U, fmt, ap);
    va_end(ap);

    size_t length = strlen(buf);
    buf[length++] = '\r';
    buf[length++] = '\n';
    buf[length] = 0;
    BSP_logWrite(buf); /* 正文和行尾一起入队，拥塞时不能留下半条日志。 */
}

/** @brief 在缓冲边界内追加 ASCII，返回下一处写入位置。 */
static char *appendText(char *out, char const *end, char const *text)
{
    while ((out < end) && (*text != '\0'))
    {
        *out++ = *text++;
    }
    return out;
}

/** @brief 将十进制数字从末尾向前生成，再按正常顺序追加。 */
static char *appendDecimal(char *out, char const *end, uint32_t value)
{
    char digits[11];
    char *digit = &digits[sizeof(digits) - 1U];
    *digit = '\0';
    do
    {
        uint32_t quotient = value / 10U;
        *--digit = (char)('0' + (value - quotient * 10U));
        value = quotient;
    } while (value != 0U);
    return appendText(out, end, digit);
}

/** @brief 使用定长缓冲直接生成与常规 INFO 日志一致的格式。 */
void SVC_Log_InfoFields(char const *label, SvcLogField const *fields, size_t count)
{
    char buf[APP_CFG_LOG_FMT_BUF_SIZE];
    char const *end = &buf[sizeof(buf) - 3U];
    char *out = appendText(buf, end, "[I ");
    out = appendDecimal(out, end, BSP_uptimeMs());
    out = appendText(out, end, "] ");
    out = appendText(out, end, label);
    for (size_t i = 0U; (i < count) && (out < end); ++i)
    {
        out = appendText(out, end, " ");
        out = appendText(out, end, fields[i].name);
        out = appendText(out, end, "=");
        out = appendDecimal(out, end, fields[i].value);
    }
    *out++ = '\r';
    *out++ = '\n';
    *out = '\0';
    BSP_logWrite(buf);
}

/** @brief 原样异步输出文本，空指针忽略，不追加行尾且不等待串口。 */
void SVC_Log_Write(char const *str)
{
    if (str != (char const *)0)
    {
        BSP_logWrite(str);
    }
}

/** @brief 尝试整条入队控制回复；true已复制，false表示参数为空或空间不足，可稍后重试。 */
bool SVC_Log_TryWrite(char const *str)
{
    return str != 0 && BSP_logTryWrite(str);
}
