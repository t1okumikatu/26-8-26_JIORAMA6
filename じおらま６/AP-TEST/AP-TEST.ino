#include <WiFi.h>
#include <WebServer.h>

const char* ap_ssid     = "Train-Charge-Monitor";
const char* ap_password = "12345678";

WebServer server(80);

void handleRoot() {
  server.send(200, "text/html", "<h1>ESP32 Wi-Fi AP Test Success!</h1>");
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  // 完全リセット後にAP設定
  WiFi.persistent(false);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(100);

  WiFi.mode(WIFI_AP);
  bool result = WiFi.softAP(ap_ssid, ap_password, 1, 0, 4); // チャネル1, 非非表示, 最大4台

  if (result) {
    Serial.println("======================================");
    Serial.println("✅ Access Point Created Successfully!");
    Serial.print("SSID: "); Serial.println(ap_ssid);
    Serial.print("IP: "); Serial.println(WiFi.softAPIP());
    Serial.println("======================================");
  } else {
    Serial.println("❌ Failed to start Access Point");
  }

  server.on("/", handleRoot);
  server.begin();
}

void loop() {
  server.handleClient();
  delay(10);
}