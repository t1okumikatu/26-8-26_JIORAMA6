#include <Wire.h>
#include <Adafruit_INA219.h>
#include <esp_now.h>
#include <WiFi.h>
#include <WebServer.h>

// --- ピン設定 (ESP32-C3 / S3) ---
#define SDA_PIN 5
#define SCL_PIN 6

// --- Wi-Fiアクセスポイント設定（スマホで接続するWi-Fi名） ---
const char* ap_ssid     = "Train-Charge-Monitor";
const char* ap_password = "12345678"; // 8文字以上
// 固定IPアドレス設定
IPAddress local_ip(192, 168, 4, 1);
IPAddress gateway(192, 168, 4, 1);
IPAddress subnet(255, 255, 255, 0);

// --- 閾値設定 (実測値に調整済み) ---
const float CHARGE_START_THRESHOLD_MA = 200.0; // 充電開始閾値
const float CHARGE_DONE_THRESHOLD_MA  = 170.0; // 充電完了閾値
const unsigned long DONE_CHECK_TIME_MS = 5000;  // 満充電判定時間（5秒）

// --- ESP-NOW 送信先の列車MACアドレス ---
uint8_t trainMacAddress[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// --- 送信データ構造体 ---
typedef struct struct_message {
  uint8_t command; // 0: 待機/停止, 1: 充電中, 2: 充電完了
  float voltage;   // 電圧(V)
  float current;   // 電流(mA)
} struct_message;

struct_message sendData;
Adafruit_INA219 ina219;
WebServer server(80);

// ステータス管理
enum ChargeState { STATE_IDLE, STATE_CHARGING, STATE_COMPLETE };
ChargeState currentState = STATE_IDLE;
unsigned long completeTimer = 0;

// グローバル変数（最新値保持用）
float current_busVoltage = 0.0;
float current_displaymA  = 0.0;
float current_powerMW    = 0.0;

// --- スマホ閲覧用 HTML WebUI ---
const char HTML_CONTENT[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>充電ステーション モニター</title>
  <style>
    body { font-family: Arial, sans-serif; text-align: center; background: #121212; color: #fff; margin: 0; padding: 20px; }
    h2 { color: #00e676; margin-bottom: 10px; }
    .status { font-size: 1.2em; padding: 10px; margin-bottom: 15px; border-radius: 8px; font-weight: bold; }
    .idle { background: #333; color: #aaa; }
    .charging { background: #ff9800; color: #fff; }
    .complete { background: #4caf50; color: #fff; }
    .card { background: #1e1e1e; border-radius: 12px; padding: 15px; margin: 10px auto; max-width: 300px; box-shadow: 0 4px 6px rgba(0,0,0,0.3); }
    .label { font-size: 0.9em; color: #aaa; }
    .value { font-size: 2.2em; font-weight: bold; margin-top: 5px; color: #38ef7d; }
    .unit { font-size: 0.5em; color: #fff; }
  </style>
</head>
<body>
  <h2>🚆 充電ステーション</h2>
  <div id="st_box" class="status idle">待機中</div>

  <div class="card"><div class="label">供給電圧 (Voltage)</div><div class="value"><span id="v">0.00</span> <span class="unit">V</span></div></div>
  <div class="card"><div class="label">充電電流 (Current)</div><div class="value"><span id="i">0.0</span> <span class="unit">mA</span></div></div>
  <div class="card"><div class="label">消費電力 (Power)</div><div class="value"><span id="p">0.0</span> <span class="unit">mW</span></div></div>

  <script>
    setInterval(() => {
      fetch('/data')
        .then(res => res.json())
        .then(data => {
          document.getElementById('v').innerText = data.v.toFixed(2);
          document.getElementById('i').innerText = data.i.toFixed(1);
          document.getElementById('p').innerText = data.p.toFixed(1);

          const box = document.getElementById('st_box');
          if (data.st === 1) {
            box.innerText = "⚡ 充電中";
            box.className = "status charging";
          } else if (data.st === 2) {
            box.innerText = "✅ 充電完了 (発車可)";
            box.className = "status complete";
          } else {
            box.innerText = "⚪ 待機中";
            box.className = "status idle";
          }
        });
    }, 500);
  </script>
</body>
</html>
)rawliteral";

// Webリクエスト処理
void handleRoot() { server.send(200, "text/html", HTML_CONTENT); }
void handleData() {
  String json = "{\"v\":" + String(current_busVoltage) +
                ",\"i\":" + String(current_displaymA) +
                ",\"p\":" + String(current_powerMW) +
                ",\"st\":" + String(currentState) + "}";
  server.send(200, "application/json", json);
}

void setup() {
  Serial.begin(115200);
  
  // シリアル接続待ち（最大3秒）
  int timeout = 0;
  while (!Serial && timeout < 30) { delay(100); timeout++; }

  Wire.begin(SDA_PIN, SCL_PIN);

  if (!ina219.begin()) {
    Serial.println("INA219 検出失敗！配線を確認してください。");
    while (1) { delay(10); }
  }
  Serial.println("INA219 初期化完了");

  // --- Wi-Fi Access Point 起動 & ESP-NOW 設定 ---
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(ap_ssid, ap_password);
  
  Serial.print("アクセスポイント起動: "); Serial.println(ap_ssid);
  Serial.print("スマホアクセス用IP: http://"); Serial.println(WiFi.softAPIP());

  // ESP-NOW 初期化
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW 初期化失敗");
    return;
  }

  // ピア登録
  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, trainMacAddress, 6);
  peerInfo.channel = 1; 
  peerInfo.encrypt = false;
  if (esp_now_add_peer(&peerInfo) != ESP_OK) {
    Serial.println("ピア追加失敗");
  }

  // Webサーバー開始
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.begin();
}

void loop() {
  server.handleClient(); // スマホWebからの通信を処理

  // INA219 データ取得
  float raw_current_mA = ina219.getCurrent_mA();
  current_busVoltage   = ina219.getBusVoltage_V();
  //current_displaymA    = raw_current_mA - 60.0; // 実測オフセット調整
  current_displaymA    = raw_current_mA; // 実測オフセット調整
  current_powerMW      = ina219.getPower_mW();

  Serial.print("12V Bus Voltage: "); Serial.print(current_busVoltage); Serial.println(" V");
  Serial.print("12V Current:     "); Serial.print(current_displaymA); Serial.println(" mA");

  // --- 状態遷移ロジック（そのまま維持） ---
  switch (currentState) {

    case STATE_IDLE:
      if (raw_current_mA > CHARGE_START_THRESHOLD_MA) {
        currentState = STATE_CHARGING;
        Serial.println("【状態変更】列車接続 / 充電開始を検知");
        sendCommandToTrain(1, current_busVoltage, current_displaymA);
      }
      break;

    case STATE_CHARGING:
      if (raw_current_mA < CHARGE_DONE_THRESHOLD_MA) {
        if (completeTimer == 0) {
          completeTimer = millis();
        } else if (millis() - completeTimer >= DONE_CHECK_TIME_MS) {
          currentState = STATE_COMPLETE;
          Serial.println("【状態変更】充電完了を検知！");
          sendCommandToTrain(2, current_busVoltage, current_displaymA);
        }
      } else {
        completeTimer = 0;
      }

      if (raw_current_mA < 80.0) {
        currentState = STATE_IDLE;
        completeTimer = 0;
        Serial.println("【状態変更】列車が離脱しました");
        sendCommandToTrain(0, current_busVoltage, current_displaymA);
      }
      break;

    case STATE_COMPLETE:
      if (raw_current_mA <20.0) {
        currentState = STATE_IDLE;
        completeTimer = 0;
        Serial.println("【状態変更】列車発車完了 / 待機状態へ");
        sendCommandToTrain(0, current_busVoltage, current_displaymA);
      }
      break;
  }

  delay(500);
}

void sendCommandToTrain(uint8_t cmd, float v, float i) {
  sendData.command = cmd;
  sendData.voltage = v;
  sendData.current = i;

  esp_err_t result = esp_now_send(trainMacAddress, (uint8_t *) &sendData, sizeof(sendData));
  if (result == ESP_OK) {
    Serial.print("列車へコマンド送信成功: "); Serial.println(cmd);
  } else {
    Serial.println("コマンド送信失敗");
  }
}