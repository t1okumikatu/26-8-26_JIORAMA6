#include <Wire.h>
#include <Adafruit_INA219.h>
#include <esp_now.h>
#include <WiFi.h>
#include <WebServer.h>

#define SDA_PIN 5
#define SCL_PIN 6

#define INA219_ADDR_ST1 0x40
#define INA219_ADDR_ST2 0x41

const char* ap_ssid     = "Train-2DAICharge-Monitor";
const char* ap_password = "12345678";
IPAddress local_ip(192, 168, 4, 1);
IPAddress gateway(192, 168, 4, 1);
IPAddress subnet(255, 255, 255, 0);

const float CHARGE_START_THRESHOLD_MA  = 400.0;
const float DISPLAY_START_THRESHOLD_MA = 200.0;
const float CHARGE_DONE_THRESHOLD_MA   = 200.0;
const float LEAVE_THRESHOLD_MA         = 150.0;
const unsigned long DONE_CHECK_TIME_MS = 5000;

const float WIRELESS_EFFICIENCY = 0.85;
const float CHG_IC_EFFICIENCY   = 0.90;
const float BAT_INTERNAL_RES    = 0.05;

uint8_t trainMacAddress[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

struct __attribute__((packed)) CombinedPayload {
  uint8_t header;
  uint8_t train1_speed;
  uint8_t fb_light3;
  uint8_t train2_speed;
  uint8_t fb_light4;
  uint8_t train3_speed;
  uint8_t data5_light;
  uint8_t train4_speed;
  uint8_t data6_light;
  uint8_t train1_poji;
  uint8_t train2_poji;
  uint8_t train3_poji;
  uint8_t train4_poji;
  uint8_t Data5_SIn;
  uint8_t Data6_SOut;
  uint8_t Data7_Sub;
  uint8_t Data8_Main;
  uint8_t ctr;
  uint8_t startbutton;
  uint8_t data88;
  float voltage;
};

CombinedPayload incomingPack;
CombinedPayload stationData;

float lastKnownVoltage = 0.0;
float lastKnownDelay = 0.0; 
float lastKnownCurrent = 0.0;
float lastKnownVoltage2 = 0.0;
float lastKnownCurrent2 = 0.0;
uint8_t train2Signal = 0;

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
  String est_charge_phase = "&#9898; 未接続 / 待機中";
};

StationData stData0;
StationData stData1;

void OnDataRecv(const esp_now_recv_info *info, const uint8_t *incomingData, int len) {
  if (len < sizeof(CombinedPayload)) return;
  memcpy(&incomingPack, incomingData, sizeof(CombinedPayload));

  uint8_t h = incomingPack.header;
  uint8_t t = incomingPack.data88;

  if (h == 98) {
    train2Signal = incomingPack.fb_light4; // ★追加: どのパケットでも信号状態を即反映
    if (t == 88) {
      if (incomingPack.voltage > 0.01) lastKnownVoltage2 = incomingPack.voltage;
    } else if (t == 85) {
      lastKnownCurrent2 = incomingPack.voltage;
    }
  }

  else if ((h == 99 || h == 97) && (t == 88 || t == 85 || t == 77 || t == 66)) {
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

const char HTML_CONTENT[] PROGMEM = 
"<!DOCTYPE html><html><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width, initial-scale=1'>"
"<title>統合列車モニタリングシステム</title><style>"
"body{font-family:Arial,sans-serif;text-align:center;background:#121212;color:#fff;margin:0;padding:10px}"
"h2{color:#00e676;margin:10px 0 15px 0;font-size:1.5em}"
".grid-container{display:flex;flex-wrap:wrap;justify-content:center;gap:12px;max-width:1250px;margin:0 auto}"
".col-block{background:#1a1a1a;border-radius:12px;padding:12px;flex:1 1 320px;max-width:380px;border:1px solid #333;box-shadow:0 4px 8px rgba(0,0,0,0.4);box-sizing:border-box;text-align:left}"
".col-title{font-size:1.15em;font-weight:bold;margin-bottom:12px;padding-bottom:6px;border-bottom:2px solid #333;text-align:center}"
".title-left{color:#ab47bc;border-color:#ab47bc}.title-mid{color:#ffb74d;border-color:#ffb74d}.title-right{color:#4fc3f7;border-color:#4fc3f7}"
".sub-section{background:#242424;border-radius:8px;padding:10px;margin-bottom:10px}"
".sub-title{font-size:0.9em;font-weight:bold;color:#00e676;margin-bottom:6px}"
".status{font-size:0.9em;padding:6px;border-radius:6px;font-weight:bold;text-align:center;margin-bottom:6px}"
".idle{background:#333;color:#aaa}.charging{background:#ff9800;color:#fff}.complete{background:#4caf50;color:#fff}"
".card{background:#1a1a1a;border-radius:6px;padding:6px 10px;margin:4px 0;display:flex;justify-content:space-between;align-items:center;border:1px solid #333}"
".label{font-size:0.8em;color:#aaa}.value{font-size:1.1em;font-weight:bold;color:#38ef7d;text-align:right;font-family:monospace}"
".unit{font-size:0.7em;color:#fff}.sub-info{font-size:0.75em;color:#ffb74d;margin-top:4px;text-align:center}"
".sig-box{display:flex;justify-content:space-around;align-items:center;background:#111;padding:8px;border-radius:8px;border:1px solid #444;margin-top:6px;width:100%;box-sizing:border-box}"
".lamp{width:24px;height:24px;border-radius:50%;border:2px solid #555;transition:0.2s}"
".lamp.red{background:#4a151b}"
".lamp.yellow{background:#4a4215}"
".lamp.green{background:#124227}"
".lamp.red.on{background:#ff1744;border-color:#fff;box-shadow:0 0 15px #ff1744}"
".lamp.yellow.on{background:#ffea00;border-color:#fff;box-shadow:0 0 15px #ffea00}"
".lamp.green.on{background:#00e676;border-color:#fff;box-shadow:0 0 15px #00e676}"
".sig-text{font-size:0.85em;font-weight:bold}"
"</style></head><body>"
"<h2>&#128646; 運行・実測・充電 統合モニター</h2><div class='grid-container'>"
"<div class='col-block' style='display:flex;flex-direction:column;justify-content:space-between'><div>"
"<div class='col-title title-left'>&#128678; 運行状況モニタ</div>"
"<div class='card'><span class='label'>Train Spd1:</span><span class='value' id='d1'>-</span></div>"
"<div class='card'><span class='label'>Train Spd2:</span><span class='value' id='d3'>-</span></div>"
"<div class='card'><span class='label'>Train Spd3:</span><span class='value' id='d5'>-</span></div>"
"<div class='card'><span class='label'>Train Spd4:</span><span class='value' id='d7'>-</span></div>"
"<div class='card'><span class='label'>Train1 / 2 位置:</span><span class='value'><span id='d9'>-</span> / <span id='d10'>-</span></span></div>"
"<div class='card'><span class='label'>Train3 / 4 位置:</span><span class='value'><span id='d11'>-</span> / <span id='d12'>-</span></span></div>"
"<div class='card'><span class='label'>SIn / SOut:</span><span class='value' id='custom_status'>- / -</span></div>"
"<div class='card'><span class='label'>Counter / StartBtn:</span><span class='value'><span id='d17'>-</span> / <span id='d18'>-</span></span></div>"
"<div class='card' style='flex-direction:column;align-items:stretch'>"
"<div style='display:flex;justify-content:space-between;align-items:center'>"
"<span class='label'>Train2 車載信号認識:</span><span class='sig-text' id='sig_label' style='color:#aaa'>&#9898; 信号なし</span></div>"
"<div class='sig-box'><div id='lamp_r' class='lamp red'></div><div id='lamp_y' class='lamp yellow'></div><div id='lamp_g' class='lamp green'></div></div></div></div>"
"<div style='margin-top:10px'><div class='sub-section' style='margin-bottom:0'>"
"<div class='sub-title' style='font-size:0.8em'>ST1 / ST2 状態</div>"
"<div id='st_box_0' class='status idle' style='font-size:0.8em;padding:4px;margin-bottom:4px'>ST1: 待機中</div>"
"<div id='st_box_1' class='status idle' style='font-size:0.8em;padding:4px;margin-bottom:0'>ST2: 待機中</div></div></div></div>"
"<div class='col-block'><div class='col-title title-mid'>&#128241; 実測モニタ (Train 1, 2)</div>"
"<div class='sub-section'><div class='sub-title'>&#128646; Train 1 実測値</div>"
"<div class='card'><span class='label'>実測電圧</span><span class='value'><span id='tr_v_0'>0.00</span> <span class='unit'>V</span></span></div>"
"<div class='card'><span class='label'>実測電流</span><span class='value'><span id='tr_i_0'>0.0</span> <span class='unit'>mA</span></span></div></div>"
"<div class='sub-section' style='margin-bottom:0'><div class='sub-title'>&#128646; Train 2 実測値</div>"
"<div class='card'><span class='label'>実測電圧</span><span class='value'><span id='tr_v_1'>0.00</span> <span class='unit'>V</span></span></div>"
"<div class='card'><span class='label'>実測電流</span><span class='value'><span id='tr_i_1'>0.0</span> <span class='unit'>mA</span></span></div></div></div>"
"<div class='col-block'><div class='col-title title-right'>&#9889; 充電モニタ (ST 1, 2 推測)</div>"
"<div class='sub-section'><div class='sub-title'>&#9889; Station 1 給電・推測</div>"
"<div class='card'><span class='label'>供給電圧</span><span class='value'><span id='v_0'>0.00</span> <span class='unit'>V</span></span></div>"
"<div class='card'><span class='label'>充電電流</span><span class='value'><span id='i_0'>0.0</span> <span class='unit'>mA</span></span></div>"
"<div class='card'><span class='label'>消費電力</span><span class='value'><span id='p_0'>0.0</span> <span class='unit'>mW</span></span></div>"
"<div class='sub-info' id='phase_0'>&#9898; 未接続 / 待機中</div></div>"
"<div class='sub-section' style='margin-bottom:0'><div class='sub-title'>&#9889; Station 2 給電・推測</div>"
"<div class='card'><span class='label'>供給電圧</span><span class='value'><span id='v_1'>0.00</span> <span class='unit'>V</span></span></div>"
"<div class='card'><span class='label'>充電電流</span><span class='value'><span id='i_1'>0.0</span> <span class='unit'>mA</span></span></div>"
"<div class='card'><span class='label'>消費電力</span><span class='value'><span id='p_1'>0.0</span> <span class='unit'>mW</span></span></div>"
"<div class='sub-info' id='phase_1'>&#9898; 未接続 / 待機中</div></div></div></div>"
"<script>"
"function updateStationBox(idx,st){"
"document.getElementById('v_'+idx).innerText=st.v.toFixed(2);"
"document.getElementById('i_'+idx).innerText=st.i.toFixed(1);"
"document.getElementById('p_'+idx).innerText=st.p.toFixed(1);"
"document.getElementById('phase_'+idx).innerHTML=st.bphase;"
"const box=document.getElementById('st_box_'+idx);const stName=(idx===0)?'ST1':'ST2';"
"if(st.st===1){box.innerHTML=stName+': &#9889; 充電中';box.className='status charging';}"
"else if(st.st===2){box.innerHTML=stName+': &#9989; 充電完了';box.className='status complete';}"
"else{box.innerHTML=stName+': &#9898; 待機中';box.className='status idle';}}"
"function updateUI(data){"
"document.getElementById('d1').innerText=data.d1;document.getElementById('d3').innerText=data.d3;"
"document.getElementById('d5').innerText=data.d5;document.getElementById('d7').innerText=data.d7;"
"document.getElementById('d9').innerText=data.d9;document.getElementById('d10').innerText=data.d10;"
"document.getElementById('d11').innerText=data.d11;document.getElementById('d12').innerText=data.d12;"
"document.getElementById('d17').innerText=data.d17;document.getElementById('d18').innerText=data.d18;"
"var sinVal=data.d13;var soutVal=data.d14;"
"if(sinVal==1)sinVal='SUB';else if(sinVal==2||sinVal==0)sinVal='MAIN';"
"if(soutVal==1)soutVal='SUB';else if(soutVal==2||soutVal==0)soutVal='MAIN';"
"document.getElementById('custom_status').innerText=sinVal+' / '+soutVal;"
"const lr=document.getElementById('lamp_r');const ly=document.getElementById('lamp_y');"
"const lg=document.getElementById('lamp_g');const st=document.getElementById('sig_label');"
"lr.classList.remove('on');ly.classList.remove('on');lg.classList.remove('on');"
"if(data.sig2===1){lr.classList.add('on');st.innerHTML='&#128308; 赤 (自動ストップ中)';st.style.color='#ff5252';}"
"else if(data.sig2===2){ly.classList.add('on');st.innerHTML='&#128993; 黄 (解除 / 制御任せ)';st.style.color='#ffd740';}"
"else if(data.sig2===3){lg.classList.add('on');st.innerHTML='&#128994; 青 (解除 / 制御任せ)';st.style.color='#69f0ae';}"
"else{st.innerHTML='&#9898; 信号なし (制御任せ)';st.style.color='#aaa';}"
"document.getElementById('tr_v_0').innerText=data.tr1_v.toFixed(2);document.getElementById('tr_i_0').innerText=data.tr1_i.toFixed(1);"
"document.getElementById('tr_v_1').innerText=data.tr2_v.toFixed(2);document.getElementById('tr_i_1').innerText=data.tr2_i.toFixed(1);"
"updateStationBox(0,data.st1);updateStationBox(1,data.st2);}"
"setInterval(()=>{fetch('/data').then(res=>res.json()).then(data=>updateUI(data)).catch(err=>console.error(err));},500);"
"</script></body></html>";

void estimateBatteryStatus(StationData &sd, float raw_current_mA, float power_mW) {
  if (sd.state == STATE_IDLE || raw_current_mA < CHARGE_START_THRESHOLD_MA) {
    sd.est_charge_phase = "&#9898; 未接続 / 待機中";
    return;
  }
  if (sd.state == STATE_COMPLETE) {
    sd.est_charge_phase = "&#9989; 満充電完了 (4.20V)";
    return;
  }
  if (raw_current_mA >= 900.0) {
    sd.est_charge_phase = "&#9889; 急速充電中 (CCモード)";
  } else {
    sd.est_charge_phase = "&#128267; 仕上げ充電中 (CVモード)";
  }
}

void handleRoot() { server.send(200, "text/html", HTML_CONTENT); }

void handleData() {
  String json = "{";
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
  json += "\"sig2\":" + String(train2Signal) + ",";
  json += "\"tr1_v\":" + String(lastKnownVoltage) + ",";
  json += "\"tr1_i\":" + String(lastKnownCurrent) + ",";
  json += "\"tr2_v\":" + String(lastKnownVoltage2) + ",";
  json += "\"tr2_i\":" + String(lastKnownCurrent2) + ",";
  json += "\"st1\":{\"v\":" + String(stData0.busVoltage) + ",\"i\":" + String(stData0.displaymA) + ",\"p\":" + String(stData0.powerMW) + ",\"bphase\":\"" + stData0.est_charge_phase + "\",\"st\":" + String(stData0.state) + "},";
  json += "\"st2\":{\"v\":" + String(stData1.busVoltage) + ",\"i\":" + String(stData1.displaymA) + ",\"p\":" + String(stData1.powerMW) + ",\"bphase\":\"" + stData1.est_charge_phase + "\",\"st\":" + String(stData1.state) + "}";
  json += "}";
  server.send(200, "application/json", json);
}

void sendCommandToTrain(uint8_t station_id, uint8_t cmd, float v, float i) {
  CombinedPayload sendPack;
  memset(&sendPack, 0, sizeof(sendPack));
  sendPack.header = 99;
  sendPack.data88 = cmd;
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
  WiFi.softAP(ap_ssid, ap_password, 1);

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

void processStation(int id, StationData &sd, Adafruit_INA219 &ina) {
  float raw_current_mA = ina.getCurrent_mA();
  sd.busVoltage = ina.getBusVoltage_V();

  if (raw_current_mA < DISPLAY_START_THRESHOLD_MA) {
    sd.displaymA = 0.0;
    sd.powerMW   = 0.0;
  } else {
    sd.displaymA = raw_current_mA;
    sd.powerMW   = sd.busVoltage * raw_current_mA;
  }

  switch (sd.state) {
    case STATE_IDLE:
      if (raw_current_mA >= CHARGE_START_THRESHOLD_MA) {
        sd.state = STATE_CHARGING;
        sd.completeTimer = 0;
        sendCommandToTrain(id, 1, sd.busVoltage, sd.displaymA);
      }
      break;

    case STATE_CHARGING:
      if (raw_current_mA < CHARGE_DONE_THRESHOLD_MA && raw_current_mA >= LEAVE_THRESHOLD_MA) {
        if (sd.completeTimer == 0) {
          sd.completeTimer = millis();
        } else if (millis() - sd.completeTimer >= DONE_CHECK_TIME_MS) {
          sd.state = STATE_COMPLETE;
          sendCommandToTrain(id, 2, sd.busVoltage, sd.displaymA);
        }
      } else {
        sd.completeTimer = 0;
      }

      if (raw_current_mA < LEAVE_THRESHOLD_MA) {
        sd.state = STATE_IDLE;
        sd.completeTimer = 0;
        sendCommandToTrain(id, 0, sd.busVoltage, sd.displaymA);
      }
      break;

    case STATE_COMPLETE:
      if (raw_current_mA < LEAVE_THRESHOLD_MA) {
        sd.state = STATE_IDLE;
        sd.completeTimer = 0;
        sendCommandToTrain(id, 0, sd.busVoltage, sd.displaymA);
      }
      break;
  }

  estimateBatteryStatus(sd, raw_current_mA, sd.powerMW);
}

void loop() {
  server.handleClient();
  processStation(0, stData0, ina219_1);
  processStation(1, stData1, ina219_2);
  delay(500);
}
