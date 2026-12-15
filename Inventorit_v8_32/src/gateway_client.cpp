#include "gateway_client.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_system.h>
#include <sys/time.h>
#include <time.h>
#include <stdio.h>
#include <utility>
constexpr unsigned IU_MAX_REQUEST=16384, IU_MAX_REPLY=4096;
inline uint32_t iuCrc(const String& s){uint32_t crc=0xFFFFFFFFu;for(unsigned i=0;i<s.length();i++){crc^=(uint8_t)s[i];for(int j=0;j<8;j++)crc=(crc>>1)^((crc&1)?0xEDB88320u:0u);}return ~crc;}
// Bounded header reader. Blank lines are synchronization markers.
inline bool iuLine(HardwareSerial& port,char* dst,size_t cap,uint32_t start,uint32_t timeout){
  size_t n=0;bool over=false;
  while(millis()-start<timeout){
    int b=port.read();if(b<0){delay(1);continue;}
    if(b=='\n'){if(n&&!over){dst[n]=0;return true;}n=0;over=false;continue;}
    if(b=='\r')continue;
    if(n+1<cap&&!over)dst[n++]=char(b);else over=true;
  }return false;
}
inline bool iuBody(HardwareSerial& port,String& dst,unsigned n,uint32_t start,uint32_t timeout){
  dst="";if(n&&!dst.reserve(n+1))return false;
  while(dst.length()<n&&millis()-start<timeout){int b=port.read();if(b<0){delay(1);continue;}if(!dst.concat((char)b))return false;}
  if(dst.length()!=n)return false;
  while(millis()-start<timeout){int b=port.read();if(b<0){delay(1);continue;}return b=='\n';}return false;
}



class GatewayTransport {
  HardwareSerial link{2};
  bool started=false, online=false;
  uint32_t lastPing=0;
  bool exchange(const char* method,const char* path,const String& body,
                int& code,String& reply,uint32_t timeout,bool debug=false) {
    code=0; reply="";
    if(!started) return false;
    unsigned discarded=0;while(link.available()){link.read();++discarded;}
    if(debug&&discarded)Serial.printf("[UART RX] discarded stale bytes=%u\n",discarded);
    unsigned long id=(unsigned long)esp_random();
    link.printf("\nIQ1 %lu %s %s %u %08lX\n",id,method,path,(unsigned)body.length(),(unsigned long)iuCrc(body));
    if(debug)Serial.printf("[UART TX] id=%lu method=%s timeout=%lu ms\n",id,method,(unsigned long)timeout);
    if(body.length()) link.write((const uint8_t*)body.c_str(),body.length());
    link.write('\n');
    uint32_t start=millis(); char line[180];
    while(millis()-start<timeout) {
      if(!iuLine(link,line,sizeof(line),start,timeout)){if(debug)Serial.println("[UART RX] no complete response header");break;}
      unsigned long rid=0, epoch=0, checksum=0; int status=0,net=0; unsigned n=0;
      if(sscanf(line,"IR1 %lu %d %d %lu %u %lx",&rid,&status,&net,&epoch,&n,&checksum)!=6){if(debug)Serial.println("[UART RX] invalid response header");continue;}
      if(n>IU_MAX_REPLY){if(debug)Serial.println("[UART RX] oversized response");break;}
      String tmp;
      if(!iuBody(link,tmp,n,start,timeout)){if(debug)Serial.println("[UART RX] incomplete response body");break;}
      if(rid!=id || iuCrc(tmp)!=(uint32_t)checksum){if(debug)Serial.println("[UART RX] response ID or CRC mismatch");continue;}
      if(debug)Serial.printf("[UART RX] id=%lu HTTP=%d net=%d\n",rid,status,net);
      online=net==1;
      if(epoch>=1700000000UL) { struct timeval tv={(time_t)epoch,0}; settimeofday(&tv,nullptr); }
      code=status; reply=std::move(tmp); return true;
    }
    online=false; return false;
  }
public:
  bool call(const char* op, JsonDocument& args, JsonDocument& result, String& error, uint32_t timeout=60000){
    error="";result.clear();String payload, response;int code=0;
    size_t n=measureJson(args);
    if(args.overflowed()||n>IU_MAX_REQUEST||!payload.reserve(n+1)||serializeJson(args,payload)!=n){error="RPC JSON too large / allocation failed";return false;}
    if(!exchange("RPC",op,payload,code,response,timeout,true)){error="C3 UART timeout; write outcome unknown";return false;}
    lastPing=millis();
    if(deserializeJson(result,response)){error="Invalid C3 response; write outcome unknown";return false;}
    if(code!=200){error=String(result["error"]|"C3 request failed");return false;}
    return true;
  }
  void begin(){if(started)return;link.setRxBufferSize(2048);link.begin(115200,SERIAL_8N1,16,26);setenv("TZ","WIB-7",1);tzset();started=true;Serial.println("[UART] Main RX16 TX26, 115200 8N1");}
  bool ready() const {return started&&online;}
  void poll(bool force=false){
    if(!started)return;
    if(!force && millis()-lastPing<(online?20000UL:3000UL)) return;
    lastPing=millis();int code;String reply;
    bool was=online;
    bool ok=exchange("PING","/","",code,reply,force?2500:1000,force);
    if(!ok || code!=200) online=false;
    if(ok && code==200){
      JsonDocument info;
      if(deserializeJson(info,reply) || (info["rpcVersion"] | 0)!=9){
        online=false;
        if(force||was) Serial.println("[UART] Firmware mismatch: upload V9 to C3");
      }
    }
    if(force||was!=online) Serial.printf("[C3] UART=%d network/time ready=%d HTTP=%d %s\n",ok,online,code,reply.c_str());
  }
};

inline void putTool(JsonObject obj,const HandheldTool& item){obj["barcode"]=item.barcode;obj["name"]=item.name;obj["status"]=item.status;obj["borrowerID"]=item.borrowerID;obj["borrowerName"]=item.borrowerName;}
inline bool getTool(JsonVariantConst obj,HandheldTool& item){
  if(!obj.is<JsonObjectConst>())return false;
  const char* keys[]={"barcode","name","status","borrowerID","borrowerName"};
  for(const char* k:keys)if(!obj[k].is<const char*>())return false;
  item.barcode=obj["barcode"].as<String>();item.name=obj["name"].as<String>();item.status=obj["status"].as<String>();item.borrowerID=obj["borrowerID"].as<String>();item.borrowerName=obj["borrowerName"].as<String>();return item.barcode.length()>0;
}

static GatewayTransport gateway;
static String studentError;
void Gateway_Init(){gateway.begin();}
void Gateway_Poll(bool force){gateway.poll(force);}
bool Gateway_Ready(){return gateway.ready();}
String FB_LastStudentError(){return studentError;}
static bool invoke(const char* op,JsonDocument& args,JsonDocument& res,String& err,uint32_t timeout=60000){
  if(!gateway.call(op,args,res,err,timeout))return false;
  if(!(res["ok"]|false)){err=String(res["error"]|"C3 operation failed");return false;}
  return true;
}
String FB_GetNIM(String uid){JsonDocument a,r;a["uid"]=uid;if(!invoke("/GET_NIM",a,r,studentError))return "";return r["nim"].as<String>();}
bool FB_GetStudent(String nim,String& name,bool& isCheckedIn){JsonDocument a,r;a["nim"]=nim;name="";if(!invoke("/GET_STUDENT",a,r,studentError)||!r["checkedIn"].is<bool>())return false;name=r["name"].as<String>();isCheckedIn=r["checkedIn"].as<bool>();return name.length()>0;}
bool FB_SetAttendance(String nim,bool isCheckIn,int purpose,String dateStr){JsonDocument a,r;a["nim"]=nim;a["checkIn"]=isCheckIn;a["purpose"]=purpose;a["date"]=dateStr;return invoke("/ATTENDANCE",a,r,studentError);}
void FB_DiagnoseCardKeys(String uid){JsonDocument a,r;a["uid"]=uid;if(invoke("/DIAG_CARD",a,r,studentError))Serial.println("[DB] Card diagnostic complete; see C3 monitor");else Serial.println("[DB] "+studentError);}
bool FB_ReadHandheld(const String& barcode,HandheldTool& item,String& error){JsonDocument a,r;a["barcode"]=barcode;if(!invoke("/READ_TOOL",a,r,error))return false;if(!getTool(r["item"],item)){error="Invalid tool response";return false;}return true;}
bool FB_VerifyHandheld(const String& batchId,String& error){JsonDocument a,r;a["batch"]=batchId;return invoke("/VERIFY_BATCH",a,r,error);}
static HandheldCommitResult batch(const char* op,const HandheldTool* items,int count,const String& nim,const String& name,const String& id,String& error){
  if(count<1||count>MAX_HANDHELD_TOOLS){error="Invalid batch count";return HC_REJECTED;}
  JsonDocument a,r;a["nim"]=nim;a["name"]=name;a["batch"]=id;JsonArray arr=a["items"].to<JsonArray>();for(int i=0;i<count;i++)putTool(arr.add<JsonObject>(),items[i]);
  if(a.overflowed()){error="Batch allocation failed";return HC_REJECTED;}
  // A batch can require up to 12 reads before one atomic write. No automatic retry.
  if(!gateway.call(op,a,r,error,180000))return HC_UNCERTAIN;
  int v=r["commit"]|-1;error=String(r["error"]|"");
  if(v==HC_SAVED)return HC_SAVED;if(v==HC_REJECTED)return HC_REJECTED;
  if(!error.length())error="Batch outcome unknown";return HC_UNCERTAIN;
}
HandheldCommitResult FB_CommitHandheld(const HandheldTool* items,int count,const String& nim,const String& name,const String& batchId,String& error){return batch("/BORROW_BATCH",items,count,nim,name,batchId,error);}
HandheldCommitResult FB_CommitReturnHandheld(const HandheldTool* items,int count,const String& batchId,String& error){return batch("/RETURN_BATCH",items,count,"","",batchId,error);}
bool Gateway_PrinterName(const String& id,String& name){JsonDocument a,r;String error;a["id"]=id;if(!invoke("/PRINTER_NAME",a,r,error))return false;name=r["name"].as<String>();return name.length()>0;}
bool Gateway_PrinterLog(const PrinterTestSession& data,String& error){JsonDocument a,r;a["uid"]=data.cardUid;a["nim"]=data.nim;a["name"]=data.studentName;a["id"]=data.toolId;a["printer"]=data.printerName;a["purpose"]=data.purposeIndex;a["material"]=data.material;a["hours"]=data.hours;a["minutes"]=data.minutes;a["grams"]=data.grams;return invoke("/PRINTER_LOG",a,r,error);}
