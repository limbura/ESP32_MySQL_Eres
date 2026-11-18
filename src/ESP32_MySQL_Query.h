/*
 * ESP32_MySQL - An optimized library for ESP32 to directly connect and execute SQL to MySQL database without intermediary.
 * 
 * Copyright (c) 2024 Syafiqlim
 * 
 * This software is released under the MIT License.
 * https://opensource.org/licenses/MIT
 */

/**************************** 
  ESP32_MySQL_Query.h
  by Syafiqlim @ syafiqlimx
*****************************/

#pragma once

#ifndef ESP32_MySQL_Query_H
#define ESP32_MySQL_Query_H

#include <type_traits>
#include "ESP32_MySQL_Debug.h"

#include "ESP32_MySQL_Connection.h"

// Text result processing is required to keep the connection synchronized.
#define WITH_SELECT          

#define MAX_FIELDS    0x20   // Maximum number of fields. Reduce to save memory. Default=32

#ifdef WITH_SELECT

// Structure for retrieving a field (minimal implementation).
typedef struct 
{
  char *db;
  char *table;
  char *name;
} field_struct;

// Structure for storing result set metadata.
typedef struct 
{
  int num_fields;     // actual number of fields
  field_struct *fields[MAX_FIELDS];
} column_names;

// Structure for storing row data.
typedef struct 
{
  char *values[MAX_FIELDS];
} row_values;

#endif  // WITH_SELECT

class ESP32_MySQL_Query 
{
  public:
    ESP32_MySQL_Query(ESP32_MySQL_Connection *connection);
    ~ESP32_MySQL_Query();
    ESP32_MySQL_Query(const ESP32_MySQL_Query&) = delete;
    ESP32_MySQL_Query& operator=(const ESP32_MySQL_Query&) = delete;
    // Finish and discard unread rows/results, with a bounded total wait.
    bool finish();
    MySQL_Error last_error() const { return error; }
    uint16_t server_error() const { return sql_error; }
    bool has_error() const { return error != MySQL_Error::NONE; }
    bool execute(const char *query, uint32_t timeoutMs, bool progmem = false);
    // Catch legacy execute(sql, true) calls instead of using a 1 ms timeout.
    template<class T, typename std::enable_if<std::is_same<T, bool>::value, int>::type = 0>
    bool execute(const char *, T) = delete;


  private:
    bool execute_query(const int& query_len);
    
#ifdef WITH_SELECT

  public:
    void close();
    column_names  *get_columns();
    row_values    *get_next_row();
    void          show_results();
    
    int get_rows_affected() 
    {
      return rows_affected;
    }
    
    int get_last_insert_id() 
    {
      return last_insert_id;
    }
    bool  clear_ok_packet();    // Compatibility alias for finish(); safe to repeat.

  private:
    void  free_columns_buffer();
    void  free_row_buffer();

    char *read_string(int *offset);
    bool read_response();
    bool read_columns();
    bool read_row();
    bool active();
    bool failed(MySQL_Error reason);
    bool capture_error();
    void complete(uint16_t status);
    enum class State : uint8_t { IDLE, HEADER, ROWS, MORE, DONE, FAILED };
    State state = State::IDLE;
    MySQL_Error error = MySQL_Error::NONE;
    uint16_t sql_error = 0;
    uint32_t session = 0;

    bool          columns_read;
    int           num_cols;
    
    column_names  columns;
    row_values    row;
    
    int           rows_affected;
    int           last_insert_id;
    
#endif

    ESP32_MySQL_Connection *conn;
};


#endif    // ESP32_MySQL_Query_H

