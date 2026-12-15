#pragma once
#include <Arduino.h>
#include <Wire.h>
// One owner only. Uses PN532 I2C framing, never SPI or TFT GPIO.
class Pn532Bus {
public:
  explicit Pn532Bus(TwoWire& bus): wire(bus) {}
  enum Result { EMPTY, CARD, ERROR };
  bool configure();
  Result scan(uint8_t* uid, uint8_t& length);
  void abortCommand();
  const char* error() const { return lastError; }
private:
  TwoWire& wire;
  const char* lastError = "none";
  bool fail(const char* why) { lastError=why; return false; }
  bool write(const uint8_t* bytes, size_t n);
  bool waitReady(uint32_t timeout);
  bool read(uint8_t* bytes, size_t n);
  bool command(const uint8_t* cmd,size_t n,uint8_t* payload,size_t& length,uint32_t timeout);
};
