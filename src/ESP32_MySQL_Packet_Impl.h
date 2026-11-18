/*
 * ESP32_MySQL - An optimized library for ESP32 to directly connect and execute SQL to MySQL database without intermediary.
 *
 * Copyright (c) 2024 Syafiqlim
 *
 * This software is released under the MIT License.
 * https://opensource.org/licenses/MIT
 */

#pragma once

#ifndef ESP32_MYSQL_PACKET_IMPL_H
#define ESP32_MYSQL_PACKET_IMPL_H

#include <Arduino.h>

#include "ESP32_MySQL_Encrypt_Sha1.h"

MySQL_Packet::MySQL_Packet(Client *client_instance)
{
	buffer = NULL;
	server_version = NULL;
	client = client_instance;
}

void MySQL_Packet::send_authentication_packet(char *user, char *password, char *db)
{
  if (last_error() != MySQL_Error::NONE) return;
  if (!user || !password) { fail(MySQL_Error::INVALID_ARGUMENT); return; }
  const size_t ulen = strlen(user), dlen = db ? strlen(db) : 0;
  if (ulen > 255 || dlen > 255) { fail(MySQL_Error::INVALID_ARGUMENT); return; }
  // Protocol 4.1, secure native password, transactions, multi-results, long flags.
  // Do not advertise multi-statements, LOCAL INFILE or deprecated EOF support.
  uint32_t flags = 0x0002a205U | (db ? 8U : 0U);
  flags &= server_capabilities;
  const size_t auth_len = *password ? 20 : 0;
  const size_t size = 4 + 32 + ulen + 1 + 1 + auth_len + (db ? dlen + 1 : 0);
  if (!reserve(size + 1)) return;
  memset(buffer, 0, size + 1);
  store_int(buffer, size - 4, 3);
  buffer[3] = sequence;
  store_int(buffer + 4, flags, 4);
  store_int(buffer + 8, MAX_TRANSMISSION_UNIT, 4);
  buffer[12] = 45; // utf8mb4, retain Cyrillic support
  size_t pos = 36;
  memcpy(buffer + pos, user, ulen); pos += ulen + 1;
  buffer[pos++] = auth_len;
  if (auth_len) { scramble_password(password, buffer + pos); pos += auth_len; }
  if (db) memcpy(buffer + pos, db, dlen + 1);
  write_packet(buffer, size);
}

bool MySQL_Packet::scramble_password(char *password, byte *pwd_hash)
{
  byte *digest;
  byte hash1[20];
  byte hash2[20];
  byte hash3[20];
  byte pwd_buffer[40];

  if (strlen(password) == 0)
    return false;

  // hash1
  Sha1.init();
  Sha1.print(password);
  digest = Sha1.result();
  memcpy(hash1, digest, 20);

  // hash2
  Sha1.init();
  Sha1.write(hash1, 20);
  digest = Sha1.result();
  memcpy(hash2, digest, 20);

  // hash3 of seed + hash2
  Sha1.init();
  memcpy(pwd_buffer, &seed, 20);
  memcpy(pwd_buffer + 20, hash2, 20);
  Sha1.write(pwd_buffer, 40);
  digest = Sha1.result();
  memcpy(hash3, digest, 20);

  // XOR for hash4
  for (int i = 0; i < 20; i++)
    pwd_hash[i] = hash1[i] ^ hash3[i];

  return true;
}

int MySQL_Packet::wait_for_bytes(const int& bytes_need)
{
  const uint32_t start = millis();
  while (client && client->available() < bytes_need) {
    if (!client->connected()) { fail(MySQL_Error::DISCONNECTED); return 0; }
    if (uint32_t(millis() - start) >= ESP32_MYSQL_DATA_TIMEOUT) { fail(MySQL_Error::TIMEOUT); return 0; }
    delay(1);
  }
  return client ? client->available() : 0;
}


bool MySQL_Packet::read_packet()
{
  packet_len = 0;
  byte header[4];
  const uint32_t start = millis();
  if (!read_exact(header, 4, start)) return false;
  const uint32_t length = uint32_t(header[0]) | (uint32_t(header[1]) << 8) | (uint32_t(header[2]) << 16);
  ESP32_MYSQL_LOGDEBUG3("RX sequence", unsigned(header[3]), "payload bytes", length);
  if (header[3] != sequence) {
    ESP32_MYSQL_LOGERROR3("RX expected sequence", unsigned(sequence), "received", unsigned(header[3]));
    return fail(MySQL_Error::SEQUENCE);
  }
  if (!length) return fail(MySQL_Error::MALFORMED_PACKET);
  if (length > MAX_TRANSMISSION_UNIT) return fail(MySQL_Error::PACKET_TOO_LARGE);
  if (!reserve(length + 5)) return false;
  memcpy(buffer, header, 4);
  if (!read_exact(buffer + 4, length, start)) return false;
  buffer[length + 4] = 0; // logging must never read past the packet
  packet_len = int(length);
  ++sequence; // uint8_t wrap is part of the protocol
  return true;
}


void MySQL_Packet::parse_handshake_packet()
{
  if (get_packet_type() == ESP32_MYSQL_ERROR_PACKET) { parse_error_packet(); return; }
  const int end = packet_len + 4;
  if (!buffer || packet_len < 1 || buffer[4] != 10) { fail(MySQL_Error::UNSUPPORTED); return; }
  int pos = 5;
  while (pos < end && buffer[pos]) ++pos;
  if (pos == end || end - (pos + 1) < 44) { fail(MySQL_Error::MALFORMED_PACKET); return; }
  free(server_version);
  server_version = (char*)malloc(pos - 5 + 1);
  if (!server_version) { fail(MySQL_Error::OUT_OF_MEMORY); return; }
  memcpy(server_version, buffer + 5, pos - 5 + 1);
  ++pos; // thread id starts here
  memcpy(seed, buffer + pos + 4, 8);
  server_capabilities = uint32_t(buffer[pos + 13]) | (uint32_t(buffer[pos + 14]) << 8) |
      (uint32_t(buffer[pos + 18]) << 16) | (uint32_t(buffer[pos + 19]) << 24);
  if ((server_capabilities & 0x8200U) != 0x8200U) { fail(MySQL_Error::UNSUPPORTED); return; }
  memcpy(seed + 8, buffer + pos + 31, 12);
}

void MySQL_Packet::parse_error_packet()
{
  if (get_packet_type() != ESP32_MYSQL_ERROR_PACKET || packet_len < 9 || buffer[7] != '#') {
    fail(MySQL_Error::MALFORMED_PACKET); return;
  }
  sql_error = uint16_t(buffer[5]) | (uint16_t(buffer[6]) << 8);
  error = MySQL_Error::SERVER_ERROR;
  ESP32_MYSQL_LOGERROR1("MySQL server error:", sql_error);
}


int MySQL_Packet::get_packet_type()
{
  return buffer && packet_len > 0 ? buffer[4] : -1;
}


int MySQL_Packet::get_lcb_len(const int& offset)
{
  int pos = offset; uint64_t value; bool is_null;
  return read_lenenc(pos, value, is_null) ? pos - offset : 0;
}

int MySQL_Packet::read_int(const int& offset, const int& size)
{
  if (!size) return read_lcb_int(offset);
  if (!buffer || offset < 4 || size < 1 || size > 4 || offset > packet_len + 4 - size) {
    fail(MySQL_Error::MALFORMED_PACKET); return -1;
  }
  uint32_t value = 0;
  for (int i = 0; i < size; ++i) value |= uint32_t(buffer[offset + i]) << (8 * i);
  if (value > INT_MAX) return -1;
  return int(value);
}


void MySQL_Packet::store_int(byte *buff, const long& value, const int& size)
{
  if (!buff || size < 1 || size > 4) return;
  const uint32_t v = uint32_t(value);
  for (int i = 0; i < size; ++i) buff[i] = byte(v >> (8 * i));
}

int MySQL_Packet::read_lcb_int(const int& offset)
{
  int pos = offset; uint64_t value; bool is_null;
  if (!read_lenenc(pos, value, is_null) || is_null || value > INT_MAX) return -1;
  return int(value);
}

void MySQL_Packet::print_packet()
{
  if (!buffer || packet_len <= 0)
  {
    ESP32_MYSQL_LOGERROR("MySQL_Packet::print_packet: no valid packet");
    return;
  }

  ESP32_MYSQL_LOGDEBUG3("Packet: ", buffer[3], " contains no. bytes = ", packet_len + 4);

  ESP32_MYSQL_LOGDEBUG0("  HEX: ");

  for (int i = 0; i < packet_len + 4; i++)
  {
    ESP32_MYSQL_LOGDEBUG0(String(buffer[i], HEX));
    ESP32_MYSQL_LOGDEBUG0(" ");
  }

  ESP32_MYSQL_LOGDEBUG0LN("");

  ESP32_MYSQL_LOGDEBUG0("ASCII: ");

  for (int i = 0; i < packet_len + 4; i++)
    ESP32_MYSQL_LOGDEBUG0((char)buffer[i]);

  ESP32_MYSQL_LOGDEBUG0LN("");
}


bool MySQL_Packet::fail(MySQL_Error reason)
{
#if _ESP32_MYSQL_LOGLEVEL_ > 0
  const char *name = "UNKNOWN";
  switch (reason) {
    case MySQL_Error::NONE: name = "NONE"; break;
    case MySQL_Error::NOT_CONNECTED: name = "NOT_CONNECTED"; break;
    case MySQL_Error::TIMEOUT: name = "TIMEOUT"; break;
    case MySQL_Error::DISCONNECTED: name = "DISCONNECTED"; break;
    case MySQL_Error::SEQUENCE: name = "SEQUENCE"; break;
    case MySQL_Error::PACKET_TOO_LARGE: name = "PACKET_TOO_LARGE"; break;
    case MySQL_Error::MALFORMED_PACKET: name = "MALFORMED_PACKET"; break;
    case MySQL_Error::OUT_OF_MEMORY: name = "OUT_OF_MEMORY"; break;
    case MySQL_Error::WRITE_FAILED: name = "WRITE_FAILED"; break;
    case MySQL_Error::SERVER_ERROR: name = "SERVER_ERROR"; break;
    case MySQL_Error::UNSUPPORTED: name = "UNSUPPORTED"; break;
    case MySQL_Error::BUSY: name = "BUSY"; break;
    case MySQL_Error::INVALID_ARGUMENT: name = "INVALID_ARGUMENT"; break;
    case MySQL_Error::STALE_QUERY: name = "STALE_QUERY"; break;
  }
  ESP32_MYSQL_LOGERROR1("Closing MySQL session:", name);
#endif
  error = reason;
  authenticated = false;
  response_owner = NULL;
  packet_len = 0;
  query_timeout = 0;
  if (client) client->stop();
  return false;
}

void MySQL_Packet::reset_session()
{
  if (client) client->stop();
  ++generation;
  sequence = 0;
  authenticated = false;
  response_owner = NULL;
  query_timeout = 0;
  packet_len = 0;
  free(server_version); server_version = NULL;
  clear_error();
}

bool MySQL_Packet::reserve(size_t size)
{
  if (size <= largest_buffer_size && buffer) return true;
  byte *next = (byte*)realloc(buffer, size);
  if (!next) return fail(MySQL_Error::OUT_OF_MEMORY);
  buffer = next;
  largest_buffer_size = size;
  return true;
}

bool MySQL_Packet::read_exact(byte *out, size_t size, uint32_t start)
{
  size_t pos = 0;
  while (pos < size) {
    const uint32_t now = millis();
    if (response_owner ? uint32_t(now - query_started) >= query_timeout
                       : uint32_t(now - start) >= ESP32_MYSQL_DATA_TIMEOUT) {
      ESP32_MYSQL_LOGERROR3("Read timeout; received", pos, "of requested bytes", size);
      return fail(MySQL_Error::TIMEOUT);
    }
    if (!client) return fail(MySQL_Error::NOT_CONNECTED);
    const int value = client->available() > 0 ? client->read() : -1;
    if (value >= 0) out[pos++] = byte(value);
    else {
      if (!client->connected()) return fail(MySQL_Error::DISCONNECTED);
      delay(1);
    }
  }
  return true;
}

bool MySQL_Packet::write_packet(const byte *data, size_t size)
{
  if (!client || !client->connected()) return fail(MySQL_Error::NOT_CONNECTED);
  // Partial writes make execution outcome uncertain; never replay the command.
  if (client->write(data, size) != size) return fail(MySQL_Error::WRITE_FAILED);
  ESP32_MYSQL_LOGDEBUG3("TX sequence", unsigned(sequence), "total bytes", size);
  ++sequence;
  return true;
}

bool MySQL_Packet::read_lenenc(int &offset, uint64_t &value, bool &is_null)
{
  value = 0; is_null = false;
  const int end = packet_len + 4;
  if (!buffer || offset < 4 || offset >= end) return fail(MySQL_Error::MALFORMED_PACKET);
  const byte marker = buffer[offset++];
  if (marker < 251) { value = marker; return true; }
  if (marker == 251) { is_null = true; return true; }
  const int bytes = marker == 252 ? 2 : marker == 253 ? 3 : marker == 254 ? 8 : 0;
  if (!bytes || end - offset < bytes) return fail(MySQL_Error::MALFORMED_PACKET);
  for (int i = 0; i < bytes; ++i) value |= uint64_t(buffer[offset++]) << (8 * i);
  return true;
}

bool MySQL_Packet::read_status(uint16_t &status, uint64_t *affected, uint64_t *inserted)
{
  int pos = 5;
  if (get_packet_type() == ESP32_MYSQL_EOF_PACKET && packet_len == 5) pos = 7;
  else if (get_packet_type() == ESP32_MYSQL_OK_PACKET) {
    uint64_t a, id; bool null_a, null_id;
    if (!read_lenenc(pos, a, null_a) || !read_lenenc(pos, id, null_id)) return false;
    if (null_a || null_id || packet_len + 4 - pos < 4) return fail(MySQL_Error::MALFORMED_PACKET);
    if (affected) *affected = a;
    if (inserted) *inserted = id;
  } else return fail(MySQL_Error::MALFORMED_PACKET);
  status = uint16_t(buffer[pos]) | (uint16_t(buffer[pos + 1]) << 8);
  return true;
}

#endif    // ESP32_MYSQL_PACKET_IMPL_H

