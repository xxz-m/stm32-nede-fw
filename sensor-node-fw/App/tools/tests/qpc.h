/* 主机测试：仅驱动实际 AO_Store 状态处理函数，不模拟 QV 调度或中断。 */
#ifndef TEST_QPC_H
#define TEST_QPC_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#ifndef TEST_STOP_COORDINATOR
/* 原业务回归继续验证WFI回退配置；STOP由独立真实调度模型验证。 */
#undef APP_CFG_STOP_ENABLE
#define APP_CFG_STOP_ENABLE 0U
#endif
typedef uint16_t QSignal;
typedef uint8_t QState;
typedef struct { QSignal sig; uint8_t poolId_, refCtr_; } QEvt;
typedef QState (*QStateHandler)(void *, QEvt const *);
typedef struct { QStateHandler handler; } QActive;
typedef uint16_t QTimeEvtCtr;
typedef struct { unsigned ctr, interval; QActive *ao; unsigned sig; } QTimeEvt;
enum { Q_ENTRY_SIG = 1, Q_EXIT_SIG = 2, Q_INIT_SIG = 3, Q_USER_SIG = 4 };
#define Q_DEFINE_THIS_MODULE(name)
#define Q_STATE_CAST(handler) ((QStateHandler)(handler))
#define Q_TRAN(target) (me->super.handler = Q_STATE_CAST(target), (QState)0)
#define Q_HANDLED() ((QState)0)
#define Q_SUPER(target) ((QState)0)
#define Q_DIM(array) (sizeof(array)/sizeof((array)[0]))
static inline void QActive_ctor(QActive *ao, QStateHandler initial) { ao->handler = initial; }
static inline void QTimeEvt_ctorX(QTimeEvt *t, QActive *ao, unsigned sig, unsigned rate) {
    t->ctr=0U; t->interval=0U; t->ao=ao; t->sig=sig; (void)rate;
}
/** @brief 保留真实QP断言400的关键前置条件，禁止模型默许重复启动。 */
static inline void QTimeEvt_armX(QTimeEvt *t, unsigned first, unsigned period) {
    if(!t->ao || t->ctr!=0U || first==0U || t->sig<Q_USER_SIG) {
        fprintf(stderr,"TEST QP ASSERT qf_time 400: sig=%u ctr=%u first=%u\n",t->sig,t->ctr,first);
        abort();
    }
    t->ctr=first; t->interval=period;
}
static inline bool QTimeEvt_disarm(QTimeEvt *t) { bool was=t->ctr!=0U; t->ctr=0U; return was; }
static inline unsigned QTimeEvt_currCtr(QTimeEvt *t) { return t->ctr; }
static inline bool QTimeEvt_rearm(QTimeEvt *t,unsigned count) { bool was=t->ctr!=0U; t->ctr=count; return was; }
#ifdef TEST_HISTORY_MESSAGES
void *testEventAllocate(size_t size,QSignal signal);
bool testEventPost(QActive *ao,QEvt const *event);
#define Q_NEW_X(e,type,margin,signal) ((e)=(type *)testEventAllocate(sizeof(type),(QSignal)(signal)))
#define Q_NEW(type,signal) ((type *)testEventAllocate(sizeof(type),(QSignal)(signal)))
static inline bool testPost(QActive *ao,QEvt const *e) { return testEventPost(ao,e); }
#else
static inline bool testPost(QActive *ao, QEvt const *e) { (void)ao; (void)e; return true; }
#endif
#ifdef TEST_QUEUE_RUNTIME
bool testEventPostMargin(QActive *ao,QEvt const *e,unsigned margin);
#define QACTIVE_POST_X(ao,e,margin,sender) testEventPostMargin(ao,e,margin)
#define QACTIVE_POST(ao,e,sender) ((void)testEventPostMargin(ao,e,65535U))
#else
#define QACTIVE_POST_X(ao,e,margin,sender) testPost(ao,e)
#define QACTIVE_POST(ao,e,sender) ((void)testPost(ao,e))
#endif
static inline void testStart(QActive *ao, QEvt const **queue) {
    /* QHsm_init_先用0号内部事件探测父状态，再ENTRY，最后INIT。 */
    QEvt const empty={0U,0U,0U},entry={Q_ENTRY_SIG,0U,0U},init={Q_INIT_SIG,0U,0U}; (void)queue;
    (void)ao->handler(ao,NULL); (void)ao->handler(ao,&empty);
    (void)ao->handler(ao,&entry); (void)ao->handler(ao,&init);
}
#define QACTIVE_START(ao,prio,queue,len,stack,size,event) testStart(ao,queue)
#endif
