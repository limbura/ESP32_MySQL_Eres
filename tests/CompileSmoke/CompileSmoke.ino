#include <WiFi.h>
#include <ESP32_MySQL_Eres.h>
WiFiClient networkClient;
ESP32_MySQL_Connection connection(&networkClient);
char username[] = "test";
char password[] = "test";
void setup() {
  if (connection.connectNonBlocking("127.0.0.1", 3306, username, password) != RESULT_OK) return;
  ESP32_MySQL_Query query(&connection);
  if (query.execute("SELECT 1", 5000)) {
    column_names *columns = query.get_columns();
    row_values *row = query.get_next_row();
    if (columns && row) Serial.println(row->values[0]);
    if (!query.finish()) Serial.println(static_cast<uint8_t>(query.last_error()));
  }
  connection.close();
}
void loop() {}
