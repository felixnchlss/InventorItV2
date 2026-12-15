#include "pn532_bus.h"
#include <string.h>
namespace {
constexpr uint8_t ADDRESS=0x24;
constexpr uint8_t ACK[]={0,0,0xFF,0,0xFF,0};
}
bool Pn532Bus::write(const uint8_t* bytes,size_t n) {
  wire.beginTransmission(ADDRESS);
  size_t written=wire.write(bytes,n);
  uint8_t rc=wire.endTransmission();
  if(written!=n || rc!=0) { Serial.printf("[RFID] I2C write rc=%u\n",rc); return fail("I2C write failed"); }
  return true;
}
void Pn532Bus::abortCommand() { write(ACK,sizeof(ACK)); delay(20); }
bool Pn532Bus::waitReady(uint32_t timeout) {
  const uint32_t started=millis();
  unsigned shortReads=0, busyReads=0, invalidReads=0;
  do {
    // A temporary NACK/short read is not a fatal error. Always issue STOP.
    const size_t got=wire.requestFrom(ADDRESS,size_t(1),true);
    if(got==1 && wire.available()) {
      const int status=wire.read();
      if(status==1) return true;
      if(status==0) ++busyReads;
      else ++invalidReads;
    } else {
      ++shortReads;
    }
    while(wire.available()) wire.read();
    delay(10);
  } while(millis()-started<timeout);
  Serial.printf("[RFID] Ready timeout: short=%u busy=%u invalid=%u elapsed=%lu ms\n",
    shortReads,busyReads,invalidReads,(unsigned long)(millis()-started));
  return fail(shortReads && !busyReads && !invalidReads ?
    "I2C status read timeout" : "PN532 response timeout");
}
bool Pn532Bus::read(uint8_t* bytes,size_t n) {
  // Each I2C data read begins with the ready/status byte.
  size_t got=wire.requestFrom(ADDRESS,n+1,true);
  if(got!=n+1) { while(wire.available())wire.read(); return fail("Short I2C frame"); }
  int status=wire.read();
  for(size_t i=0;i<n;++i) bytes[i]=uint8_t(wire.read());
  return status==1 ? true : fail("Frame not ready");
}
bool Pn532Bus::command(const uint8_t* cmd,size_t n,uint8_t* payload,size_t& length,uint32_t timeout) {
  lastError="none"; length=0;
  if(n==0||n>16)return fail("Bad command length");
  uint8_t tx[24]={0,0,0xFF};
  tx[3]=uint8_t(n+1);tx[4]=uint8_t(0-tx[3]);tx[5]=0xD4;
  uint8_t sum=0xD4;
  for(size_t i=0;i<n;++i){tx[6+i]=cmd[i];sum+=cmd[i];}
  tx[6+n]=uint8_t(0-sum);tx[7+n]=0;
  if(!write(tx,n+8))return false;
  delay(5); // PN532 needs settling time after the command write.
  if(!waitReady(1000)) {
    Serial.printf("[RFID] CMD 0x%02X: waiting for ACK failed\n",cmd[0]);
    return false;
  }
  uint8_t ack[6];
  if(!read(ack,sizeof(ack)))return false;
  if(memcmp(ack,ACK,sizeof(ACK))!=0)return fail("Bad PN532 ACK frame");
  delay(5); // Allow response to become available after reading ACK.
  if(!waitReady(timeout)) {
    Serial.printf("[RFID] CMD 0x%02X: waiting for response failed\n",cmd[0]);
    return false;
  }
  // ESP32 Wire buffer supports 65 bytes (status + 64). ISO14443A UID/ATS fit.
  uint8_t frame[64]={};
  // RFConfiguration has no response payload: its normal frame is 9 bytes.
  const size_t frameSize=(cmd[0]==0x32)?9:sizeof(frame);
  if(!read(frame,frameSize))return false;
  if(frame[0]!=0||frame[1]!=0||frame[2]!=0xFF)return fail("Bad response preamble");
  size_t len=frame[3];
  if(len<2||len+7>frameSize||uint8_t(frame[3]+frame[4])!=0)return fail("Bad response length");
  if(frame[5]!=0xD5||frame[6]!=uint8_t(cmd[0]+1))return fail("Unexpected response command");
  sum=0;for(size_t i=5;i<=5+len;++i)sum+=frame[i];
  if(sum!=0||frame[6+len]!=0)return fail("Bad response checksum");
  length=len-2; memcpy(payload,frame+7,length);
  return true;
}
bool Pn532Bus::configure() {
  // RFConfiguration, MaxRetries: finite passive activation, allowing card removal.
  // Unlike the old library call, consume and validate the response as well as ACK.
  const uint8_t cmd[]={0x32,0x05,0xFF,0x01,0x00};
  uint8_t payload[64]; size_t length=0;
  delay(30); // Finish settling after Adafruit SAMConfig.
  Serial.println("[RFID] Configuring finite passive retries (RFConfiguration)");
  if(!command(cmd,sizeof(cmd),payload,length,1500))return false;
  if(length!=0)return fail("Unexpected RFConfiguration payload");
  Serial.println("[RFID] RFConfiguration OK");
  return true;
}
Pn532Bus::Result Pn532Bus::scan(uint8_t* uid,uint8_t& length) {
  length=0;
  const uint8_t cmd[]={0x4A,0x01,0x00}; // InListPassiveTarget, ISO14443A
  uint8_t payload[64]; size_t n=0;
  if(!command(cmd,sizeof(cmd),payload,n,1500))return ERROR;
  if(n<1){fail("Missing target count");return ERROR;}
  if(payload[0]==0)return EMPTY;
  // NbTg, Tg, SENS_RES (2), SEL_RES, NFCIDLength, NFCID...
  if(payload[0]!=1||n<6){fail("Invalid target response");return ERROR;}
  uint8_t k=payload[5];
  if((k!=4&&k!=7&&k!=10)||n<size_t(6+k)){fail("Invalid UID length");return ERROR;}
  memcpy(uid,payload+6,k);length=k;return CARD;
}
