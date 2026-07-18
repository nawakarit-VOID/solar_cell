#pragma once
// คัดลอกไฟล์นี้เป็น secrets.h แล้วใส่ค่าจริง (secrets.h ควรอยู่ใน .gitignore)

// MQTT broker (รันบน Go backend/Raspberry Pi ที่บ้าน)
#define MQTT_BROKER_HOST   "192.168.1.100"
#define MQTT_BROKER_PORT   1883
#define MQTT_CLIENT_ID     "esp32_energy_monitor"
#define MQTT_USERNAME      ""     // ใส่ถ้า broker ตั้ง auth
#define MQTT_PASSWORD      ""
