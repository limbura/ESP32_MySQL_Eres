#pragma once
#include "Arduino.h"
class Client {
public:
  virtual ~Client() = default;
  virtual int connect(const char*, uint16_t) = 0;
  virtual int connected() = 0;
  virtual int available() = 0;
  virtual int read() = 0;
  virtual size_t write(const uint8_t*, size_t) = 0;
  virtual void stop() = 0;
  virtual void flush() = 0;
};
