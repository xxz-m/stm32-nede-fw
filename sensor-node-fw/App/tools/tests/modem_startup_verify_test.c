/* 主机验证：复用workflow的真实组件/串口模型，覆盖只读核验与完整回退。
 * 由workflow_test.c包含，不单独链接，也不纳入固件。 */
#if MODEM_COMPONENT_BACKEND == MODEM_BACKEND_ML307C
#include "modem_ml307c_verify.h"
#if MODEM_COMPONENT_STARTUP_VERIFY_ENABLE != 0U
static void verifyFeed(ModemComponent *m,char const *reply) {
    CHECK(strlen(reply)<sizeof(input)); feed(reply); Modem_Component_Process(m);
}
static void verifyNext(ModemComponent *m) {
    clock_ms+=MODEM_COMPONENT_AT_GAP_MS+1U; Modem_Component_Process(m);
}
static void verifyBegin(ModemComponent *m) {
    readyMl307c(m); Modem_Component_Start(m);
    CHECK(m->startup_check && strcmp(last_command,"AT\r\n")==0);
}
/** @brief 发出手册的多行主题清单，包括未使用的空槽。 */
static void verifyTopicsReply(ModemComponent *m,ModemOp op,int bad_id) {
    char line[220]; unsigned id,i;
    verifyFeed(m,op==MODEM_OP_TOPIC_SUB?"+MQTTSUB: 1\r\n":"+MQTTPUB: 1\r\n");
    for(id=1U;id<=8U;++id) {
        char const *topic=""; unsigned qos=0U;
        for(i=0U;i<MODEM_TOPIC_COUNT;++i) {
            ModemTopicSlot const *s=&m->topic[i];
            if(s->registered && (op==MODEM_OP_TOPIC_SUB?s->subscribe_id:s->publish_id)==id) { topic=s->name; qos=s->publish_qos; }
        }
        snprintf(line,sizeof(line),"%u,\"%s\",%u\r\n",id,(int)id==bad_id?"wrong-topic":topic,qos);
        verifyFeed(m,line);
        CHECK(m->startup_check); /* 没有最终OK不能提前接受主题清单。 */
    }
    verifyFeed(m,"OK\r\n");
}
static void verifyReply(ModemComponent *m,ModemOp op) {
    switch(op) {
        case MODEM_OP_PROBE: verifyFeed(m,"OK\r\n"); break;
        case MODEM_OP_SIGNAL: verifyFeed(m,"+CSQ: 21,99\r\nOK\r\n"); break;
        case MODEM_OP_TASK: verifyFeed(m,"+DTUTASK: 1,1,\"MQTT\"\r\nOK\r\n"); break;
        case MODEM_OP_SERVER: verifyFeed(m,"+MQTT: 1,\"broker.test\",1883\r\nOK\r\n"); break;
        case MODEM_OP_PLATFORM: verifyFeed(m,"+MQTTPLATFORM: 1,\"normal\"\r\nOK\r\n"); break;
        case MODEM_OP_AUTH: verifyFeed(m,"+MQTTAUTH: 1,\"test-device\",\"test-user\",\"test-pass\",\"\"\r\nOK\r\n"); break;
        case MODEM_OP_MSGHEAD: verifyFeed(m,"+DTUMSGHEAD: 1\r\nOK\r\n"); break;
        case MODEM_OP_ROUTE_DOWN: verifyFeed(m,"+DTUPSDN: 1,\"6[1:2]\"\r\nOK\r\n"); break;
        case MODEM_OP_TOPIC_SUB: case MODEM_OP_TOPIC_PUB: verifyTopicsReply(m,op,-1); break;
        case MODEM_OP_CHANNEL_STATE: verifyFeed(m,"+DTUSTATE: 1,1\r\nOK\r\n"); break;
        default: CHECK(false);
    }
}
static void verifyUntil(ModemComponent *m,unsigned index) {
    while(m->startup_check && m->plan_step<index) {
        verifyReply(m,Modem_Ml307cVerifyPlan[m->plan_step].op); verifyNext(m);
    }
    CHECK(m->startup_check && m->plan_step==index);
}
/** @brief 配置全匹配时只查询11次，不写配置，不重启；再次Start重新核验。 */
static void testStartupReuse(void) {
    ModemComponent m; unsigned i;
    verifyBegin(&m);
    for(i=0U;i<MODEM_ML307C_VERIFY_STEPS;++i) {
        CHECK(m.plan_step==i && strstr(last_command,"AT+RESET")==NULL);
        if(Modem_Ml307cVerifyPlan[i].op==MODEM_OP_AUTH) { CHECK(strcmp(last_command,"AT+MQTTAUTH=1?\r\n")==0); }
        verifyReply(&m,Modem_Ml307cVerifyPlan[i].op); verifyNext(&m);
    }
    CHECK(Modem_Component_IsReady(&m) && !m.startup_check && writes==MODEM_ML307C_VERIFY_STEPS);
    CHECK(m.data.signal_quality==21); Modem_Component_Start(&m); CHECK(m.startup_check);
    puts("PASS startup reuse: complete persisted configuration, 11 reads, no rewrite/reset, recheck on every start");
}
/** @brief 所有关键配置的缺失或错误都回退，不把已有联网状态当作身份匹配。 */
static void testStartupMismatch(void) {
    ModemComponent m; unsigned i;
    char const *bad[]={"+DTUTASK: 1,0,\"MQTT\"\r\nOK\r\n", "+MQTT: 1,\"other.test\",1883\r\nOK\r\n",
        "+MQTTPLATFORM: 1,\"onenet\"\r\nOK\r\n", "+MQTTAUTH: 1,\"old-device\",\"test-user\",\"test-pass\",\"\"\r\nOK\r\n",
        "+DTUMSGHEAD: 0\r\nOK\r\n", "+DTUPSDN: 1,\"6[2]\"\r\nOK\r\n"};
    for(i=0U;i<6U;++i) {
        verifyBegin(&m); verifyUntil(&m,i+2U); verifyFeed(&m,bad[i]);
        CHECK(!m.startup_check && !Modem_Component_IsReady(&m)); verifyNext(&m);
        CHECK(m.plan_step==0U && strcmp(last_command,"AT\r\n")==0);
    }
    verifyBegin(&m); verifyUntil(&m,8U); verifyTopicsReply(&m,MODEM_OP_TOPIC_SUB,m.topic[MODEM_TOPIC_COMMAND].subscribe_id);
    CHECK(!m.startup_check && !Modem_Component_IsReady(&m));
    verifyBegin(&m); verifyUntil(&m,9U); verifyTopicsReply(&m,MODEM_OP_TOPIC_PUB,m.topic[MODEM_TOPIC_REPORT].publish_id);
    CHECK(!m.startup_check && !Modem_Component_IsReady(&m));
    verifyBegin(&m); verifyUntil(&m,9U); verifyTopicsReply(&m,MODEM_OP_TOPIC_PUB,2);
    CHECK(!m.startup_check && !Modem_Component_IsReady(&m));
    verifyBegin(&m); verifyUntil(&m,5U);
    CHECK(strcmp(last_command,"AT+MQTTAUTH=1?\r\n")==0);
    verifyFeed(&m,"+CME ERROR: 4\r\n"); CHECK(!m.startup_check && !Modem_Component_IsReady(&m));
    puts("PASS startup mismatch: task/server/platform/identity/header/route and both topic directions fall back");
}
/** @brief 分段、URC、错误与溢出不得让不完整应答通过。 */
static void testStartupBoundaries(void) {
    ModemComponent m; unsigned i; char chunk[120];
    verifyBegin(&m); verifyUntil(&m,2U);
    verifyFeed(&m,"+DTUTASK: 1,1,\"MQTT\"\r\n+NET: \"OK\"\r\n");
    CHECK(m.startup_check && m.plan_step==2U && m.at.phase==MODEM_AT_WAITING);
    verifyFeed(&m,"OK\r\n"); CHECK(m.plan_step==3U);
    verifyBegin(&m); verifyUntil(&m,2U); clock_ms+=MODEM_COMPONENT_TIMEOUT_MS; Modem_Component_Process(&m);
    CHECK(!m.startup_check && !Modem_Component_IsReady(&m));
    verifyBegin(&m); verifyUntil(&m,2U); verifyFeed(&m,"+CME ERROR: 4\r\n"); CHECK(!m.startup_check);
    verifyBegin(&m); verifyUntil(&m,2U); memset(chunk,'x',sizeof(chunk)-1U); chunk[sizeof(chunk)-1U]=0;
    for(i=0U;i<8U;++i) { verifyFeed(&m,chunk); }
    verifyFeed(&m,"\r\n+DTUTASK: 1,1,\"MQTT\"\r\nOK\r\n"); CHECK(!m.startup_check);
    verifyBegin(&m); verifyUntil(&m,9U);
    for(i=0U;i<8U;++i) { verifyFeed(&m,"+UNRELATED: 012345678901234567890123456789012345678901234567890123456789\r\n"); }
    verifyTopicsReply(&m,MODEM_OP_TOPIC_PUB,-1); CHECK(!m.startup_check);
    puts("PASS startup boundaries: fragmented/final OK, NET URC isolation, timeout/error and line/response overflow");
}
/** @brief 通道1未上线时等待，其他通道在线不能冒充；预算用尽才回退。 */
static void testStartupNetworkWait(void) {
    ModemComponent m;
    verifyBegin(&m); verifyUntil(&m,10U);
    verifyFeed(&m,"+DTUSTATE: 2,1\r\nOK\r\n"); CHECK(m.startup_check && !Modem_Component_IsReady(&m));
    clock_ms+=MODEM_COMPONENT_POLL_INTERVAL_MS; Modem_Component_Process(&m);
    verifyFeed(&m,"+DTUSTATE: 1,0\r\nOK\r\n"); CHECK(m.startup_check);
    clock_ms+=MODEM_COMPONENT_REUSE_WAIT_MS+MODEM_COMPONENT_TIMEOUT_MS; Modem_Component_Process(&m);
    CHECK(!m.startup_check && !Modem_Component_IsReady(&m)); verifyNext(&m); CHECK(m.plan_step==0U);
    puts("PASS startup network wait: channel isolation, disconnected polling and bounded full-plan fallback");
}
/** @brief 严格解析拒绝重复、缺项、错误QoS及掩码密码。 */
static void testStartupParser(void) {
    ModemComponent m; ModemConfig cfg;
    readyMl307c(&m);
    strcpy(m.response,"+MQTT: 1,\"broker.test\",1883\n+MQTT: 1,\"broker.test\",1883\nOK\n");
    CHECK(!Modem_Ml307cVerifyConfig(&m,MODEM_OP_SERVER));
    strcpy(m.response,"+MQTTAUTH: 1,\"test-device\",\"test-user\",\"******\"\nOK\n");
    CHECK(!Modem_Ml307cVerifyConfig(&m,MODEM_OP_AUTH));
    cfg=*m.config; cfg.username="test,user"; m.config=&cfg;
    strcpy(m.response,"+MQTTAUTH: 1,\"test-device\",\"test,user\",\"test-pass\",\"\"\nOK\n");
    CHECK(Modem_Ml307cVerifyConfig(&m,MODEM_OP_AUTH));
    strcpy(m.response,"+MQTTPUB: 1\n1,\"wrong\",0\nOK\n"); CHECK(!Modem_Ml307cVerifyConfig(&m,MODEM_OP_TOPIC_PUB));
    snprintf(m.response,sizeof(m.response),"+MQTTSUB: 1\n5,\"%s\",0\nOK\n",m.topic[MODEM_TOPIC_COMMAND].name);
    CHECK(!Modem_Ml307cVerifyConfig(&m,MODEM_OP_TOPIC_SUB));
    snprintf(m.response,sizeof(m.response),"+MQTTSUB: 1,5,\"%s\",1\nOK\n",m.topic[MODEM_TOPIC_COMMAND].name);
    CHECK(Modem_Ml307cVerifyConfig(&m,MODEM_OP_TOPIC_SUB));
    Modem_Component_Stop(&m); CHECK(!m.startup_check && !m.startup_response_overflow);
    puts("PASS startup parser: duplicate/missing/wrong QoS/masked auth rejected, quoted comma and inline list accepted");
}
/** @brief 核验失败后真实跑完完整迁移计划，确认恢复新配置而不只停在回退入口。 */
static void testStartupFullFallback(void) {
    ModemComponent m; unsigned loops=0U,reset=0U,pubs=0U; uint8_t old_slots=0x0EU; char reply[220];
    verifyBegin(&m); verifyUntil(&m,2U); verifyFeed(&m,"ERROR\r\n"); verifyNext(&m);
    while(!Modem_Component_IsReady(&m) && loops++<80U) {
        ModemStep const *step=&Modem_Ml307c_Backend.plan[m.plan_step];
        CHECK(!m.startup_check);
        /* 无该方向的主题槽会空转推进一拍，不能假设每次Process都发送。 */
        if(m.at.phase!=MODEM_AT_WAITING) { verifyNext(&m); continue; }
        switch(step->op) {
            case MODEM_OP_PUBLISH_SCAN: case MODEM_OP_PUBLISH_VERIFY: {
                unsigned id,i; verifyFeed(&m,"+MQTTPUB: 1\r\n");
                for(id=1U;id<=8U;++id) {
                    char const *topic=(old_slots&(1U<<(id-1U)))?"retired/topic":""; unsigned qos=0U;
                    for(i=0U;i<MODEM_TOPIC_COUNT;++i) {
                        if(m.topic[i].publish_id==id) { topic=m.topic[i].name; qos=m.topic[i].publish_qos; }
                    }
                    snprintf(reply,sizeof(reply),"%u,\"%s\",%u\r\n",id,topic,qos); verifyFeed(&m,reply);
                }
                CHECK(m.at.phase==MODEM_AT_WAITING); verifyFeed(&m,"OK\r\n"); break;
            }
            case MODEM_OP_PUBLISH_PRUNE: {
                unsigned id=(unsigned)m.topic_cursor+1U;
                CHECK(id>=2U && id<=4U && (old_slots&(1U<<(id-1U))));
                snprintf(reply,sizeof(reply),"AT+MQTTPUB=1,%u,\"\",0\r\n",id); CHECK(strcmp(last_command,reply)==0);
                snprintf(reply,sizeof(reply),"+MQTTPUB: 1,%u,\"\",0\r\n",id); verifyFeed(&m,reply);
                CHECK(m.at.phase==MODEM_AT_WAITING); old_slots&=(uint8_t)~(1U<<(id-1U));
                verifyFeed(&m,"OK\r\n"); break;
            }
            case MODEM_OP_SIM: verifyFeed(&m,"+IMSI: \"460001234567890\"\r\nOK\r\n"); break;
            case MODEM_OP_IDENTITY: verifyFeed(&m,"+IMEI: \"123456789012345\"\r\nOK\r\n"); break;
            case MODEM_OP_SIGNAL: verifyFeed(&m,"+CSQ: 21,99\r\nOK\r\n"); break;
            case MODEM_OP_REGISTRATION: verifyFeed(&m,"+CEREG: 1\r\nOK\r\n"); break;
            case MODEM_OP_ATTACHED: verifyFeed(&m,"+ISLINK: 1\r\nOK\r\n"); break;
            case MODEM_OP_TOPIC_SUB: case MODEM_OP_TOPIC_PUB: {
                ModemTopicSlot const *s=&m.topic[m.topic_cursor];
                if(step->op==MODEM_OP_TOPIC_PUB) { ++pubs; CHECK(s->publish_id==1U || s->publish_id==5U); }
                snprintf(reply,sizeof(reply),"%s 1,%u,\"%s\",%u\r\nOK\r\n",
                    step->op==MODEM_OP_TOPIC_SUB?"+MQTTSUB:":"+MQTTPUB:",
                    step->op==MODEM_OP_TOPIC_SUB?s->subscribe_id:s->publish_id,s->name,s->publish_qos);
                verifyFeed(&m,reply); break;
            }
            case MODEM_OP_CHANNEL_OPEN: ++reset; verifyFeed(&m,"+RESET\r\nOK\r\n"); break;
            case MODEM_OP_CHANNEL_STATE: verifyFeed(&m,"+DTUSTATE: 1,1\r\nOK\r\n"); break;
            default: verifyFeed(&m,"OK\r\n"); break;
        }
        verifyNext(&m);
    }
    CHECK(Modem_Component_IsReady(&m) && reset==1U && pubs==2U && old_slots==0U);
    verifyBegin(&m); verifyUntil(&m,1U); port_status=MODEM_PORT_BUSY;
    verifyReply(&m,MODEM_OP_SIGNAL); verifyNext(&m);
    for(loops=0U;loops<100U && m.state!=MODEM_COMPONENT_FAILED;++loops) {
        clock_ms+=1000U; Modem_Component_Process(&m);
    }
    CHECK(!m.startup_check && m.state==MODEM_COMPONENT_FAILED); port_status=MODEM_PORT_OK;
    puts("PASS startup fallback migration: old slots 2/3/4 cleared once, only publications 1/5, exact readback then reset; persistent UART busy terminates");
}
static void testStartupVerify(void) {
    testStartupReuse(); testStartupMismatch(); testStartupBoundaries(); testStartupNetworkWait(); testStartupParser();
    testStartupFullFallback();
    puts("startup verification tests: 6 groups passed (actual component and ML307C backend)");
}
#else
/** @brief 编译期关闭核验后，从首个AT直接走含旧发布槽迁移的完整连接计划。 */
static void testStartupVerify(void) {
    ModemComponent m; readyMl307c(&m); Modem_Component_Start(&m);
    CHECK(!m.startup_check && m.plan_step==0U && strcmp(last_command,"AT\r\n")==0);
    CHECK(Modem_Backend_Get()->plan_count==20U);
    puts("PASS startup verification disabled: full 20-step startup including publication migration selected");
}
#endif
#endif
