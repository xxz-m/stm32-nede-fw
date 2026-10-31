/* 主机测试层：真实ML307C发布路由迁移/读回/失败封闭；纯C模型，不证明实板AT兼容。
 * 由workflow_test.c包含，复用真实组件与串口替身，不纳入固件。 */
#if MODEM_COMPONENT_BACKEND == MODEM_BACKEND_ML307C
/** @brief 进入完整计划指定动作，覆盖实际AT引擎，避免只测试字符串生成。 */
static void routeBegin(ModemComponent *m,ModemOp op,uint8_t mask) {
    ModemBackend const *b=Modem_Backend_Get(); unsigned i;
    readyMl307c(m); Modem_Component_Start(m); ModemAt_Reset(&m->at);
    m->startup_check=false; m->publish_prune_mask=mask;
    for(i=0U;i<b->plan_count && b->plan[i].op!=op;++i) { }
    CHECK(i<b->plan_count); m->plan_step=(uint8_t)i; m->topic_cursor=0U;
    m->step_delay_active=false; startPlanStep(m,clock_ms);
}
static void routeFeed(ModemComponent *m,char const *reply) {
    feed(reply); do { Modem_Component_Process(m); } while(input_size);
}
static void routeNext(ModemComponent *m) {
    clock_ms+=MODEM_COMPONENT_AT_GAP_MS+1U; Modem_Component_Process(m);
}
/** @brief 清单使用真实主题/稳定槽号，空槽保留手册的多行格式。 */
static void routeList(ModemComponent *m,uint8_t extra) {
    char reply[220]; unsigned id,i;
    routeFeed(m,"+MQTTPUB: 1\r\n");
    for(id=1U;id<=8U;++id) {
        char const *name=(extra&(1U<<(id-1U)))?"retired/topic":""; unsigned qos=0U;
        for(i=0U;i<MODEM_TOPIC_COUNT;++i) {
            if(m->topic[i].publish_id==id) { name=m->topic[i].name; qos=m->topic[i].publish_qos; }
        }
        snprintf(reply,sizeof(reply),"%u,\"%s\",%u\r\n",id,name,qos); routeFeed(m,reply);
    }
}
static void testPublishRouteScan(void) {
    ModemComponent m;
    routeBegin(&m,MODEM_OP_PUBLISH_SCAN,0U); routeList(&m,0x0EU);
    routeFeed(&m,"+NET: \"OK\"\r\n"); CHECK(m.at.phase==MODEM_AT_WAITING && m.publish_prune_mask==0U);
    routeFeed(&m,"OK\r\n"); CHECK(m.publish_prune_mask==0x0EU); routeNext(&m);
    CHECK(strcmp(last_command,"AT+MQTTPUB=1,2,\"\",0\r\n")==0);
    routeBegin(&m,MODEM_OP_PUBLISH_SCAN,0U); routeList(&m,0U); routeFeed(&m,"OK\r\n"); routeNext(&m);
    CHECK(m.publish_prune_mask==0U && strstr(last_command,"/properties/report\",0\r\n"));
    CHECK(Modem_Backend_Get()->plan[m.plan_step].op==MODEM_OP_TOPIC_PUB);
    routeBegin(&m,MODEM_OP_PUBLISH_SCAN,0U); routeFeed(&m,"+MQTTPUB: 2\r\n2,\"unrelated\",0\r\nOK\r\n");
    CHECK(m.state==MODEM_COMPONENT_FAILED && m.publish_prune_mask==0U);
    routeBegin(&m,MODEM_OP_PUBLISH_SCAN,0U); routeFeed(&m,"+MQTTPUB: 1\r\n2,\"old\",0\r\n2,\"duplicate\",0\r\nOK\r\n");
    CHECK(m.state==MODEM_COMPONENT_FAILED && m.publish_prune_mask==0U);
    puts("PASS publication scan: final OK/NET isolation, old-slot mask, clean slots skip writes, foreign channel and duplicates reject");
}
static void testPublishRouteFailure(void) {
    ModemComponent m; unsigned i;
    char const *bad[]={"OK\r\n","ERROR\r\n","+MQTTPUB: 2,2,\"\",0\r\nOK\r\n",
        "+MQTTPUB: 1,3,\"\",0\r\nOK\r\n","+MQTTPUB: 1,2,\"still-present\",0\r\nOK\r\n",
        "+MQTTPUB: 1,2,\"\",1\r\nOK\r\n"};
    for(i=0U;i<sizeof(bad)/sizeof(bad[0]);++i) {
        routeBegin(&m,MODEM_OP_PUBLISH_PRUNE,2U); routeFeed(&m,bad[i]);
        CHECK(m.state==MODEM_COMPONENT_FAILED && strstr(last_command,"AT+RESET")==NULL);
    }
    routeBegin(&m,MODEM_OP_PUBLISH_PRUNE,2U); routeFeed(&m,"+MQTTPUB: 1,2,\"\",0\r\n");
    CHECK(m.at.phase==MODEM_AT_WAITING); routeFeed(&m,"OK\r\n"); CHECK(m.state!=MODEM_COMPONENT_FAILED);
    routeBegin(&m,MODEM_OP_PUBLISH_SCAN,0U); clock_ms+=MODEM_COMPONENT_CONFIG_TIMEOUT_MS;
    Modem_Component_Process(&m); CHECK(m.state==MODEM_COMPONENT_FAILED);
    routeBegin(&m,MODEM_OP_PUBLISH_SCAN,0U);
    for(i=0U;i<10U;++i) { routeFeed(&m,"+OTHER: 012345678901234567890123456789012345678901234567890123456789\r\n"); }
    routeFeed(&m,"+MQTTPUB: 1\r\nOK\r\n"); CHECK(m.state==MODEM_COMPONENT_FAILED);
    puts("PASS publication cleanup fails closed: no echo/error/wrong slot/channel/nonempty/QoS, timeout and overflow never reach reset/ready");
}
static void testPublishRouteReadback(void) {
    ModemComponent m;
    routeBegin(&m,MODEM_OP_PUBLISH_VERIFY,0U); routeList(&m,2U); routeFeed(&m,"OK\r\n");
    CHECK(m.state==MODEM_COMPONENT_FAILED && strstr(last_command,"AT+RESET")==NULL);
    routeBegin(&m,MODEM_OP_PUBLISH_VERIFY,0U); routeList(&m,0U);
    CHECK(m.at.phase==MODEM_AT_WAITING); routeFeed(&m,"OK\r\n"); routeNext(&m);
    CHECK(strcmp(last_command,"AT+RESET\r\n")==0 && !Modem_Component_IsReady(&m));
    Modem_Component_Stop(&m); CHECK(m.publish_prune_mask==0U);
    puts("PASS publication readback: stale route prevents activation, exact two active slots plus empty unused slots allow reset; stop clears migration state");
}
static void testPublishRoutes(void) {
    testPublishRouteScan(); testPublishRouteFailure(); testPublishRouteReadback();
    puts("publication route tests: 3 groups passed (actual component and ML307C backend)");
}
#endif
