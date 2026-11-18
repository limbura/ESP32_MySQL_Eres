/*
 * ESP32_MySQL - An optimized library for ESP32 to directly connect and execute SQL to MySQL database without intermediary.
 * 
 * Copyright (c) 2024 Syafiqlim
 * 
 * This software is released under the MIT License.
 * https://opensource.org/licenses/MIT
 */

#pragma once
#ifndef ESP32_MySQL_Query_IMPL_H
#define ESP32_MySQL_Query_IMPL_H

ESP32_MySQL_Query::ESP32_MySQL_Query(ESP32_MySQL_Connection *connection) : conn(connection)
{
  memset(&columns, 0, sizeof(columns));
  memset(&row, 0, sizeof(row));
  columns_read = false; num_cols = 0;
  rows_affected = last_insert_id = -1;
}

ESP32_MySQL_Query::~ESP32_MySQL_Query() { close(); }

bool ESP32_MySQL_Query::failed(MySQL_Error reason)
{
  conn->fail(reason);
  return capture_error();
}

bool ESP32_MySQL_Query::capture_error()
{
  error = conn->last_error();
  sql_error = conn->server_error();
  state = State::FAILED;
  if (conn->response_owner == this) conn->response_owner = NULL;
  return false;
}

bool ESP32_MySQL_Query::active()
{
  if (session != conn->generation || conn->response_owner != this) {
    ESP32_MYSQL_LOGERROR("Query belongs to an inactive response or an old session");
    error = MySQL_Error::STALE_QUERY; state = State::FAILED; return false;
  }
  if (!conn->connected()) {
    if (conn->last_error() == MySQL_Error::NONE) return failed(MySQL_Error::DISCONNECTED);
    return capture_error();
  }
  return true;
}

bool ESP32_MySQL_Query::execute(const char *query, uint32_t timeoutMs, bool progmem)
{
  if (!conn) { error = MySQL_Error::INVALID_ARGUMENT; return false; }
  if (conn->response_owner == this && !finish()) return false;
  if (conn->response_owner) {
    ESP32_MYSQL_LOGERROR("Query refused: another query owns the response");
    error = MySQL_Error::BUSY; return false;
  }
  free_columns_buffer(); free_row_buffer();
  state = State::IDLE; error = MySQL_Error::NONE; sql_error = 0;
  rows_affected = last_insert_id = -1;
  if (!conn->connected()) { error = MySQL_Error::NOT_CONNECTED; return false; }
  if (!query || !timeoutMs) { error = MySQL_Error::INVALID_ARGUMENT; return false; }
  const size_t length = progmem ? strlen_P(query) : strlen(query);
  if (!length || length >= MAX_TRANSMISSION_UNIT) { error = MySQL_Error::INVALID_ARGUMENT; return false; }
  // Unsolicited bytes while idle are never used as the new command's response.
  if (conn->client->available() > 0) {
    ESP32_MYSQL_LOGERROR("Unread bytes on idle connection; new query was not sent");
    return failed(MySQL_Error::SEQUENCE);
  }
  conn->clear_error();
  if (!conn->reserve(length + 6)) return capture_error();
  for (size_t i = 0; i < length; ++i)
    conn->buffer[i + 5] = progmem ? pgm_read_byte_near(query + i) : byte(query[i]);
  conn->buffer[length + 5] = 0;
  session = conn->generation;
  conn->response_owner = this;
  ESP32_MYSQL_LOGINFO3("COM_QUERY bytes", length, "deadline ms", timeoutMs);
  conn->query_started = millis();
  conn->query_timeout = timeoutMs;
  return execute_query(int(length));
}

bool ESP32_MySQL_Query::execute_query(const int& query_len)
{
  conn->sequence = 0;
  conn->store_int(conn->buffer, query_len + 1, 3);
  conn->buffer[3] = 0;
  conn->buffer[4] = 3; // COM_QUERY
  if (!conn->write_packet(conn->buffer, query_len + 5)) return capture_error();
  if (!read_response()) return false;
  // OK-only responses can also be followed by more results.
  return state != State::MORE || finish();
}

void ESP32_MySQL_Query::complete(uint16_t status)
{
  if (uint32_t(millis() - conn->query_started) >= conn->query_timeout) {
    failed(MySQL_Error::TIMEOUT);
    return;
  }
  ESP32_MYSQL_LOGINFO((status & 8U) ? "Result complete; more results follow" : "Query response complete");
  state = (status & 8U) ? State::MORE : State::DONE;
  if (state == State::DONE && conn->response_owner == this) conn->response_owner = NULL;
}

bool ESP32_MySQL_Query::read_response()
{
  if (!active()) return false;
  if (!conn->read_packet()) return capture_error();
  const int type = conn->get_packet_type();
  if (type == ESP32_MYSQL_ERROR_PACKET) { conn->parse_error_packet(); return capture_error(); }
  if (type == ESP32_MYSQL_OK_PACKET) {
    uint16_t status; uint64_t affected, inserted;
    if (!conn->read_status(status, &affected, &inserted)) return capture_error();
    // Keep the legacy int API, without overflowing large counters.
    rows_affected = affected <= INT_MAX ? int(affected) : -1;
    last_insert_id = inserted <= INT_MAX ? int(inserted) : -1;
    complete(status); return !has_error();
  }
  if (type == 0xfb) return failed(MySQL_Error::UNSUPPORTED); // LOCAL INFILE
  int offset = 4; uint64_t count; bool is_null;
  if (!conn->read_lenenc(offset, count, is_null)) return capture_error();
  if (is_null || !count || count > MAX_FIELDS || offset != conn->packet_len + 4)
    return failed(MySQL_Error::MALFORMED_PACKET);
  ESP32_MYSQL_LOGDEBUG1("Result set columns:", unsigned(count));
  num_cols = int(count);
  state = State::HEADER;
  return true;
}

char *ESP32_MySQL_Query::read_string(int *offset)
{
  uint64_t length; bool is_null;
  if (!conn->read_lenenc(*offset, length, is_null)) { capture_error(); return NULL; }
  if (is_null) return NULL; // SQL NULL differs from the empty string
  if (length > uint64_t(conn->packet_len + 4 - *offset)) { failed(MySQL_Error::MALFORMED_PACKET); return NULL; }
  char *value = (char*)malloc(size_t(length) + 1);
  if (!value) { failed(MySQL_Error::OUT_OF_MEMORY); return NULL; }
  memcpy(value, conn->buffer + *offset, size_t(length));
  value[length] = 0;
  *offset += int(length);
  return value;
}

bool ESP32_MySQL_Query::read_columns()
{
  if (!active()) return false;
  columns.num_fields = num_cols;
  for (int f = 0; f < num_cols; ++f) {
    if (!conn->read_packet()) return capture_error();
    if (conn->get_packet_type() == ESP32_MYSQL_ERROR_PACKET) { conn->parse_error_packet(); return capture_error(); }
    field_struct *field = (field_struct*)calloc(1, sizeof(field_struct));
    if (!field) return failed(MySQL_Error::OUT_OF_MEMORY);
    columns.fields[f] = field;
    int offset = 4;
    for (int n = 0; n < 6; ++n) {
      char *value = read_string(&offset);
      if (has_error()) { free(value); return false; }
      if (!value) return failed(MySQL_Error::MALFORMED_PACKET);
      if (n == 1) field->db = value;
      else if (n == 2) field->table = value;
      else if (n == 4) field->name = value;
      else free(value);
    }
    // Protocol 4.1 column definition: length 0x0c + twelve fixed bytes.
    if (conn->packet_len + 4 - offset != 13 || conn->buffer[offset] != 12)
      return failed(MySQL_Error::MALFORMED_PACKET);
  }
  if (!conn->read_packet()) return capture_error();
  if (conn->get_packet_type() == ESP32_MYSQL_ERROR_PACKET) { conn->parse_error_packet(); return capture_error(); }
  if (conn->get_packet_type() != ESP32_MYSQL_EOF_PACKET || conn->packet_len != 5)
    return failed(MySQL_Error::MALFORMED_PACKET);
  uint16_t status;
  if (!conn->read_status(status)) return capture_error();
  columns_read = true;
  state = State::ROWS;
  return true;
}

column_names *ESP32_MySQL_Query::get_columns()
{
  if (state == State::HEADER && !read_columns()) return NULL;
  return columns_read && !has_error() ? &columns : NULL;
}

bool ESP32_MySQL_Query::read_row()
{
  if (!active()) return false;
  free_row_buffer();
  if (!conn->read_packet()) return capture_error();
  if (conn->get_packet_type() == ESP32_MYSQL_ERROR_PACKET) { conn->parse_error_packet(); return capture_error(); }
  if (conn->get_packet_type() == ESP32_MYSQL_EOF_PACKET && conn->packet_len < 9) {
    uint16_t status;
    if (!conn->read_status(status)) return capture_error();
    complete(status); return !has_error();
  }
  int offset = 4;
  for (int f = 0; f < num_cols; ++f) {
    row.values[f] = read_string(&offset);
    if (has_error()) { free_row_buffer(); return false; }
  }
  if (offset != conn->packet_len + 4) return failed(MySQL_Error::MALFORMED_PACKET);
  return true;
}

row_values *ESP32_MySQL_Query::get_next_row()
{
  if (has_error() || state == State::DONE || state == State::IDLE) return NULL;
  if (state == State::HEADER && !read_columns()) return NULL;
  if (state == State::ROWS && !read_row()) return NULL;
  if (state == State::ROWS) return &row;
  // Consume all trailing result sets and the final CALL OK before returning EOF.
  if (state == State::MORE) finish();
  return NULL;
}

bool ESP32_MySQL_Query::finish()
{
  if (has_error()) return false;
  if (state == State::IDLE || state == State::DONE) return true;
  if (!active()) return false;
  ESP32_MYSQL_LOGDEBUG("Finishing unread query response");
  while (!has_error() && state != State::DONE) {
    if (uint32_t(millis() - conn->query_started) >= conn->query_timeout) {
      failed(MySQL_Error::TIMEOUT); break;
    }
    if (state == State::HEADER) { if (!read_columns()) break; }
    else if (state == State::ROWS) { if (!read_row()) break; }
    else if (state == State::MORE) {
      free_columns_buffer(); free_row_buffer();
      if (!read_response()) break;
    } else { failed(MySQL_Error::MALFORMED_PACKET); break; }
  }
  return !has_error();
}

bool ESP32_MySQL_Query::clear_ok_packet() { return finish(); }

void ESP32_MySQL_Query::close()
{
  // Destructors cannot report errors; use finish() before accepting business data.
  if (conn && conn->response_owner == this && session == conn->generation) finish();
  free_row_buffer(); free_columns_buffer();
}

void ESP32_MySQL_Query::free_columns_buffer()
{
  for (int f = 0; f < MAX_FIELDS; ++f) {
    if (columns.fields[f]) {
      free(columns.fields[f]->db); free(columns.fields[f]->table);
      free(columns.fields[f]->name); free(columns.fields[f]);
      columns.fields[f] = NULL;
    }
  }
  columns.num_fields = 0; num_cols = 0; columns_read = false;
}

void ESP32_MySQL_Query::free_row_buffer()
{
  for (int f = 0; f < MAX_FIELDS; ++f) { free(row.values[f]); row.values[f] = NULL; }
}

void ESP32_MySQL_Query::show_results()
{
  column_names *cols = get_columns();
  if (!cols) return;
  for (int f = 0; f < cols->num_fields; ++f) ESP32_MYSQL_LOGERROR1("Column:", cols->fields[f]->name);
  while (get_next_row()) {
    for (int f = 0; f < num_cols; ++f) ESP32_MYSQL_LOGERROR1("Value:", row.values[f] ? row.values[f] : "NULL");
  }
}
#endif
