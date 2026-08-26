#include <Wire.h>
#include <Adafruit_INA219.h>
#include <esp_now.h>
#include <WiFi.h>

// --- ピン設定 (ESP32-C3のデフォルトI2Cピン例) ---
#define SDA_PIN 5
#define SCL_PIN 6

// --- 閾値設定 (送信側12Vでの計測電流値: mA) ---
// 実際のコイル動作に合わせて調整してください
const float CHARGE_START_THRESHOLD_MA = 220;//80.0;  // 充電開始とみなす電流値
const float CHARGE_DONE_THRESHOLD_MA  = 210;//30.0;  // 満充電（完了）とみなす電流値
const unsigned long DONE_CHECK_TIME_MS = 5000; // 満充電判定の継続時間（5秒）

// --- ESP-NOW 送信先の列車MACアドレス（各自変更） ---
uint8_t trainMacAddress[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}; // ブロードキャスト用例

// --- 列車に送るデータ構造体 ---
typedef struct struct_message {
  uint8_t command; // 0: 待機/停止, 1: 充電中, 2: 充電完了(発車可能)
  float voltage;   // 電圧(V)
  float current;   // 電流(mA)
} struct_message;

struct_message sendData;
Adafruit_INA219 ina219;

// ステータス管理
enum ChargeState { STATE_IDLE, STATE_CHARGING, STATE_COMPLETE };
ChargeState currentState = STATE_IDLE;
unsigned long completeTimer = 0;

void setup() {
  Serial.begin(115200);
  while (!Serial) delay(10);

  // I2Cバス初期化
  Wire.begin(SDA_PIN, SCL_PIN);

  // INA219 初期化
  if (!ina219.begin()) {
    Serial.println("INA219 検出失敗！配線を確認してください。");
    while (1) { delay(10); }
  }
  Serial.println("INA219 初期化完了");

  // Wi-Fi & ESP-NOW 初期化 (ステーション・列車間直接通信用)
  WiFi.mode(WIFI_STA);
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW 初期化失敗");
    return;
  }

  // ピア（送信先列車）の登録
  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, trainMacAddress, 6);
  peerInfo.channel = 0;  
  peerInfo.encrypt = false;
  if (esp_now_add_peer(&peerInfo) != ESP_OK) {
    Serial.println("ピア追加失敗");
  }
}

void loop() {
  // INA219 からデータ取得
  float busVoltage = ina219.getBusVoltage_V();
  float current_mA = ina219.getCurrent_mA();

  Serial.print("12V Bus Voltage: "); Serial.print(busVoltage); Serial.println(" V");
  Serial.print("12V Current:     "); Serial.print(current_mA-78); Serial.println(" mA");

  // --- 状態遷移ロジック ---
  switch (currentState) {

    case STATE_IDLE:
      // 待機状態：電流が閾値を超えたら「充電開始」
      if (current_mA > CHARGE_START_THRESHOLD_MA) {
        currentState = STATE_CHARGING;
        Serial.println("【状態変更】列車接続 / 充電開始を検知");
        sendCommandToTrain(1, busVoltage, current_mA); // 充電中通知
      }
      break;

    case STATE_CHARGING:
      // 充電中：電流が充電完了閾値を下回ったかチェック
      if (current_mA < CHARGE_DONE_THRESHOLD_MA) {
        if (completeTimer == 0) {
          completeTimer = millis(); // タイマー開始
        } else if (millis() - completeTimer >= DONE_CHECK_TIME_MS) {
          // 指定時間（例:5秒）連続で電流が低い場合は「満充電」
          currentState = STATE_COMPLETE;
          Serial.println("【状態変更】充電完了を検知！");
          sendCommandToTrain(2, busVoltage, current_mA); // 充電完了（発車OK）通知
        }
      } else {
        completeTimer = 0; // 電流が戻った場合はタイマーリセット
      }

      // 列車が途中で離脱した場合（電流が極端に落ちた場合）
      if (current_mA < 10.0) {
        currentState = STATE_IDLE;
        completeTimer = 0;
        Serial.println("【状態変更】列車が離脱しました");
        sendCommandToTrain(0, busVoltage, current_mA);
      }
      break;

    case STATE_COMPLETE:
      // 充電完了状態：列車が発車して電流が低くなったらIDLEに戻す
      if (current_mA < 10.0) {
        currentState = STATE_IDLE;
        completeTimer = 0;
        Serial.println("【状態変更】列車発車完了 / 待機状態へ");
        sendCommandToTrain(0, busVoltage, current_mA);
      }
      break;
  }

  delay(500); // 500msごとに計測・判定
}

// 列車へESP-NOWで指示データを送信する関数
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