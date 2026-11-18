#include <cassert>
#include <iostream>
#include <vector>
#include <deque>
#include <functional>
#include <algorithm>
#include <limits>
#include "Arduino.h"
uint32_t test_clock = 0;
static int allocation_budget = -1;
static int live_allocations = 0;
static bool alloc_ok() { return allocation_budget < 0 || allocation_budget-- > 0; }
static void* checked_malloc(size_t n) { void* p = alloc_ok() ? std::malloc(n) : nullptr; if(p) ++live_allocations; return p; }
static void* checked_calloc(size_t n, size_t s) { void* p = alloc_ok() ? std::calloc(n,s) : nullptr; if(p) ++live_allocations; return p; }
static void* checked_realloc(void* p, size_t n) { bool fresh = !p; void* next = alloc_ok() ? std::realloc(p,n) : nullptr; if(next && fresh) ++live_allocations; return next; }
static void checked_free(void* p) { if(p) --live_allocations; std::free(p); }
#define free checked_free
#define malloc checked_malloc
#define calloc checked_calloc
#define realloc checked_realloc
#define _ESP32_MYSQL_LOGLEVEL_ 0
#define ESP32_MYSQL_DATA_TIMEOUT 40U
#include "ESP32_MySQL.hpp"
#include "ESP32_MySQL_Encrypt_Sha1_Impl.h"
#include "ESP32_MySQL_Packet_Impl.h"
#include "ESP32_MySQL_Connection_Impl.h"
#include "ESP32_MySQL_Query_Impl.h"
#undef free
#undef malloc
#undef calloc
#undef realloc
using Bytes = std::vector<byte>;
static void append(Bytes& a, const Bytes& b) { a.insert(a.end(),b.begin(),b.end()); }
static Bytes packet(byte seq, Bytes body) {
  Bytes out = {byte(body.size()),byte(body.size()>>8),byte(body.size()>>16),seq}; append(out,body); return out;
}
static Bytes ok(uint16_t status=2) { return {0,0,0,byte(status),byte(status>>8),0,0}; }
static Bytes eof(uint16_t status=2) { return {254,0,0,byte(status),byte(status>>8)}; }
static Bytes err() { return {255,0x28,4,'#','4','2','0','0','0','e','r','r'}; }
static Bytes text(const std::string& s) {
  Bytes b;
  if(s.size()<251) b.push_back(byte(s.size()));
  else { b={252,byte(s.size()),byte(s.size()>>8)}; }
  b.insert(b.end(),s.begin(),s.end()); return b;
}
static Bytes field() {
  Bytes b;
  for(auto s: {"def","db","table","table","name","name"}) append(b,text(s));
  append(b,{12,45,0,255,0,0,0,253,0,0,0,0,0}); return b;
}
static Bytes result(byte& seq, const std::vector<Bytes>& rows, uint16_t status=2, int count=1) {
  Bytes b=packet(seq++,{byte(count)});
  for(int i=0;i<count;++i) append(b,packet(seq++,field()));
  append(b,packet(seq++,eof()));
  for(auto& row: rows) append(b,packet(seq++,row));
  append(b,packet(seq++,eof(status))); return b;
}
static Bytes handshake() {
  Bytes b={10,'8','.','0',0,1,0,0,0};
  append(b,{'1','2','3','4','5','6','7','8',0,0xff,0xff,45,2,0,0xff,0xff,21});
  b.resize(b.size()+10,0);
  append(b,{'a','b','c','d','e','f','g','h','i','j','k','l',0});
  append(b,{'m','y','s','q','l','_','n','a','t','i','v','e','_','p','a','s','s','w','o','r','d',0});
  return packet(0,b);
}
struct Fake : Client {
  struct Item { uint32_t at; byte value; };
  std::deque<Item> input;
  bool online=false;
  size_t short_write=SIZE_MAX;
  int writes=0, connects=0, stops=0;
  bool connect_ok=true, drop_empty=false;
  Bytes greeting=handshake(), auth=packet(2,ok()), reply;
  uint32_t spacing=0, initial_delay=0;
  std::vector<Bytes> sent;
  void enqueue(const Bytes& b, uint32_t interval=0,uint32_t wait=0) {
    uint32_t at=test_clock+wait;
    for(byte v:b) { input.push_back({at,v}); at+=interval; }
  }
  int connect(const char*,uint16_t) override { ++connects; online=connect_ok; if(online) enqueue(greeting); return online; }
  int connected() override { return online && !(drop_empty && input.empty()); }
  int available() override { int n=0; for(auto x: input) { if(int32_t(test_clock-x.at)<0) break; ++n; } return n; }
  int read() override { if(!available())return -1; byte v=input.front().value; input.pop_front(); return v; }
  size_t write(const byte* b,size_t n) override {
    ++writes; sent.emplace_back(b,b+n);
    if(short_write!=SIZE_MAX) return std::min(n,short_write);
    if(b[3]==1) enqueue(auth); else enqueue(reply,spacing,initial_delay);
    return n;
  }
  void stop() override { ++stops; online=false; input.clear(); }
  void flush() override { assert(false && "flush is not a receive drain"); }
};
static char user[]="user", pass[]="password";
static void login(ESP32_MySQL_Connection& c) { assert(c.connectNonBlocking("db",3306,user,pass)==RESULT_OK); assert(c.connected()); }
static int cases=0;
static void run(const char* name, const std::function<void()>& test) {
  test_clock=0; allocation_budget=-1; test(); assert(live_allocations==0); ++cases; std::cout << "PASS " << name << '\n';
}
int main() {
 run("SELECT, empty and NULL fields, UTF8, 300-byte values, repeated EOF",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); byte seq=1;
  Bytes row=text(""); append(row,{251}); append(row,text("Привет")); append(row,text(std::string(300,'x')));
  net.reply=result(seq,{row},2,4); ESP32_MySQL_Query q(&c); assert(q.execute("SELECT", 120));
  auto cols=q.get_columns(); assert(cols && cols->num_fields==4 && q.get_columns()==cols);
  auto r=q.get_next_row(); assert(r && !strcmp(r->values[0],"") && !r->values[1] && !strcmp(r->values[2],"Привет") && strlen(r->values[3])==300);
  assert(!q.get_next_row() && !q.has_error()); auto now=test_clock;
  assert(!q.get_next_row() && q.finish() && q.clear_ok_packet() && test_clock==now);
  net.reply=packet(1,ok()); assert(q.execute("UPDATE", 120) && q.get_rows_affected()==0 && q.finish());
 });
 run("delayed final CALL OK and additional result sets",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); byte seq=1;
  net.reply=result(seq,{text("0")},10); append(net.reply,result(seq,{text("ignored")},10)); append(net.reply,packet(seq++,ok()));
  ESP32_MySQL_Query q(&c); assert(q.execute("CALL", 120)); assert(q.get_next_row());
  // Delay all remaining bytes after the first business row.
  for(auto& x:net.input) x.at+=15;
  assert(!q.get_next_row() && q.finish() && c.connected() && net.input.empty() && test_clock==15);
  net.reply=packet(1,ok()); ESP32_MySQL_Query next(&c); assert(next.execute("UPDATE", 120));
 });
 run("empty SELECT, CALL without result and OK MORE",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); byte seq=1;
  net.reply=result(seq,{}); ESP32_MySQL_Query q(&c); assert(q.execute("SELECT", 120) && q.get_columns() && !q.get_next_row() && !q.has_error());
  net.reply=packet(1,ok()); assert(q.execute("CALL", 120) && !q.get_columns() && q.finish());
  net.reply=packet(1,ok(10)); append(net.reply,packet(2,ok())); assert(q.execute("CALL", 120) && q.finish());
 });
 run("finish, destructor, reuse drain unread rows",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); byte seq=1; net.reply=result(seq,{text("a"),text("b")});
  { ESP32_MySQL_Query q(&c); assert(q.execute("SELECT", 120)); } assert(net.input.empty() && c.connected());
  ESP32_MySQL_Query q(&c); assert(q.execute("SELECT", 120)); assert(q.get_next_row());
  net.reply=packet(1,ok()); assert(q.execute("UPDATE", 120) && q.finish());
 });
 run("SQL errors in initial response, rows and CALL tail",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); ESP32_MySQL_Query q(&c);
  net.reply=packet(1,err()); assert(!q.execute("BAD", 120) && q.last_error()==MySQL_Error::SERVER_ERROR && q.server_error()==1064 && c.connected());
  byte seq=1; net.reply=result(seq,{}); net.reply.resize(net.reply.size()-9); append(net.reply,packet(seq-1,err()));
  assert(q.execute("SELECT", 120) && !q.get_next_row() && q.has_error() && c.connected());
  seq=1; net.reply=result(seq,{text("0")},10); append(net.reply,packet(seq,err()));
  assert(q.execute("CALL", 120) && q.get_next_row() && !q.get_next_row() && q.has_error() && c.connected());
  net.reply=packet(1,ok()); assert(q.execute("UPDATE", 120) && !q.has_error());
 });
 run("every truncated byte of SELECT response closes then reconnects",[]{
  byte seq=1; auto full=result(seq,{text("abc")});
  for(size_t cut=0;cut<full.size();++cut) {
   Fake net; ESP32_MySQL_Connection c(&net); login(c); net.reply=Bytes(full.begin(),full.begin()+cut);
   ESP32_MySQL_Query q(&c); if(q.execute("SELECT", 120)) assert(!q.finish());
   assert(q.has_error() && !c.connected() && net.input.empty());
   login(c); net.reply=packet(1,ok()); ESP32_MySQL_Query next(&c); assert(next.execute("UPDATE", 120) && next.finish());
  }
 });
 run("fragmented headers/body and millis rollover",[]{
  for(uint32_t start: {0U,UINT32_MAX-10}) {
   test_clock=start; Fake net; net.online=true; MySQL_Packet p(&net); p.sequence=1;
   net.enqueue(packet(1,ok()),2); assert(p.read_packet() && p.packet_len==7);
   net.enqueue({1,0},1); assert(!p.read_packet() && p.last_error()==MySQL_Error::TIMEOUT);
  }
 });
 run("sequence mismatch, unexpected idle data, oversized/zero packet",[]{
  for(Bytes b: {packet(2,ok()),Bytes{0,0,0,1},Bytes{0xff,0xff,0xff,1}}) {
   Fake net; ESP32_MySQL_Connection c(&net); login(c); net.reply=b; ESP32_MySQL_Query q(&c);
   assert(!q.execute("UPDATE", 120) && q.has_error() && !c.connected());
  }
  Fake net; ESP32_MySQL_Connection c(&net); login(c); net.enqueue(packet(1,ok())); ESP32_MySQL_Query q(&c);
  int before=net.writes; assert(!q.execute("SELECT", 120) && net.writes==before && !c.connected());
 });
 run("partial write, dropped connection, missing CALL tail",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); net.short_write=3; ESP32_MySQL_Query q(&c);
  assert(!q.execute("UPDATE", 120) && q.last_error()==MySQL_Error::WRITE_FAILED && !c.connected());
  net.short_write=SIZE_MAX; login(c); byte seq=1; net.reply=result(seq,{text("0")},10);
  assert(q.execute("CALL", 120) && q.get_next_row() && !q.get_next_row() && q.has_error() && !c.connected());
  login(c); net.drop_empty=true; net.reply={1,0}; assert(!q.execute("SELECT", 120) && !c.connected());
 });
 run("overlapping query ownership and stale query after reconnect",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); byte seq=1; net.reply=result(seq,{text("x")});
  ESP32_MySQL_Query a(&c), b(&c); assert(a.execute("SELECT", 120)); int before=net.writes;
  assert(!b.execute("SELECT", 120) && b.last_error()==MySQL_Error::BUSY && net.writes==before && c.connected());
  login(c); seq=1; net.reply=result(seq,{text("new")}); assert(b.execute("SELECT", 120));
  assert(!a.get_next_row() && a.last_error()==MySQL_Error::STALE_QUERY && c.connected());
  assert(b.get_next_row() && b.finish());
 });
 run("sequence wraps after 255 packets",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); byte seq=1;
  std::vector<Bytes> rows(600,text("v")); net.reply=result(seq,rows); ESP32_MySQL_Query q(&c);
  assert(q.execute("SELECT", 120)); int count=0; while(q.get_next_row()) ++count;
  assert(count==600 && q.finish() && c.connected());
 });
 run("malformed metadata and rows, too many columns, LOCAL INFILE",[]{
  std::vector<Bytes> bad={packet(1,{33}),packet(1,{251}),packet(1,{1,0}),packet(1,{255}),packet(1,{0,0}),packet(1,{254,0,0})};
  byte seq=1; auto b=result(seq,{{252,4}}); bad.push_back(b);
  seq=1; b=result(seq,{{2,'x'}}); bad.push_back(b);
  seq=1; b=result(seq,{{0,0}}); bad.push_back(b);
  b=packet(1,{1}); append(b,packet(2,{3,'d'})); bad.push_back(b);
  for(auto bytes:bad) {
   Fake net; ESP32_MySQL_Connection c(&net); login(c); net.reply=bytes; ESP32_MySQL_Query q(&c);
   if(q.execute("SELECT", 120)) { assert(!q.finish()); } assert(q.has_error() && !c.connected());
  }
 });
 run("length encoded integer widths and truncations",[]{
  for(Bytes body: {Bytes{250},Bytes{252,0x34,0x12},Bytes{253,1,2,3},Bytes{254,1,2,3,4,5,6,7,8},Bytes{251}}) {
   Fake net; net.online=true; MySQL_Packet p(&net); net.enqueue(packet(0,body)); assert(p.read_packet());
   int pos=4; uint64_t n; bool null; assert(p.read_lenenc(pos,n,null) && pos==4+int(body.size()));
   assert(null==(body[0]==251)); if(body[0]==252) assert(n==0x1234 && p.read_int(5,2)==0x1234);
   for(size_t cut=1;cut<body.size();++cut) {
    Fake n2; n2.online=true; MySQL_Packet p2(&n2); n2.enqueue(packet(0,Bytes(body.begin(),body.begin()+cut))); assert(p2.read_packet());
    pos=4; assert(!p2.read_lenenc(pos,n,null));
   }
  }
 });
 run("allocation failures in handshake/query/columns/rows recover",[]{
  for(int budget=0;budget<24;++budget) {
   Fake net; ESP32_MySQL_Connection c(&net); allocation_budget=budget;
   bool connected=c.connectNonBlocking("db",3306,user,pass)==RESULT_OK;
   if(connected) { byte seq=1; net.reply=result(seq,{text(std::string(300,'x'))}); ESP32_MySQL_Query q(&c); if(q.execute("SELECT", 120)) q.finish(); }
   allocation_budget=-1; login(c); net.reply=packet(1,ok()); ESP32_MySQL_Query q(&c); assert(q.execute("UPDATE", 120));
  }
 });
 run("authentication failure cleanup, empty password and db flags",[]{
  Fake net; ESP32_MySQL_Connection c(&net); net.auth=packet(2,err());
  assert(c.connectNonBlocking("db",3306,user,pass)==RESULT_FAIL && !c.connected() && !net.online);
  net.auth=packet(2,ok()); char empty[]="", db[]="database";
  assert(c.connectNonBlocking("db",3306,user,empty,db)==RESULT_OK);
  auto auth=net.sent.back(); assert((auth[4]&8)!=0 && auth[36+strlen(user)+1]==0);
  assert(!strcmp((char*)auth.data()+36+strlen(user)+2,db));
  net.greeting=packet(0,{10,'x'}); assert(c.connectNonBlocking("db",3306,user,pass)==RESULT_FAIL && !net.online);
  net.connect_ok=false; int count=net.connects; assert(c.connectNonBlocking("db",3306,user,pass)==RESULT_FAIL && net.connects==count+1);
 });
 run("finish shares the deadline started by execute",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); byte seq=1;
  net.reply=result(seq,std::vector<Bytes>(100,text("x"))); ESP32_MySQL_Query q(&c); assert(q.execute("SELECT", 120));
  delay(30);
  // Each packet is timely, but the whole response exceeds the cleanup deadline.
  uint32_t at=test_clock; for(auto& x:net.input) x.at=at++;
  assert(!q.finish() && q.last_error()==MySQL_Error::TIMEOUT && !c.connected() && test_clock==120);
 });
 run("handshake truncation at every byte and auth short write",[]{
  auto full=handshake();
  for(size_t cut=0;cut<full.size();++cut) {
   Fake net; net.greeting=Bytes(full.begin(),full.begin()+cut); ESP32_MySQL_Connection c(&net);
   assert(c.connectNonBlocking("db",3306,user,pass)==RESULT_FAIL && !c.connected() && !net.online);
   net.greeting=full; login(c);
  }
  Fake net; net.short_write=1; ESP32_MySQL_Connection c(&net);
  assert(c.connectNonBlocking("db",3306,user,pass)==RESULT_FAIL && c.last_error()==MySQL_Error::WRITE_FAILED);
 });
 run("length encoded affected rows and insert id, bounded legacy counters",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); ESP32_MySQL_Query q(&c);
  net.reply=packet(1,{0,252,0x2c,1,253,0x70,0x11,1,2,0,0,0});
  assert(q.execute("INSERT", 120) && q.get_rows_affected()==300 && q.get_last_insert_id()==70000);
  net.reply=packet(1,{0,254,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0,2,0,0,0});
  assert(q.execute("INSERT", 120) && q.get_rows_affected()==-1 && q.get_last_insert_id()==0);
 });
 run("maximum columns, PROGMEM query and invalid arguments",[]{
  Fake net; ESP32_MySQL_Connection c(&net); login(c); byte seq=1; Bytes row(32,0);
  net.reply=result(seq,{row},2,32); ESP32_MySQL_Query q(&c);
  assert(q.execute("SELECT", 120, true) && q.get_columns()->num_fields==32 && q.get_next_row() && q.finish());
  auto writes=net.writes; assert(!q.execute("SELECT", 0) && !q.execute(nullptr, 120) && !q.execute("", 120) && !q.execute(std::string(1500,'x').c_str(), 120));
  assert(c.connected() && net.writes==writes);
 });
 run("2000 deterministic packet mutations under sanitizers",[]{
  uint32_t random=0x12345678;
  byte seq=1; const auto full=result(seq,{text("0")},10);
  for(int i=0;i<2000;++i) {
   Fake net; ESP32_MySQL_Connection c(&net); login(c);
   net.reply=full; append(net.reply,packet(seq,ok()));
   random=random*1664525+1013904223; auto index=random%net.reply.size();
   random=random*1664525+1013904223; net.reply[index]=byte(random>>24);
   { ESP32_MySQL_Query q(&c); if(q.execute("CALL", 120)) q.finish(); }
   // Whatever the malformed response did, a fresh session must always work.
   login(c); net.reply=packet(1,ok()); ESP32_MySQL_Query next(&c); assert(next.execute("UPDATE", 120) && next.finish());
  }
 });
 std::cout << cases << " scenario groups passed\n";
}
