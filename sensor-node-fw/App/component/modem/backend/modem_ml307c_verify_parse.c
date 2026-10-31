/* Component内部层：度云ML307C配置读回严格比对；标准C，无HAL/QP依赖。
 * 仅保存字符串视图，不分配内存；认证字段只比较，不新增日志。 */
#include "modem_ml307c_verify.h"
#include <string.h>
#if MODEM_COMPONENT_BACKEND == MODEM_BACKEND_ML307C
typedef struct { char const *text; size_t length; } Field;
/** @brief 拆一行CSV，保留引号内空格与逗号；拒绝未闭合引号和超额字段。 */
static unsigned fields(char const *p,char const *end,Field *out,unsigned capacity) {
    unsigned count=0U;
    while(p<end) {
        char const *start,*stop;
        if(count==capacity) { return 0U; }
        while(p<end && (*p==' ' || *p=='\t')) { ++p; }
        if(p<end && *p=='"') {
            start=++p; while(p<end && *p!='"') { ++p; }
            if(p==end) { return 0U; } stop=p++;
        } else {
            start=p; while(p<end && *p!=',') { ++p; } stop=p;
            while(stop>start && (stop[-1]==' ' || stop[-1]=='\t')) { --stop; }
        }
        out[count].text=start; out[count++].length=(size_t)(stop-start);
        while(p<end && (*p==' ' || *p=='\t')) { ++p; }
        if(p==end) { return count; }
        if(*p++!=',' || p==end) { return 0U; }
    }
    return count;
}
static bool same(Field f,char const *expected) {
    return expected && strlen(expected)==f.length && memcmp(f.text,expected,f.length)==0;
}
static bool number(Field f,uint32_t *out) {
    size_t i; uint32_t value=0U;
    if(!f.length) { return false; }
    for(i=0U;i<f.length;++i) {
        unsigned digit=(unsigned char)f.text[i]-'0';
        if(digit>9U || value>(UINT32_MAX-digit)/10U) { return false; }
        value=value*10U+digit;
    }
    *out=value; return true;
}
static bool equalsNumber(Field f,uint32_t expected) {
    uint32_t value; return number(f,&value) && value==expected;
}
/** @brief 配置项必须有且只有一条本命令应答，其他URC不参与字段匹配。 */
static unsigned single(char const *response,char const *prefix,Field *out) {
    char const *line=response; unsigned result=0U; size_t length=strlen(prefix);
    while(*line) {
        char const *end=line+strcspn(line,"\r\n");
        if((size_t)(end-line)>=length && strncmp(line,prefix,length)==0) {
            if(result) { return 0U; }
            result=fields(line+length,end,out,6U);
            if(!result) { return 0U; }
        }
        line=end; while(*line=='\r' || *line=='\n') { ++line; }
    }
    return result;
}
/** @brief 主题只按通道、序号、完整主题及QoS匹配，不使用子串。 */
static bool topics(ModemComponent const *m,ModemOp op,bool exact,uint8_t *unused) {
    char const *prefix=op==MODEM_OP_TOPIC_SUB?"+MQTTSUB:":"+MQTTPUB:";
    char const *line=m->response; size_t length=strlen(prefix);
    bool header=false; uint16_t matched=0U,required=0U; unsigned seen=0U,i;
    for(i=0U;i<MODEM_TOPIC_COUNT;++i) {
        ModemTopicSlot const *s=&m->topic[i];
        if(s->registered && (op==MODEM_OP_TOPIC_SUB?s->subscribe_id:s->publish_id)) { required|=(uint16_t)(1U<<i); }
    }
    while(*line) {
        char const *end=line+strcspn(line,"\r\n"),*p=line;
        Field f[6]; unsigned count=0U,offset=0U;
        if((size_t)(end-line)>=length && strncmp(line,prefix,length)==0) {
            count=fields(line+length,end,f,6U);
            if(!count || !equalsNumber(f[0],1U)) { return false; }
            header=true; if(count==1U) { goto next; } offset=1U;
        } else {
            while(p<end && (*p==' ' || *p=='\t')) { ++p; }
            if(p<end && *p>='0' && *p<='9') {
                if(!header) { return false; } count=fields(p,end,f,6U);
            } else { goto next; }
        }
        if(count!=offset+3U) { return false; }
        {
            uint32_t id,qos;
            bool wanted_id=false;
            if(!number(f[offset],&id) || id<1U || id>8U ||
               !number(f[offset+2U],&qos) || qos>2U || (seen&(1U<<id))) { return false; }
            seen|=1U<<id;
            for(i=0U;i<MODEM_TOPIC_COUNT;++i) {
                ModemTopicSlot const *s=&m->topic[i];
                unsigned wanted=op==MODEM_OP_TOPIC_SUB?s->subscribe_id:s->publish_id;
                if(s->registered && wanted==id) {
                    wanted_id=true;
                    if(exact && (!same(f[offset+1U],s->name) || qos!=s->publish_qos)) { return false; }
                    matched|=(uint16_t)(1U<<i);
                }
            }
            if(op==MODEM_OP_TOPIC_PUB && !wanted_id && f[offset+1U].length) {
                if(exact) { return false; }
                if(unused) { *unused|=(uint8_t)(1U<<(id-1U)); }
            }
        }
next:
        line=end; while(*line=='\r' || *line=='\n') { ++line; }
    }
    return header && (!exact || matched==required);
}
/** @brief 修改前完整扫描本业务通道；只记录非空且不再使用的槽，错包不允许清理。 */
bool Modem_Ml307cPublishScan(ModemComponent *m) {
    uint8_t unused=0U;
    m->publish_prune_mask=0U;
    if(m->startup_response_overflow || !topics(m,MODEM_OP_TOPIC_PUB,false,&unused)) { return false; }
    m->publish_prune_mask=unused; return true;
}
/** @brief 清空应答必须准确指向当前槽且回显空主题/零QoS；最终还会整表读回。 */
bool Modem_Ml307cPublishPruned(ModemComponent const *m) {
    Field f[6];
    return !m->startup_response_overflow && m->topic_cursor<8U &&
        single(m->response,"+MQTTPUB:",f)==4U && equalsNumber(f[0],1U) &&
        equalsNumber(f[1],(uint32_t)m->topic_cursor+1U) && same(f[2],"") && equalsNumber(f[3],0U);
}
/** @brief 读不到或读回值不一致时保守回退；认证掩码不能当作已匹配。 */
bool Modem_Ml307cVerifyConfig(ModemComponent const *m,ModemOp op) {
    Field f[6]; unsigned count;
    if(m->startup_response_overflow) { return false; }
    switch(op) {
        case MODEM_OP_TASK:
            return single(m->response,"+DTUTASK:",f)==3U && equalsNumber(f[0],1U) && equalsNumber(f[1],1U) && same(f[2],"MQTT");
        case MODEM_OP_SERVER:
            return single(m->response,"+MQTT:",f)==3U && equalsNumber(f[0],1U) && same(f[1],m->config->host) && equalsNumber(f[2],m->config->port);
        case MODEM_OP_PLATFORM:
            return single(m->response,"+MQTTPLATFORM:",f)==2U && equalsNumber(f[0],1U) && same(f[1],"normal");
        case MODEM_OP_AUTH:
            count=single(m->response,"+MQTTAUTH:",f);
            return (count==4U || (count==5U && same(f[4],""))) && equalsNumber(f[0],1U) &&
                   same(f[1],m->config->device_id) && same(f[2],m->config->username) && same(f[3],m->config->password);
        case MODEM_OP_MSGHEAD:
            return single(m->response,"+DTUMSGHEAD:",f)==1U && equalsNumber(f[0],1U);
        case MODEM_OP_ROUTE_DOWN:
            return single(m->response,"+DTUPSDN:",f)==2U && equalsNumber(f[0],1U) && same(f[1],"6[1:2]");
        case MODEM_OP_CHANNEL_STATE:
            return single(m->response,"+DTUSTATE:",f)==2U && equalsNumber(f[0],1U) && equalsNumber(f[1],1U);
        case MODEM_OP_TOPIC_SUB: case MODEM_OP_TOPIC_PUB: return topics(m,op,true,0);
        default: return false;
    }
}
#endif
