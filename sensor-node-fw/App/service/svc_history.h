/* Service层：分区内历史环形日志，STM32F103/W25Q32；无QP/HAL，只由Store AO串行持有。 */
#ifndef SVC_HISTORY_H
#define SVC_HISTORY_H
#include "svc_history_record.h"
#include "svc_storage.h"
typedef struct {
    uint64_t bases[APP_CFG_HISTORY_SECTORS];
    uint64_t acknowledged, next_sequence, search_after, ack_target;
    uint64_t checkpoint_generation, recovery_next;
    uint32_t recovery_erase;
    SvcHistoryRecord head, pending;
    uint8_t page[APP_CFG_HISTORY_RECORD_SIZE], verify[APP_CFG_HISTORY_RECORD_SIZE];
    uint16_t sector, slot, newest, head_sector, head_slot, ack_slot, scan, tail_last;
    uint16_t target_sector, target_slot, ack_latest, attempts;
    uint8_t phase, operation;
    bool ready, head_valid, waiting, busy, fault;
    bool checkpoint_is_erase;
    svc_status_t result;
} SvcHistory;
/** @brief 清空RAM状态，不初始化或抢占共享存储驱动。 */
void SVC_History_Init(SvcHistory *);
/** @brief 增量扫描扇区索引/确认日志，恢复头尾；无擦写。 */
svc_status_t SVC_History_Load(SvcHistory *);
/** @brief 复制一条待保存快照，分配持久序号；正文/回读/提交/最终回读分阶段执行。 */
svc_status_t SVC_History_Append(SvcHistory *,SvcHistoryRecord const *);
/** @brief 仅确认当前队首，重复确认已完成序号幂等；未来或乱序确认拒绝。 */
svc_status_t SVC_History_Ack(SvcHistory *,uint64_t sequence);
/** @brief 推进一步共享Flash作业；忙时参数日志必须暂停。 */
void SVC_History_Process(SvcHistory *);
/** @brief 内部推进阶段，拆分扫描与写入职责。 */
void SVC_History_Scan(SvcHistory *);
void SVC_History_Write(SvcHistory *);
bool SVC_History_Read(SvcHistory *,SvcStoragePartition,uint32_t,unsigned,uint8_t *,uint8_t next);
bool SVC_History_Program(SvcHistory *,SvcStoragePartition,uint32_t,unsigned,uint8_t const *,uint8_t next);
bool SVC_History_Erase(SvcHistory *,SvcStoragePartition,uint32_t,uint8_t next);
void SVC_History_Finish(SvcHistory *,svc_status_t);
enum { HIST_HEADERS=1,HIST_HEADERS_APPLY,HIST_ACK_SCAN,HIST_ACK_APPLY,HIST_TAIL,HIST_TAIL_APPLY,
       HIST_HEAD_SELECT,HIST_HEAD_READ,HIST_HEAD_APPLY,
       HIST_PREPARE=20,HIST_HEADER_BODY,HIST_HEADER_VERIFY,HIST_HEADER_COMMIT,HIST_HEADER_FINAL,
       HIST_RECORD_BODY,HIST_RECORD_VERIFY,HIST_RECORD_COMMIT,HIST_RECORD_FINAL,HIST_ERASE_TARGET,
       HIST_ACK_FIND=40,HIST_ACK_FIND_APPLY,HIST_ACK_BODY,HIST_ACK_VERIFY,HIST_ACK_COMMIT,HIST_ACK_FINAL };
#endif
