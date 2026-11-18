/*
 * ESP32_MySQL - An optimized library for ESP32 to directly connect and execute SQL to MySQL database without intermediary.
 * 
 * Copyright (c) 2024 Syafiqlim
 * 
 * This software is released under the MIT License.
 * https://opensource.org/licenses/MIT
 */

#pragma once
#ifndef ESP32_MySQL_Connection_IMPL_H
#define ESP32_MySQL_Connection_IMPL_H

#ifndef MAX_CONNECT_ATTEMPTS
#define MAX_CONNECT_ATTEMPTS 10
#endif
#ifndef CONNECT_DELAY_MS
#define CONNECT_DELAY_MS 1000
#endif

String SQL_IPAddressToString(const IPAddress& address)
{
  String str = String(address[0]);
  for (int i = 1; i < 4; ++i) { str += "."; str += String(address[i]); }
  return str;
}

bool ESP32_MySQL_Connection::authenticate(char *user, char *password, char *db)
{
  ESP32_MYSQL_LOGDEBUG("TCP connected; waiting for MySQL handshake");
  if (!read_packet()) return false;
  parse_handshake_packet();
  if (last_error() != MySQL_Error::NONE) { client->stop(); return false; }
  ESP32_MYSQL_LOGDEBUG("Sending authentication response");
  send_authentication_packet(user, password, db);
  if (last_error() != MySQL_Error::NONE || !read_packet()) return false;
  if (get_packet_type() == ESP32_MYSQL_ERROR_PACKET) {
    parse_error_packet(); client->stop(); return false;
  }
  // Native-password only, as before; reject auth-switch instead of using a broken session.
  if (get_packet_type() != ESP32_MYSQL_OK_PACKET) return fail(MySQL_Error::UNSUPPORTED);
  uint16_t status;
  if (!read_status(status)) return false;
  if (status & 8U) return fail(MySQL_Error::MALFORMED_PACKET);
  authenticated = true;
  ESP32_MYSQL_LOGINFO1("Authenticated; server version:", server_version);
  free(server_version); server_version = NULL;
  return true;
}

bool ESP32_MySQL_Connection::connect(const char *hostname, const uint16_t& port, char *user, char *password, char *db)
{
  reset_session();
  if (!client || !hostname || !user || !password) return fail(MySQL_Error::INVALID_ARGUMENT);
  ESP32_MYSQL_LOGINFO3("Connecting to", hostname, "port", port);
  for (int attempt = 0; attempt < MAX_CONNECT_ATTEMPTS; ++attempt) {
    if (client->connect(hostname, port) == 1) return authenticate(user, password, db);
    ESP32_MYSQL_LOGWARN1("TCP connect failed on attempt", attempt + 1);
    client->stop();
    if (attempt + 1 < MAX_CONNECT_ATTEMPTS) delay(CONNECT_DELAY_MS);
  }
  return fail(MySQL_Error::NOT_CONNECTED);
}

Connection_Result ESP32_MySQL_Connection::connectNonBlocking(const char *hostname, const uint16_t& port, char *user, char *password, char *db)
{
  // Compatibility name: one synchronous TCP/auth attempt, no internal retry loop.
  // The Client implementation controls the blocking time of its connect()/write().
  reset_session();
  if (!client || !hostname || !user || !password) { fail(MySQL_Error::INVALID_ARGUMENT); return RESULT_FAIL; }
  ESP32_MYSQL_LOGINFO3("Connecting to", hostname, "port", port);
  if (client->connect(hostname, port) != 1) { fail(MySQL_Error::NOT_CONNECTED); return RESULT_FAIL; }
  return authenticate(user, password, db) ? RESULT_OK : RESULT_FAIL;
}

bool ESP32_MySQL_Connection::connect(const IPAddress& server, const uint16_t& port, char *user, char *password, char *db)
{
  return connect(SQL_IPAddressToString(server).c_str(), port, user, password, db);
}

Connection_Result ESP32_MySQL_Connection::connectNonBlocking(const IPAddress& server, const uint16_t& port, char *user, char *password, char *db)
{
  return connectNonBlocking(SQL_IPAddressToString(server).c_str(), port, user, password, db);
}

void ESP32_MySQL_Connection::close()
{
  ESP32_MYSQL_LOGINFO("Closing MySQL connection");
  // stop() is required even if connected() is already false; flush() is not an RX drain.
  if (client) client->stop();
  authenticated = false; response_owner = NULL; query_timeout = 0; packet_len = 0;
  ++generation;
}
#endif
