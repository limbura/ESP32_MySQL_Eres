// Integration test of the production protocol over a real TCP socket.
#include <cassert>
#include <iostream>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cerrno>
#define MYSQL_LIVE_TEST
#define _ESP32_MYSQL_LOGLEVEL_ 0
#include "ESP32_MySQL.hpp"
#include "ESP32_MySQL_Encrypt_Sha1_Impl.h"
#include "ESP32_MySQL_Packet_Impl.h"
#include "ESP32_MySQL_Connection_Impl.h"
#include "ESP32_MySQL_Query_Impl.h"
class SocketClient : public Client {
  int fd = -1;
public:
  ~SocketClient() { stop(); }
  int connect(const char* host, uint16_t port) override {
    stop(); fd=socket(AF_INET,SOCK_STREAM,0);
    sockaddr_in address{}; address.sin_family=AF_INET; address.sin_port=htons(port);
    inet_pton(AF_INET,host,&address.sin_addr);
    if(fd<0 || ::connect(fd,(sockaddr*)&address,sizeof(address))) { stop(); return 0; }
    return 1;
  }
  int connected() override {
    if(fd<0) return 0;
    char b; int n=recv(fd,&b,1,MSG_PEEK|MSG_DONTWAIT);
    return n>0 || (n<0 && (errno==EAGAIN || errno==EWOULDBLOCK));
  }
  int available() override { int n=0; if(fd>=0) ioctl(fd,FIONREAD,&n); return n; }
  int read() override { unsigned char b; return recv(fd,&b,1,MSG_DONTWAIT)==1 ? b : -1; }
  size_t write(const byte* b,size_t n) override { ssize_t result=send(fd,b,n,MSG_NOSIGNAL); return result<0 ? 0 : size_t(result); }
  void stop() override { if(fd>=0) ::close(fd); fd=-1; }
  void flush() override {}
};
int main(int argc,char** argv) {
  char user[]="test", password[]="test", db[]="protocol_test";
  const uint16_t port=argc>1 ? uint16_t(std::stoi(argv[1])) : 3306;
  SocketClient client; ESP32_MySQL_Connection c(&client);
  assert(c.connectNonBlocking("127.0.0.1",port,user,password,db)==RESULT_OK);
  auto command=[&](const char* sql) { ESP32_MySQL_Query q(&c); if(!q.execute(sql, 5000) || !q.finish()) {
    std::cerr<<"SQL failed: "<<sql<<" error="<<int(q.last_error())<<" server="<<q.server_error()<<'\n'; std::abort(); } };
  command("DROP PROCEDURE IF EXISTS recovery_test");
  command("CREATE PROCEDURE recovery_test() BEGIN SELECT 0 AS result; SELECT 'extra' AS extra; END");
  command("DROP PROCEDURE IF EXISTS recovery_error");
  command("CREATE PROCEDURE recovery_error() BEGIN SELECT 0 AS result; SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='tail failure'; END");
  command("CREATE TEMPORARY TABLE ids (id INT AUTO_INCREMENT PRIMARY KEY, v INT)");
  command("ALTER TABLE ids AUTO_INCREMENT=70000");
  { ESP32_MySQL_Query q(&c); assert(q.execute("INSERT INTO ids(v) VALUES(1)", 5000)); assert(q.get_last_insert_id()==70000 && q.get_rows_affected()==1); }
  for(int i=0;i<100;++i) {
    ESP32_MySQL_Query q(&c);
    assert(q.execute("SELECT '', NULL, 'Привет', REPEAT('x',300)", 5000));
    auto cols=q.get_columns(); assert(cols && cols->num_fields==4);
    auto row=q.get_next_row(); assert(row && !strcmp(row->values[0],"") && !row->values[1] && !strcmp(row->values[2],"Привет") && strlen(row->values[3])==300);
    assert(q.finish());
    assert(q.execute("CALL recovery_test()", 5000)); row=q.get_next_row(); assert(row && !strcmp(row->values[0],"0"));
    assert(!q.get_next_row() && q.finish());
    assert(q.execute("SELECT 1 WHERE FALSE", 5000) && !q.get_next_row() && q.finish());
    assert(q.execute("CALL recovery_error()", 5000) && q.get_next_row());
    assert(!q.finish() && q.last_error()==MySQL_Error::SERVER_ERROR && c.connected());
    assert(!q.execute("INVALID SQL", 5000) && q.last_error()==MySQL_Error::SERVER_ERROR && c.connected());
    assert(q.execute("SELECT 1 UNION ALL SELECT 2", 5000)); // destructor must finish
  }
  // Kill this connection from a second connection; recover using the same object.
  uint32_t id;
  { ESP32_MySQL_Query q(&c); assert(q.execute("SELECT CONNECTION_ID()", 5000)); auto r=q.get_next_row(); assert(r); id=std::stoul(r->values[0]); assert(q.finish()); }
  SocketClient adminClient; ESP32_MySQL_Connection admin(&adminClient);
  assert(admin.connectNonBlocking("127.0.0.1",port,user,password,db)==RESULT_OK);
  { ESP32_MySQL_Query q(&admin); auto sql=std::string("KILL ")+std::to_string(id); assert(q.execute(sql.c_str(), 5000) && q.finish()); }
  delay(20);
  { ESP32_MySQL_Query q(&c); assert(!q.execute("SELECT 1", 5000) || !q.finish()); }
  assert(c.connectNonBlocking("127.0.0.1",port,user,password,db)==RESULT_OK);
  command("SELECT 123");
  std::cout<<"PASS real server: 100 SELECT/CALL/error cycles, destructor cleanup, KILL/reconnect\n";
}
