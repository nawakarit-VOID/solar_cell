#pragma once

// ================================================================
// PIN ASSIGNMENT (ESP32 DevKit V1)
// ================================================================
// I2C bus -> ADS1115 (default ESP32 I2C pins)
#define PIN_I2C_SDA        21
#define PIN_I2C_SCL         22

// UART2 -> PZEM-004T (Modbus RTU)
#define PIN_PZEM_RX         16   // ESP32 RX2  <- PZEM TX
#define PIN_PZEM_TX         17   // ESP32 TX2  -> PZEM RX

// Relay / SSR control (active LOW module ให้ปรับ RELAY_ACTIVE_LEVEL ถ้าโมดูล active HIGH)
#define PIN_RELAY_LOAD_CUTOFF   25
#define RELAY_ACTIVE_LEVEL      LOW

// Status LED + ปุ่มสำหรับ zero-calibration กระแส (กดค้างตอนบูตเพื่อ calibrate)
#define PIN_STATUS_LED      2
#define PIN_CAL_BUTTON      0    // ใช้ปุ่ม BOOT บนบอร์ด

// ================================================================
// ADS1115 CHANNEL MAP
// ================================================================
#define ADS_CH_SOLAR_V      0
#define ADS_CH_SOLAR_I      1
#define ADS_CH_BATT_V       2
#define ADS_CH_BATT_I       3

// ================================================================
// VOLTAGE DIVIDER CALIBRATION
// ปรับตามค่าตัวต้านทานจริงที่ใช้ต่อวงจร
// ratio = R2 / (R1 + R2)   (R1 = ตัวบนต่อกับสายไฟแรงสูง, R2 = ตัวล่างต่อ GND)
// ================================================================
// โซล่า: ออกแบบรองรับถึง ~60V (กัน Voc พุ่งตอนไม่มีโหลด) เช่น R1=100k, R2=10k
#define SOLAR_V_DIVIDER_RATIO   (10000.0 / (100000.0 + 10000.0))   // = 0.0909

// แบต: รองรับถึง ~32V (ระบบ 24V ชาร์จเต็มไม่เกิน 29V) เช่น R1=47k, R2=10k
#define BATT_V_DIVIDER_RATIO    (10000.0 / (47000.0 + 10000.0))    // = 0.1754

// ================================================================
// ACS758-50A CURRENT SENSOR CALIBRATION
// *** ต้องตรวจสอบตัวเลขจริงจาก datasheet ของรุ่นที่ซื้อมา (U = unidirectional, B = bidirectional)
// ค่า sensitivity (mV/A) แตกต่างกันระหว่างรุ่น unidirectional / bidirectional แม้กระแสสูงสุดเท่ากัน
// ค่า zero-offset จะถูก calibrate อัตโนมัติตอนบูต (ดูฟังก์ชัน calibrateCurrentZero)
// ใส่ค่าประมาณจาก datasheet ไว้ก่อนเป็นค่าเริ่มต้น แล้วปรับตามจริงหลังทดสอบ
// ================================================================
#define ACS758_SOLAR_SENSITIVITY_V_PER_A   0.060   // unidirectional 50A ~60mV/A (ตรวจสอบจาก datasheet จริง)
#define ACS758_BATT_SENSITIVITY_V_PER_A    0.040   // bidirectional 50A ~40mV/A (ตรวจสอบจาก datasheet จริง)

// ================================================================
// SAMPLING / REPORTING INTERVAL
// ================================================================
#define SAMPLE_INTERVAL_MS         200     // อ่านค่าดิบทุก 200ms
#define SAMPLES_PER_AVERAGE        10      // เฉลี่ย 10 ค่า ก่อนได้ 1 reading (~2 วิ/reading) กันค่ากระโดดจาก inverter
#define MQTT_PUBLISH_INTERVAL_MS   5000    // ส่งข้อมูลขึ้น MQTT ทุก 5 วิ
#define PZEM_READ_INTERVAL_MS      2000    // PZEM อ่านช้ากว่าได้ ไม่ต้องเร็วเท่า DC

// ================================================================
// RELAY LOGIC THRESHOLDS (ตัวอย่าง เงื่อนไขเปิด/ปิดเบื้องต้น - ปรับตามการใช้งานจริง)
// ================================================================
#define BATT_LOW_CUTOFF_VOLTAGE     23.0    // ถ้าแรงดันแบตต่ำกว่านี้ -> ตัดโหลด
#define BATT_RECOVER_VOLTAGE        25.0    // ต่อโหลดกลับเมื่อแรงดันฟื้นเกินนี้ (hysteresis กันรีเลย์กระพริบ)

// ================================================================
// MQTT TOPICS
// ================================================================
#define MQTT_TOPIC_TELEMETRY    "energy/esp32_main/telemetry"
#define MQTT_TOPIC_RELAY_STATE  "energy/esp32_main/relay_state"
#define MQTT_TOPIC_CMD          "energy/esp32_main/cmd"       // backend ส่งคำสั่งมาที่นี่ (เช่น force relay)
