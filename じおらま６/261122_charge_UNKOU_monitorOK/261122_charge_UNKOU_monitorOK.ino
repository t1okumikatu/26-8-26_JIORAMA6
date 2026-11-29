#include <Wire.h>
#include <Adafruit_INA219.h>
#include <esp_now.h>
#include <WiFi.h>
#include <WebServer.h>

// --- ピン設定 (ESP32-C3 / S3) ---
#define SDA_PIN 5
#define SCL_PIN 6

// --- INA219 I2C アドレス設定 (2台分) ---
#define INA219_ADDR_ST1 0x40  // ST1
#define INA219_ADDR_ST2 0x41  // ST2

// --- Wi-Fiアクセスポイント設定 ---
const char* ap_ssid     = "Train-2DAICharge-Monitor";
const char* ap_password = "12345678";
IPAddress local_ip(192, 168, 4, 1);
IPAddress gateway(192, 168, 4, 1);
IPAddress subnet(255, 255, 255, 0);

// --- 閾値設定 ---
const float CHARGE_START_THRESHOLD_MA  = 400.0;
const float DISPLAY_START_THRESHOLD_MA = 200.0;
const float CHARGE_DONE_THRESHOLD_MA   = 200.0;
const float LEAVE_THRESHOLD_MA         = 150.0;
const unsigned long DONE_CHECK_TIME_MS = 5000;

// --- 充電・推測用定数 ---
const float WIRELESS_EFFICIENCY = 0.85;
const float CHG_IC_EFFICIENCY   = 0.90;
const float BAT_INTERNAL_RES    = 0.05;

// --- ESP-NOW 送信先の列車MACアドレス ---
uint8_t trainMacAddress[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// 列車・ステーション間でやり取りするメッセージ構造体
struct __attribute__((packed)) CombinedPayload {
  uint8_t header;       // data[0]  (99)
  uint8_t train1_speed; // data[1]
  uint8_t fb_light3;    // data[2]
  uint8_t train2_speed; // data[3]
  uint8_t fb_light4;    // data[4]
  uint8_t train3_speed; // data[5]
  uint8_t data5_light;  // data[6]
  uint8_t train4_speed; // data[7]
  uint8_t data6_light;  // data[8]
  uint8_t train1_poji;  // data[9]
  uint8_t train2_poji;  // data[10]
  uint8_t train3_poji;  // data[11]
  uint8_t train4_poji;  // data[12]
  uint8_t Data5_SIn;    // data[13]
  uint8_t Data6_SOut;   // data[14]
  uint8_t Data7_Sub;    // data[15]
  uint8_t Data8_Main;   // data[16]
  uint8_t ctr;          // data[17]
  uint8_t startbutton;  // data[18]
  uint8_t data88;       // data[19]  (88:電圧, 85:電流, etc)
  float voltage;        
};

CombinedPayload incomingPack;
CombinedPayload stationData;

// 各データ保持用変数
float lastKnownVoltage = 0.0;
float lastKnownDelay = 0.0; 
float lastKnownCurrent = 0.0;
float lastKnownVoltage2 = 0.0;
float lastKnownCurrent2 = 0.0;

Adafruit_INA219 ina219_1(INA219_ADDR_ST1);
Adafruit_INA219 ina219_2(INA219_ADDR_ST2);

WebServer server(80);

enum ChargeState { STATE_IDLE, STATE_CHARGING, STATE_COMPLETE };

struct StationData {
  ChargeState state = STATE_IDLE;
  unsigned long completeTimer = 0;
  float busVoltage = 0.0;
  float displaymA = 0.0;
  float powerMW = 0.0;
  String est_charge_phase = "⚪ 未接続 / 待機中";
};

StationData stData[2];

// ESP-NOW データ受信コールバック
void OnDataRecv(const esp_now_recv_info *info, const uint8_t *incomingData, int len) {
  if (len < sizeof(CombinedPayload)) return;
  memcpy(&incomingPack, incomingData, sizeof(CombinedPayload));

  uint8_t h = incomingPack.header;
  uint8_t t = incomingPack.data88;

  if (h == 98) {
    // ---- Train2 (header=98) ----
    if (t == 88) {
      if (incomingPack.voltage > 0.01) lastKnownVoltage2 = incomingPack.voltage;
    } else if (t == 85) {
      lastKnownCurrent2 = incomingPack.voltage;
    }
  }
  else if ((h == 99 || h == 97) && (t == 88 || t == 85 || t == 77 || t == 66)) {
    // ---- Train1 (header=99) ----
    stationData = incomingPack;

    if (t == 77 || t == 66) {
      lastKnownDelay = stationData.voltage;
    } else if (t == 88) {
      if (stationData.voltage > 0.01) lastKnownVoltage = stationData.voltage;
    } else if (t == 85) {
      lastKnownCurrent = stationData.voltage;
    }
  }
}

// --- HTML WebUI (左：運行モニタ / 中：実測モニタ1,2 / 右：充電モニタ1,2) ---
const char HTML_CONTENT[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
    <meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <title>統合列車モニタリングシステム</title>
    <style>
        body { font-family: Arial, sans-serif; text-align: center; background: #121212; color: #fff; margin: 0; padding: 10px; }
        h2 { color: #00e676; margin: 10px 0 15px 0; font-size: 1.5em; }
        
        .grid-container {
          display: flex;
          flex-wrap: wrap;
          justify-content: center;
          gap: 12px;
          max-width: 1250px;
          margin: 0 auto;
        }
        .col-block {
          background: #1a1a1a;
          border-radius: 12px;
          padding: 12px;
          flex: 1 1 320px;
          max-width: 380px;
          border: 1px solid #333;
          box-shadow: 0 4px 8px rgba(0,0,0,0.4);
          box-sizing: border-box;
          text-align: left;
        }
        
        .col-title {
          font-size: 1.15em;
          font-weight: bold;
          margin-bottom: 12px;
          padding-bottom: 6px;
          border-bottom: 2px solid #333;
          text-align: center;
        }
        .title-left { color: #ab47bc; border-color: #ab47bc; }
        .title-mid  { color: #ffb74d; border-color: #ffb74d; }
        .title-right{ color: #4fc3f7; border-color: #4fc3f7; }

        .sub-section {
          background: #242424;
          border-radius: 8px;
          padding: 10px;
          margin-bottom: 10px;
        }
        .sub-title {
          font-size: 0.9em;
          font-weight: bold;
          color: #00e676;
          margin-bottom: 6px;
        }
        
        .status { font-size: 0.9em; padding: 6px; border-radius: 6px; font-weight: bold; text-align: center; margin-bottom: 6px; }
        .idle { background: #333; color: #aaa; }
        .charging { background: #ff9800; color: #fff; }
        .complete { background: #4caf50; color: #fff; }

        .card { background: #1a1a1a; border-radius: 6px; padding: 6px 10px; margin: 4px 0; display: flex; justify-content: space-between; align-items: center; border: 1px solid #333; }
        .label { font-size: 0.8em; color: #aaa; }
        .value { font-size: 1.1em; font-weight: bold; color: #38ef7d; text-align: right; font-family: monospace; }
        .unit { font-size: 0.7em; color: #fff; }
        .sub-info { font-size: 0.75em; color: #ffb74d; margin-top: 4px; text-align: center; }
    </style>
</head>
<body>
  <h2>🚆 運行・実測・充電 統合モニター</h2>
  
  <div class="grid-container">
    
    <!-- 左：運行モニタ -->
    <div class="col-block" style="display: flex; flex-direction: column; justify-content: space-between;">
      <div>
        <div class="col-title title-left">🚦 運行状況モニタ</div>
        
        <div class="card"><span class="label">Train Spd1:</span><span class="value" id="d1">-</span></div>
        <div class="card"><span class="label">Train Spd2:</span><span class="value" id="d3">-</span></div>
        <div class="card"><span class="label">Train Spd3:</span><span class="value" id="d5">-</span></div>
        <div class="card"><span class="label">Train Spd4:</span><span class="value" id="d7">-</span></div>
        
        <div class="card"><span class="label">Train1 / 2 位置:</span><span class="value"><span id="d9">-</span> / <span id="d10">-</span></span></div>
        <div class="card"><span class="label">Train3 / 4 位置:</span><span class="value"><span id="d11">-</span> / <span id="d12">-</span></span></div>
        
        <div class="card"><span class="label">SIn / SOut:</span><span class="value" id="custom_status">- / -</span></div>
        <div class="card"><span class="label">Counter / StartBtn:</span><span class="value"><span id="d17">-</span> / <span id="d18">-</span></span></div>
      </div>
      
      <div style="margin-top: 10px;">
        <div class="sub-section" style="margin-bottom:0;">
          <div class="sub-title" style="font-size:0.8em;">ST1 / ST2 状態</div>
          <div id="st_box_0" class="status idle" style="font-size:0.8em; padding:4px; margin-bottom:4px;">ST1: 待機中</div>
          <div id="st_box_1" class="status idle" style="font-size:0.8em; padding:4px; margin-bottom:0;">ST2: 待機中</div>
        </div>
      </div>
    </div>

    <!-- 中：実測モニタ (Train 1 & Train 2) -->
    <div class="col-block">
      <div class="col-title title-mid">📱 実測モニタ (Train 1, 2)</div>
      
      <div class="sub-section">
        <div class="sub-title">🚆 Train 1 実測値</div>
        <div class="card"><span class="label">実測電圧</span><span class="value"><span id="tr_v_0">0.00</span> <span class="unit">V</span></span></div>
        <div class="card"><span class="label">実測電流</span><span class="value"><span id="tr_i_0">0.0</span> <span class="unit">mA</span></span></div>
      </div>

      <div class="sub-section" style="margin-bottom:0;">
        <div class="sub-title">🚆 Train 2 実測値</div>
        <div class="card"><span class="label">実測電圧</span><span class="value"><span id="tr_v_1">0.00</span> <span class="unit">V</span></span></div>
        <div class="card"><span class="label">実測電流</span><span class="value"><span id="tr_i_1">0.0</span> <span class="unit">mA</span></span></div>
      </div>
    </div>

    <!-- 右：充電モニタ (ST1 & ST2 の充電・推測データ) -->
    <div class="col-block">
      <div class="col-title title-right">⚡ 充電モニタ (ST 1, 2 推測)</div>
      
      <div class="sub-section">
        <div class="sub-title">⚡ Station 1 給電・推測</div>
        <div class="card"><span class="label">供給電圧</span><span class="value"><span id="v_0">0.00</span> <span class="unit">V</span></span></div>
        <div class="card"><span class="label">充電電流</span><span class="value"><span id="i_0">0.0</span> <span class="unit">mA</span></span></div>
        <div class="card"><span class="label">消費電力</span><span class="value"><span id="p_0">0.0</span> <span class="unit">mW</span></span></div>
        <div class="sub-info" id="phase_0">⚪ 未接続 / 待機中</div>
      </div>

      <div class="sub-section" style="margin-bottom:0;">
        <div class="sub-title">⚡ Station 2 給電・推測</div>
        <div class="card"><span class="label">供給電圧</span><span class="value"><span id="v_1">0.00</span> <span class="unit">V</span></span></div>
        <div class="card"><span class="label">充電電流</span><span class="value"><span id="i_1">0.0</span> <span class="unit">mA</span></span></div>
        <div class="card"><span class="label">消費電力</span><span class="value"><span id="p_1">0.0</span> <span class="unit">mW</span></span></div>
        <div class="sub-info" id="phase_1">⚪ 未接続 / 待機中</div>
      </div>
    </div>

  </div>

  <script>
    function updateUI(data) {
      // 運行モニタ更新
      document.getElementById('d1').innerText  = data.d1;
      document.getElementById('d3').innerText  = data.d3;
      document.getElementById('d5').innerText  = data.d5;
      document.getElementById('d7').innerText  = data.d7;
      document.getElementById('d9').innerText  = data.d9;
      document.getElementById('d10').innerText = data.d10;
      document.getElementById('d11').innerText = data.d11;
      document.getElementById('d12').innerText = data.d12;
      document.getElementById('d17').innerText = data.d17;
      document.getElementById('d18').innerText = data.d18;
      
      var sinVal = data.d13;
      var soutVal = data.d14;
      if (sinVal == 1) sinVal = "SUB"; else if (sinVal == 2 || sinVal == 0) sinVal = "MAIN";
      if (soutVal == 1) soutVal = "SUB"; else if (soutVal == 2 || soutVal == 0) soutVal = "MAIN";
      document.getElementById('custom_status').innerText = sinVal + " / " + soutVal;

      // 中：実測モニタ 1, 2 更新
      document.getElementById('tr_v_0').innerText = data.tr1_v.toFixed(2);
      document.getElementById('tr_i_0').innerText = data.tr1_i.toFixed(1);
      document.getElementById('tr_v_1').innerText = data.tr2_v.toFixed(2);
      document.getElementById('tr_i_1').innerText = data.tr2_i.toFixed(1);

      // 右：充電モニタ (ST1, ST2) 更新
      [0, 1].forEach(idx => {
        const st = (idx === 0) ? data.st1 : data.st2;
        document.getElementById('v_' + idx).innerText = st.v.toFixed(2);
        document.getElementById('i_' + idx).innerText = st.i.toFixed(1);
        document.getElementById('p_' + idx).innerText = st.p.toFixed(1);
        document.getElementById('phase_' + idx).innerText = st.bphase;

        const box = document.getElementById('st_box_' + idx);
        const stName = (idx === 0) ? 'ST1' : 'ST2';
        if (st.st === 1) {
          box.innerText = stName + ": ⚡ 充電中";
          box.className = "status charging";
        } else if (st.st === 2) {
          box.innerText = stName + ": ✅ 充電完了";
          box.className = "status complete";
        } else {
          box.innerText = stName + ": ⚪ 待機中";
          box.className = "status idle";
        }
      });
    }

    setInterval(() => {
      fetch('/data')
        .then(res => res.json())
        .then(data => updateUI(data))
        .catch(err => console.error(err));
    }, 500);
  </script>
</body>
</html>
)rawliteral";

// --- 充電・推測計算関数 ---
void estimateBatteryStatus(int id, float raw_current_mA, float power_mW) {
  if (stData[id].state == STATE_IDLE || raw_current_mA < CHARGE_START_THRESHOLD_MA) {
    stData[id].est_charge_phase = "⚪ 未接続 / 待機中";
    return;
  }
  if (stData[id].state == STATE_COMPLETE) {
    stData[id].est_charge_phase = "✅ 満充電完了 (4.20V)";
    return;
  }
  if (raw_current_mA >= 900.0) {
    stData[id].est_charge_phase = "⚡ 急速充電中 (CCモード)";
  } else {
    stData[id].est_charge_phase = "🔋 仕上げ充電中 (CVモード)";
  }
}

void handleRoot() { server.send(200, "text/html", HTML_CONTENT); }

void handleData() {
  String json = "{";
  // 運行モニタ用データ (stationDataから)
  json += "\"d1\":" + String(stationData.train1_speed) + ",";
  json += "\"d3\":" + String(stationData.train2_speed) + ",";
  json += "\"d5\":" + String(stationData.train3_speed) + ",";
  json += "\"d7\":" + String(stationData.train4_speed) + ",";
  json += "\"d9\":" + String(stationData.train1_poji) + ",";
  json += "\"d10\":" + String(stationData.train2_poji) + ",";
  json += "\"d11\":" + String(stationData.train3_poji) + ",";
  json += "\"d12\":" + String(stationData.train4_poji) + ",";
  json += "\"d13\":" + String(stationData.Data5_SIn) + ",";
  json += "\"d14\":" + String(stationData.Data6_SOut) + ",";
  json += "\"d17\":" + String(stationData.ctr) + ",";
  json += "\"d18\":" + String(stationData.startbutton) + ",";

  // 実測モニタデータ (Train 1 & 2)
  json += "\"tr1_v\":" + String(lastKnownVoltage) + ",";
  json += "\"tr1_i\":" + String(lastKnownCurrent) + ",";
  json += "\"tr2_v\":" + String(lastKnownVoltage2) + ",";
  json += "\"tr2_i\":" + String(lastKnownCurrent2) + ",";

  // ST1 データ
  json += "\"st1\":{";
  json += "\"v\":" + String(stData[0].busVoltage) + ",";
  json += "\"i\":" + String(stData[0].displaymA) + ",";
  json += "\"p\":" + String(stData[0].powerMW) + ",";
  json += "\"bphase\":\"" + stData[0].est_charge_phase + "\",";
  json += "\"st\":" + String(stData[0].state) + "},";

  // ST2 データ
  json += "\"st2\":{";
  json += "\"v\":" + String(stData[1].busVoltage) + ",";
  json += "\"i\":" + String(stData[1].displaymA) + ",";
  json += "\"p\":" + String(stData[1].powerMW) + ",";
  json += "\"bphase\":\"" + stData[1].est_charge_phase + "\",";
  json += "\"st\":" + String(stData[1].state) + "}";

  json += "}";
  server.send(200, "application/json", json);
}

void sendCommandToTrain(uint8_t station_id, uint8_t cmd, float v, float i) {
  CombinedPayload sendPack;
  memset(&sendPack, 0, sizeof(sendPack));
  sendPack.header = 99;
  sendPack.data88 = cmd; // 1:充電中, 2:充電完了, 0:待機
  sendPack.voltage = v;
  esp_now_send(trainMacAddress, (uint8_t *)&sendPack, sizeof(sendPack));
}

void setup() {
  Serial.begin(115200);

  Wire.begin(SDA_PIN, SCL_PIN);
  ina219_1.begin();
  ina219_2.begin();

  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(local_ip, gateway, subnet);
  WiFi.softAP(ap_ssid, ap_password);

  if (esp_now_init() == ESP_OK) {
    esp_now_register_recv_cb(OnDataRecv);
    
    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, trainMacAddress, 6);
    peerInfo.channel = 1;
    peerInfo.encrypt = false;
    esp_now_add_peer(&peerInfo);
  }

  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.begin();
}

void processStation(int id, Adafruit_INA219 &ina) {
  float raw_current_mA = ina.getCurrent_mA();
  stData[id].busVoltage = ina.getBusVoltage_V();

  if (raw_current_mA < DISPLAY_START_THRESHOLD_MA) {
    stData[id].displaymA = 0.0;
    stData[id].powerMW   = 0.0;
  } else {
    stData[id].displaymA = raw_current_mA;
    stData[id].powerMW   = stData[id].busVoltage * raw_current_mA;
  }

  switch (stData[id].state) {
    case STATE_IDLE:
      if (raw_current_mA >= CHARGE_START_THRESHOLD_MA) {
        stData[id].state = STATE_CHARGING;
        stData[id].completeTimer = 0;
        sendCommandToTrain(id, 1, stData[id].busVoltage, stData[id].displaymA);
      }
      break;

    case STATE_CHARGING:
      if (raw_current_mA < CHARGE_DONE_THRESHOLD_MA && raw_current_mA >= LEAVE_THRESHOLD_MA) {
        if (stData[id].completeTimer == 0) {
          stData[id].completeTimer = millis();
        } else if (millis() - stData[id].completeTimer >= DONE_CHECK_TIME_MS) {
          stData[id].state = STATE_COMPLETE;
          sendCommandToTrain(id, 2, stData[id].busVoltage, stData[id].displaymA);
        }
      } else {
        stData[id].completeTimer = 0;
      }

      if (raw_current_mA < LEAVE_THRESHOLD_MA) {
        stData[id].state = STATE_IDLE;
        stData[id].completeTimer = 0;
        sendCommandToTrain(id, 0, stData[id].busVoltage, stData[id].displaymA);
      }
      break;

    case STATE_COMPLETE:
      if (raw_current_mA < LEAVE_THRESHOLD_MA) {
        stData[id].state = STATE_IDLE;
        stData[id].completeTimer = 0;
        sendCommandToTrain(id, 0, stData[id].busVoltage, stData[id].displaymA);
      }
      break;
  }

  estimateBatteryStatus(id, raw_current_mA, stData[id].powerMW);
}

void loop() {
  server.handleClient();

  processStation(0, ina219_1);
  processStation(1, ina219_2);

  delay(500);
}