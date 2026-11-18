#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
using byte = uint8_t;
#ifdef MYSQL_LIVE_TEST
#include <chrono>
#include <thread>
inline uint32_t millis() {
  return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline void delay(uint32_t n) { std::this_thread::sleep_for(std::chrono::milliseconds(n)); }
inline void yield() { std::this_thread::yield(); }
#else
extern uint32_t test_clock;
inline uint32_t millis() { return test_clock; }
inline void delay(uint32_t n) { test_clock += n; }
inline void yield() { ++test_clock; }
#endif
#define strlen_P strlen
#define pgm_read_byte_near(p) (*(const uint8_t*)(p))
#define HEX 16
class String {
  std::string value;
public:
  String(unsigned n, int = 10) : value(std::to_string(n)) {}
  String& operator+=(const char* s) { value += s; return *this; }
  String& operator+=(const String& s) { value += s.value; return *this; }
  const char* c_str() const { return value.c_str(); }
};
class IPAddress {
public:
  byte operator[](int) const { return 127; }
};
#define PROGMEM
struct TestSerial {
  template<class T> void print(const T&) {}
  template<class T> void println(const T&) {}
};
static TestSerial Serial;
