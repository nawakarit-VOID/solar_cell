// ================================================================
// ESP32 Energy Monitor
// - อ่านโซล่าเซล (ACS758-50A + voltage divider ผ่าน ADS1115)
// - อ่านแบต (ACS758-50A bidirectional + voltage divider ผ่าน ADS1115)
// - อ่านไฟบ้าน 220VAC (PZEM-004T ผ่าน UART2/Modbus)
// - ควบคุมรีเลย์ตัดโหลดตามเงื่อนไขแรงดันแบต
// - ส่งข้อมูลขึ้น MQTT ทุก MQTT_PUBLISH_INTERVAL_MS
// ================================================================

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <Adafruit_ADS1X15.h>
#include <PZEM004Tv30.h>
#include <Preferences.h>
#include <ArduinoJson.h>

#include "config.h"
#include "secrets.h" // คัดลอกจาก secrets.h.example แล้วใส่ค่าจริงก่อน build

// ---------------- Global objects ----------------
Adafruit_ADS1115 ads;
PZEM004Tv30 pzem(Serial2, PIN_PZEM_RX, PIN_PZEM_TX);
WiFiClient wifiClient;
PubSubClient mqttClient(wifiClient);
Preferences prefs;

// ---------------- Calibration state (โหลดจาก NVS ตอนบูต) ----------------
float solarCurrentZeroV = 2.5; // ค่า default กันไว้ก่อน calibrate จริง
float battCurrentZeroV = 2.5;

// ---------------- Averaging buffers ----------------
float sumSolarV = 0, sumSolarI = 0, sumBattV = 0, sumBattI = 0;
int sampleCount = 0;

// ---------------- Latest readings ----------------
struct Readings
{
    float solarV = 0, solarI = 0, solarP = 0;
    float battV = 0, battI = 0, battP = 0; // battI: + = charging, - = discharging
    float homeV = 0, homeI = 0, homeP = 0, homeEnergyKwh = 0, homeFreq = 0, homePf = 0;
    bool relayLoadOn = true;
} latest;

unsigned long lastSampleMs = 0;
unsigned long lastPzemReadMs = 0;
unsigned long lastPublishMs = 0;

// ================================================================
// Zero-current calibration
// เรียกตอนบูต ถ้ากดปุ่ม BOOT ค้างไว้ -> วัดค่า zero-offset จริงของ ACS758 ทั้งสองตัว
// (ต้องแน่ใจว่าตอน calibrate ไม่มีกระแสไหลผ่านเซนเซอร์จริง)
// ================================================================
void calibrateCurrentZero()
{
    Serial.println("[CAL] เริ่ม zero-current calibration... (ต้องไม่มีกระแสไหลผ่านตอนนี้)");
    float sumS = 0, sumB = 0;
    const int N = 50;
    for (int i = 0; i < N; i++)
    {
        int16_t rawS = ads.readADC_SingleEnded(ADS_CH_SOLAR_I);
        int16_t rawB = ads.readADC_SingleEnded(ADS_CH_BATT_I);
        sumS += ads.computeVolts(rawS);
        sumB += ads.computeVolts(rawB);
        delay(20);
    }
    solarCurrentZeroV = sumS / N;
    battCurrentZeroV = sumB / N;

    prefs.putFloat("solarZeroV", solarCurrentZeroV);
    prefs.putFloat("battZeroV", battCurrentZeroV);

    Serial.printf("[CAL] solarCurrentZeroV=%.4f  battCurrentZeroV=%.4f (บันทึกลง NVS แล้ว)\n",
                  solarCurrentZeroV, battCurrentZeroV);
}

// ================================================================
// อ่านค่า ADS1115 ทั้ง 4 channel หนึ่งรอบ แล้วสะสมไว้เฉลี่ย
// ================================================================
void sampleAnalogInputs()
{
    int16_t rawSolarV = ads.readADC_SingleEnded(ADS_CH_SOLAR_V);
    int16_t rawSolarI = ads.readADC_SingleEnded(ADS_CH_SOLAR_I);
    int16_t rawBattV = ads.readADC_SingleEnded(ADS_CH_BATT_V);
    int16_t rawBattI = ads.readADC_SingleEnded(ADS_CH_BATT_I);

    float vSolarV = ads.computeVolts(rawSolarV);
    float vSolarI = ads.computeVolts(rawSolarI);
    float vBattV = ads.computeVolts(rawBattV);
    float vBattI = ads.computeVolts(rawBattI);

    // แปลงกลับเป็นค่าจริงที่จุดวัด (ก่อน divider / ก่อนแปลงเป็นกระแส)
    float solarV = vSolarV / SOLAR_V_DIVIDER_RATIO;
    float battV = vBattV / BATT_V_DIVIDER_RATIO;
    float solarI = (vSolarI - solarCurrentZeroV) / ACS758_SOLAR_SENSITIVITY_V_PER_A;
    float battI = (vBattI - battCurrentZeroV) / ACS758_BATT_SENSITIVITY_V_PER_A;

    sumSolarV += solarV;
    sumSolarI += solarI;
    sumBattV += battV;
    sumBattI += battI;
    sampleCount++;
}

// ================================================================
// สรุปค่าเฉลี่ยจาก buffer -> latest readings แล้วเคลียร์ buffer
// ================================================================
void finalizeAverage()
{
    if (sampleCount == 0)
        return;
    latest.solarV = sumSolarV / sampleCount;
    latest.solarI = sumSolarI / sampleCount;
    latest.battV = sumBattV / sampleCount;
    latest.battI = sumBattI / sampleCount;

    // กระแสโซล่าไหลทางเดียว ไม่ควรติดลบ (ตัด noise เล็กน้อยรอบจุด 0)
    if (latest.solarI < 0.05)
        latest.solarI = 0;

    latest.solarP = latest.solarV * latest.solarI;
    latest.battP = latest.battV * latest.battI; // + ชาร์จ, - จ่ายออก

    sumSolarV = sumSolarI = sumBattV = sumBattI = 0;
    sampleCount = 0;
}

// ================================================================
// อ่านค่าจาก PZEM-004T (ไฟบ้าน)
// ================================================================
void readPzem()
{
    float v = pzem.voltage();
    float i = pzem.current();
    float p = pzem.power();
    float e = pzem.energy();
    float f = pzem.frequency();
    float pf = pzem.pf();

    // ไลบรารีคืนค่า NaN ถ้าอ่านไม่ได้ (สายหลุด/ยังไม่มีไฟ) -> กันไว้ไม่ให้ค่าพัง
    if (!isnan(v))
        latest.homeV = v;
    if (!isnan(i))
        latest.homeI = i;
    if (!isnan(p))
        latest.homeP = p;
    if (!isnan(e))
        latest.homeEnergyKwh = e;
    if (!isnan(f))
        latest.homeFreq = f;
    if (!isnan(pf))
        latest.homePf = pf;
}

// ================================================================
// Logic ควบคุมรีเลย์ตัดโหลด (มี hysteresis กันรีเลย์กระพริบใกล้จุดตัด)
// ================================================================
void evaluateRelayLogic()
{
    if (latest.relayLoadOn && latest.battV < BATT_LOW_CUTOFF_VOLTAGE)
    {
        latest.relayLoadOn = false;
        digitalWrite(PIN_RELAY_LOAD_CUTOFF, !RELAY_ACTIVE_LEVEL);
        Serial.println("[RELAY] แบตต่ำ -> ตัดโหลด");
    }
    else if (!latest.relayLoadOn && latest.battV > BATT_RECOVER_VOLTAGE)
    {
        latest.relayLoadOn = true;
        digitalWrite(PIN_RELAY_LOAD_CUTOFF, RELAY_ACTIVE_LEVEL);
        Serial.println("[RELAY] แบตฟื้นแล้ว -> ต่อโหลดกลับ");
    }
}

// ================================================================
// MQTT: publish telemetry เป็น JSON
// ================================================================
void publishTelemetry()
{
    JsonDocument doc;
    doc["ts"] = millis();

    JsonObject solar = doc["solar"].to<JsonObject>();
    solar["v"] = latest.solarV;
    solar["i"] = latest.solarI;
    solar["p"] = latest.solarP;

    JsonObject batt = doc["battery"].to<JsonObject>();
    batt["v"] = latest.battV;
    batt["i"] = latest.battI;
    batt["p"] = latest.battP;

    JsonObject home = doc["home"].to<JsonObject>();
    home["v"] = latest.homeV;
    home["i"] = latest.homeI;
    home["p"] = latest.homeP;
    home["energy_kwh"] = latest.homeEnergyKwh;
    home["freq"] = latest.homeFreq;
    home["pf"] = latest.homePf;

    doc["relay_load_on"] = latest.relayLoadOn;

    char payload[512];
    size_t len = serializeJson(doc, payload);
    mqttClient.publish(MQTT_TOPIC_TELEMETRY, payload, len);
}

// ================================================================
// MQTT: รับคำสั่งจาก backend (เช่น force เปิด/ปิดโหลดจากเว็บแอป)
// ================================================================
void mqttCallback(char *topic, byte *payload, unsigned int length)
{
    String msg;
    for (unsigned int i = 0; i < length; i++)
        msg += (char)payload[i];
    Serial.printf("[MQTT] cmd: %s\n", msg.c_str());

    if (msg == "relay_on")
    {
        latest.relayLoadOn = true;
        digitalWrite(PIN_RELAY_LOAD_CUTOFF, RELAY_ACTIVE_LEVEL);
    }
    else if (msg == "relay_off")
    {
        latest.relayLoadOn = false;
        digitalWrite(PIN_RELAY_LOAD_CUTOFF, !RELAY_ACTIVE_LEVEL);
    }
    // เพิ่มคำสั่งอื่นๆ ตามต้องการ เช่น ปรับ threshold จาก backend ได้ภายหลัง
}

void mqttReconnect()
{
    while (!mqttClient.connected())
    {
        Serial.print("[MQTT] กำลังเชื่อมต่อ broker...");
        bool ok;
        if (strlen(MQTT_USERNAME) > 0)
        {
            ok = mqttClient.connect(MQTT_CLIENT_ID, MQTT_USERNAME, MQTT_PASSWORD);
        }
        else
        {
            ok = mqttClient.connect(MQTT_CLIENT_ID);
        }
        if (ok)
        {
            Serial.println("สำเร็จ");
            mqttClient.subscribe(MQTT_TOPIC_CMD);
        }
        else
        {
            Serial.printf("ล้มเหลว rc=%d, ลองใหม่ใน 3 วิ\n", mqttClient.state());
            delay(3000);
        }
    }
}

// ================================================================
// SETUP
// ================================================================
void setup()
{
    Serial.begin(115200);
    delay(500);

    pinMode(PIN_RELAY_LOAD_CUTOFF, OUTPUT);
    digitalWrite(PIN_RELAY_LOAD_CUTOFF, RELAY_ACTIVE_LEVEL); // เริ่มต้นต่อโหลดปกติ
    pinMode(PIN_STATUS_LED, OUTPUT);
    pinMode(PIN_CAL_BUTTON, INPUT_PULLUP);

    // ---------- WiFi (WiFiManager: ถ้าไม่เคยตั้งค่า จะเปิด AP ชื่อ ESP32-EnergyMonitor ให้ตั้งผ่านมือถือ) ----------
    WiFiManager wm;
    wm.setConfigPortalTimeout(180);
    if (!wm.autoConnect("ESP32-EnergyMonitor"))
    {
        Serial.println("[WiFi] เชื่อมต่อไม่สำเร็จ รีสตาร์ทใหม่");
        ESP.restart();
    }
    Serial.printf("[WiFi] เชื่อมต่อแล้ว IP=%s\n", WiFi.localIP().toString().c_str());

    // ---------- I2C / ADS1115 ----------
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
    if (!ads.begin())
    {
        Serial.println("[ADS1115] ไม่พบอุปกรณ์ ตรวจสอบสายต่อ I2C");
    }
    ads.setGain(GAIN_TWOTHIRDS); // ±6.144V full scale ครอบคลุมค่าที่ผ่าน divider แล้ว

    // ---------- โหลดค่า calibration จาก NVS ----------
    prefs.begin("energymon", false);
    solarCurrentZeroV = prefs.getFloat("solarZeroV", 2.5);
    battCurrentZeroV = prefs.getFloat("battZeroV", 2.5);

    // กดปุ่ม BOOT ค้างตอนเปิดเครื่อง = ทำ zero-calibration ใหม่
    if (digitalRead(PIN_CAL_BUTTON) == LOW)
    {
        calibrateCurrentZero();
    }

    // ---------- MQTT ----------
    mqttClient.setServer(MQTT_BROKER_HOST, MQTT_BROKER_PORT);
    mqttClient.setCallback(mqttCallback);

    Serial.println("[SETUP] เริ่มทำงานปกติ");
}

// ================================================================
// LOOP
// ================================================================
void loop()
{
    if (!mqttClient.connected())
    {
        mqttReconnect();
    }
    mqttClient.loop();

    unsigned long now = millis();

    // อ่านค่า analog ทุก SAMPLE_INTERVAL_MS
    if (now - lastSampleMs >= SAMPLE_INTERVAL_MS)
    {
        lastSampleMs = now;
        sampleAnalogInputs();
        if (sampleCount >= SAMPLES_PER_AVERAGE)
        {
            finalizeAverage();
            evaluateRelayLogic();
        }
    }

    // อ่าน PZEM ทุก PZEM_READ_INTERVAL_MS (ไม่ต้องเร็วเท่าฝั่ง DC)
    if (now - lastPzemReadMs >= PZEM_READ_INTERVAL_MS)
    {
        lastPzemReadMs = now;
        readPzem();
    }

    // ส่งข้อมูลขึ้น MQTT ทุก MQTT_PUBLISH_INTERVAL_MS
    if (now - lastPublishMs >= MQTT_PUBLISH_INTERVAL_MS)
    {
        lastPublishMs = now;
        publishTelemetry();
        digitalWrite(PIN_STATUS_LED, !digitalRead(PIN_STATUS_LED)); // กะพริบบอกว่ายังทำงาน
    }
}