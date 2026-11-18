/*
 * ESP32_MySQL - An optimized library for ESP32 to directly connect and execute SQL to MySQL database without intermediary.
 * 
 * Copyright (c) 2024 Syafiqlim
 * 
 * This software is released under the MIT License.
 * https://opensource.org/licenses/MIT
 */

/**************************** 
  ESP32_MySQL_Packet.h
  by Syafiqlim @ syafiqlimx
*****************************/

#pragma once

#ifndef ESP32_MYSQL_PACKET_H
#define ESP32_MYSQL_PACKET_H

#include <Arduino.h>
#include <Client.h>
#include <limits.h>

#ifndef ESP32_MYSQL_DATA_TIMEOUT
#define ESP32_MYSQL_DATA_TIMEOUT 6000U
#endif
#ifndef ESP32_MYSQL_DRAIN_TIMEOUT
#define ESP32_MYSQL_DRAIN_TIMEOUT 15000U
#endif

enum class MySQL_Error : uint8_t {
  NONE, NOT_CONNECTED, TIMEOUT, DISCONNECTED, SEQUENCE, PACKET_TOO_LARGE,
  MALFORMED_PACKET, OUT_OF_MEMORY, WRITE_FAILED, SERVER_ERROR,
  UNSUPPORTED, BUSY, INVALID_ARGUMENT, STALE_QUERY
};

#define ESP32_MYSQL_OK_PACKET         0x00
#define ESP32_MYSQL_EOF_PACKET        0xfe
#define ESP32_MYSQL_ERROR_PACKET      0xff

#define MAX_TRANSMISSION_UNIT   1500
//////

class MySQL_Packet 
{
  public:
    byte *buffer;           // buffer for reading packets
    
    size_t largest_buffer_size = 0;
    //////
    
    int packet_len = 0;         // length of current packet
    Client *client;         // instance of client class (e.g. EthernetClient)
    char *server_version;   // save server version from handshake

    MySQL_Packet(Client *client_instance);
    MySQL_Packet(const MySQL_Packet&) = delete;
    MySQL_Packet& operator=(const MySQL_Packet&) = delete;
    virtual ~MySQL_Packet()
    {
			if (buffer)
			{
				ESP32_MYSQL_LOGDEBUG("Free buffer");

				free(buffer);
			}
			if (server_version)
			{
				ESP32_MYSQL_LOGDEBUG("Free server_version");

				free(server_version);
			}
    };
    
    bool    complete_handshake(char *user, char *password);
    void    send_authentication_packet(char *user, char *password, char *db = NULL);
    void    parse_handshake_packet();
    bool    scramble_password(char *password, byte *pwd_hash);

    bool    read_packet();
    
    int     get_packet_type();
    void    parse_error_packet();
    int     get_lcb_len(const int& offset);
    int     read_int(const int& offset, const int& size = 0);
    void    store_int(byte *buff, const long& value, const int& size);
    int     read_lcb_int(const int& offset);
    int     wait_for_bytes(const int& bytes_need);

    void    print_packet();

    MySQL_Error last_error() const { return error; }
    uint16_t server_error() const { return sql_error; }
    bool fail(MySQL_Error reason);
    bool reserve(size_t size);
    bool read_exact(byte *out, size_t size, uint32_t start);
    bool write_packet(const byte *data, size_t size);
    bool read_lenenc(int &offset, uint64_t &value, bool &is_null);
    bool read_status(uint16_t &status, uint64_t *affected = NULL, uint64_t *inserted = NULL);
    void reset_session();
    void clear_error() { error = MySQL_Error::NONE; sql_error = 0; }

    // Shared by all queries: only one response may own the wire at a time.
    const void *response_owner = NULL;
    uint32_t generation = 0;
    bool authenticated = false;
    uint8_t sequence = 0;
    bool draining = false;
    uint32_t drain_started = 0;

  private:
    MySQL_Error error = MySQL_Error::NONE;
    uint16_t sql_error = 0;
    uint32_t server_capabilities = 0;
    byte seed[20] = {};
};



#endif    // ESP32_MYSQL_PACKET_H

