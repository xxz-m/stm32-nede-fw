/* Service层：历史采样记录与128字节持久格式；STM32F103/W25Q32，内核无关。
 * 显式小端编解码，不把C结构体布局写入Flash；CRC与最后提交标记隔离。 */
#ifndef SVC_HISTORY_RECORD_H
#define SVC_HISTORY_RECORD_H
#include "svc_frame.h"
#include "app_config.h"
#include <stdbool.h>
enum { HISTORY_VALID_SENSOR=1U, HISTORY_VALID_BATTERY=2U, HISTORY_VALID_TIME=4U,
       HISTORY_VALID_LOCATION=8U, HISTORY_VALID_TAC=16U, HISTORY_VALID_CELL=32U };
typedef struct {
    uint64_t sequence, timestamp_ms;
    int32_t angle_cdeg[3], acc_mg[3], temperature_cC;
    int32_t signal, longitude_e6, latitude_e6;
    uint32_t tac, cell;
    uint16_t battery_mV, flags, report_mask;
    uint8_t mode;
    char device_id[24];
} SvcHistoryRecord;
/** @brief 正文含CRC，提交标记保持FF，必须回读后另写最后4字节。 */
bool SVC_HistoryRecord_Encode(SvcHistoryRecord const *, uint8_t *page);
/** @brief 只接受已提交、版本/长度/CRC和字段约束均正确的完整记录。 */
bool SVC_HistoryRecord_Decode(uint8_t const *page, SvcHistoryRecord *);
/** @brief 显式小端整数工具，用于扇区头与上传检查点。 */
void SVC_History_Put64(uint8_t *, uint64_t);
uint64_t SVC_History_Get64(uint8_t const *);
/** @brief 校验全FF空白或已提交元数据；提交标记不参与CRC。 */
bool SVC_History_Blank(uint8_t const *, unsigned);
void SVC_History_Metadata(uint8_t *, unsigned, char const *magic, uint64_t sequence);
bool SVC_History_MetadataRead(uint8_t const *, unsigned, char const *magic, uint64_t *);
#endif
