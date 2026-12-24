#include <Arduino.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <DHT.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

// ================= PIN MAPPING =================
#define PIN_MQ_AO     34   // ADC1 (lewat voltage divider ke 3.3V max; bisa diganti 35)
#define PIN_DHT       4    // OUT DHT22
#define PIN_FAN_ENA   25   // PWM ke ENA L298N
#define PIN_FAN_IN1   26   // IN1 L298N
#define PIN_FAN_IN2   27   // IN2 L298N
#define PIN_BUZZER    33   // Kaki panjang (+) buzzer

#define DHT_TYPE      DHT22

// ================= BUZZER CONFIG =================
const bool BUZZER_ACTIVE   = true;
const int  BUZZER_FREQ_HZ  = 2200;

// ================= PWM CONFIG =================
const int PWM_FREQ       = 25000; // 25 kHz untuk kipas
const int PWM_RESOLUTION = 8;     // 0 - 255

// ================= TIMING (ms) =================
const TickType_t SENSOR_PERIOD_MS  = 2000;
const TickType_t DISPLAY_PERIOD_MS = 250;
const TickType_t ACTUATOR_PERIOD_MS= 50;
const unsigned long BEEP_ON_MS     = 150;
const unsigned long BEEP_OFF_MS    = 350;

// ================= OBJEK HARDWARE =================
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);
// U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);
DHT dht(PIN_DHT, DHT_TYPE);

// ================= SHARED STATE & SYNC =================
struct SystemState {
  bool  manualMode    = false;
  int   fanPercent    = 0;
  float tempThreshold = 35.0f;
  int   gasThreshold  = 2200;
  float currentTemp   = NAN;
  float currentHum    = NAN;
  int   currentGasRaw = 0;
};

struct CommandMsg {
  char text[32];
};

SystemState state;
portMUX_TYPE stateMux = portMUX_INITIALIZER_UNLOCKED;
QueueHandle_t cmdQueue = nullptr;

// ================= HELPER HARDWARE =================
void setBuzzerOutput(bool on) {
  if (BUZZER_ACTIVE) {
    digitalWrite(PIN_BUZZER, on ? HIGH : LOW);
  } else {
    ledcWriteTone(PIN_BUZZER, on ? BUZZER_FREQ_HZ : 0);
  }
}

void applyFanOutput(int percent) {
  percent = constrain(percent, 0, 100);
  if (percent == 0) {
    digitalWrite(PIN_FAN_IN1, LOW);
    digitalWrite(PIN_FAN_IN2, LOW);
    ledcWrite(PIN_FAN_ENA, 0);
  } else {
    digitalWrite(PIN_FAN_IN1, HIGH);
    digitalWrite(PIN_FAN_IN2, LOW);
    int duty = map(percent, 0, 100, 0, 255);
    ledcWrite(PIN_FAN_ENA, duty);
  }
}

int calcAutoFanPercent(float tempC, int gasRaw, float tempTh, int gasTh) {
  bool tempTrig = (!isnan(tempC) && tempC >= tempTh);
  bool gasTrig  = (gasRaw >= gasTh);

  if (!tempTrig && !gasTrig) return 0;

  int pTemp = 0;
  int pGas  = 0;

  if (tempTrig) {
    float ratio = constrain((tempC - tempTh) / 10.0f, 0.0f, 1.0f);
    pTemp = 40 + (int)(ratio * 60.0f);
  }

  if (gasTrig) {
    float span = (float)max(1, 3600 - gasTh);
    float ratio = constrain((float)(gasRaw - gasTh) / span, 0.0f, 1.0f);
    pGas = 50 + (int)(ratio * 50.0f);
  }

  return max(pTemp, pGas);
}

void processCommand(const char* rawCmd) {
  String cmd(rawCmd);
  cmd.trim();
  cmd.toUpperCase();
  if (cmd.length() == 0) return;

  if (cmd == "AUTO") {
    portENTER_CRITICAL(&stateMux);
    state.manualMode = false;
    portEXIT_CRITICAL(&stateMux);
    Serial.println("[OK] Mode AUTO aktif.");
    return;
  }

  if (cmd.startsWith("T:")) {
    float val = cmd.substring(2).toFloat();
    if (val > 0 && val < 120) {
      portENTER_CRITICAL(&stateMux);
      state.tempThreshold = val;
      portEXIT_CRITICAL(&stateMux);
      Serial.printf("[OK] Threshold suhu = %.1f C\n", val);
    }
    return;
  }

  if (cmd.startsWith("G:")) {
    int val = cmd.substring(2).toInt();
    if (val >= 0 && val <= 4095) {
      portENTER_CRITICAL(&stateMux);
      state.gasThreshold = val;
      portEXIT_CRITICAL(&stateMux);
      Serial.printf("[OK] Threshold gas = %d\n", val);
    }
    return;
  }

  cmd.replace("%", "");
  bool isNumber = true;
  for (unsigned int i = 0; i < cmd.length(); i++) {
    if (!isDigit(cmd[i])) {
      isNumber = false;
      break;
    }
  }

  if (isNumber) {
    int val = cmd.toInt();
    if (val >= 0 && val <= 100) {
      portENTER_CRITICAL(&stateMux);
      state.manualMode = true;
      state.fanPercent = val;
      portEXIT_CRITICAL(&stateMux);
      Serial.printf("[OK] Mode MANUAL -> Fan %d%%\n", val);
    } else {
      Serial.println("[ERR] Persen harus 0 - 100.");
    }
  } else {
    Serial.println("[INFO] Perintah: 0..100 (manual), AUTO, T:35.0, G:1800");
  }
}

// ================= FREERTOS TASKS =================
void TaskSensor(void* pvParameters) {
  (void)pvParameters;
  TickType_t lastWake = xTaskGetTickCount();

  for (;;) {
    int gasRaw = analogRead(PIN_MQ_AO);
    float t = dht.readTemperature();
    float h = dht.readHumidity();

    SystemState snapshot;
    portENTER_CRITICAL(&stateMux);
    state.currentGasRaw = gasRaw;
    if (!isnan(t)) state.currentTemp = t;
    if (!isnan(h)) state.currentHum  = h;

    if (!state.manualMode) {
      state.fanPercent = calcAutoFanPercent(
        state.currentTemp, state.currentGasRaw,
        state.tempThreshold, state.gasThreshold
      );
    }
    snapshot = state;
    portEXIT_CRITICAL(&stateMux);

    Serial.printf("Mode:%s | T:%.1fC | H:%.0f%% | Gas:%d | Fan:%d%%\n",
                  snapshot.manualMode ? "MAN" : "AUTO",
                  snapshot.currentTemp, snapshot.currentHum,
                  snapshot.currentGasRaw, snapshot.fanPercent);

    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(SENSOR_PERIOD_MS));
  }
}

void TaskActuator(void* pvParameters) {
  (void)pvParameters;
  TickType_t lastWake = xTaskGetTickCount();
  unsigned long lastBeepMs = 0;
  bool beepState = false;

  for (;;) {
    int fanPct;
    portENTER_CRITICAL(&stateMux);
    fanPct = state.fanPercent;
    portEXIT_CRITICAL(&stateMux);

    applyFanOutput(fanPct);

    unsigned long now = millis();
    if (fanPct < 50) {
      beepState = false;
      setBuzzerOutput(false);
    } else if (fanPct > 75) {
      beepState = true;
      setBuzzerOutput(true);
    } else {
      unsigned long interval = beepState ? BEEP_ON_MS : BEEP_OFF_MS;
      if (now - lastBeepMs >= interval) {
        lastBeepMs = now;
        beepState = !beepState;
        setBuzzerOutput(beepState);
      }
    }

    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(ACTUATOR_PERIOD_MS));
  }
}

void TaskDisplay(void* pvParameters) {
  (void)pvParameters;
  TickType_t lastWake = xTaskGetTickCount();

  for (;;) {
    SystemState s;
    portENTER_CRITICAL(&stateMux);
    s = state;
    portEXIT_CRITICAL(&stateMux);

    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tf);

    const int x0 = 4;

    u8g2.setCursor(x0, 12);
    u8g2.printf("M:%s F:%3d%%", s.manualMode ? "MAN" : "AUT", s.fanPercent);

    u8g2.setCursor(x0, 26);
    if (isnan(s.currentTemp) || isnan(s.currentHum)) {
      u8g2.print("DHT: ERR");
    } else {
      u8g2.printf("T:%.1f H:%.0f%%", s.currentTemp, s.currentHum);
    }

    u8g2.setCursor(x0, 40);
    u8g2.printf("GAS:%4d/%4d", s.currentGasRaw, s.gasThreshold);

    const char* alm = (s.fanPercent > 75) ? "ON!" : (s.fanPercent >= 50) ? "BEEP" : "OFF";
    u8g2.setCursor(x0, 54);
    u8g2.printf("TH:%.1f %s", s.tempThreshold, alm);

    const int barMaxW = 114;
    int barW = map(constrain(s.fanPercent, 0, 100), 0, 100, 0, barMaxW);
    if (barW > 0) {
      u8g2.drawBox(x0, 58, barW, 5);
    }

    u8g2.sendBuffer();
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(DISPLAY_PERIOD_MS));
  }
}

void TaskSerial(void* pvParameters) {
  (void)pvParameters;
  CommandMsg msg;
  char buf[32];
  size_t idx = 0;

  for (;;) {
    while (Serial.available() > 0) {
      char c = (char)Serial.read();
      if (c == '\n' || c == '\r') {
        if (idx > 0) {
          buf[idx] = '\0';
          strlcpy(msg.text, buf, sizeof(msg.text));
          xQueueSend(cmdQueue, &msg, 0);
          idx = 0;
        }
      } else if (idx < sizeof(buf) - 1) {
        buf[idx++] = c;
      }
    }

    while (xQueueReceive(cmdQueue, &msg, 0) == pdTRUE) {
      processCommand(msg.text);
    }

    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);

  pinMode(PIN_FAN_IN1, OUTPUT);
  pinMode(PIN_FAN_IN2, OUTPUT);
  pinMode(PIN_MQ_AO, INPUT);

  if (BUZZER_ACTIVE) {
    pinMode(PIN_BUZZER, OUTPUT);
    digitalWrite(PIN_BUZZER, LOW);
  } else {
    ledcAttach(PIN_BUZZER, BUZZER_FREQ_HZ, 8);
    ledcWriteTone(PIN_BUZZER, 0);
  }

  analogReadResolution(12);
  analogSetPinAttenuation(PIN_MQ_AO, ADC_11db);

  ledcAttach(PIN_FAN_ENA, PWM_FREQ, PWM_RESOLUTION);
  applyFanOutput(0);

  Wire.begin(21, 22);
  u8g2.begin();
  u8g2.clearDisplay();
  u8g2.setContrast(180);
  dht.begin();

  cmdQueue = xQueueCreate(8, sizeof(CommandMsg));

  // Pin task ke core agar I/O & kontrol lebih stabil
  xTaskCreatePinnedToCore(TaskSensor,   "TaskSensor",   4096, nullptr, 2, nullptr, 1);
  xTaskCreatePinnedToCore(TaskActuator, "TaskActuator", 3072, nullptr, 3, nullptr, 1);
  xTaskCreatePinnedToCore(TaskDisplay,  "TaskDisplay",  4096, nullptr, 1, nullptr, 0);
  xTaskCreatePinnedToCore(TaskSerial,   "TaskSerial",   4096, nullptr, 2, nullptr, 0);

  Serial.println("FreeRTOS siap. Kirim 0..100 (manual), AUTO, T:35.0, atau G:1800");
}

void loop() {
  vTaskDelay(pdMS_TO_TICKS(1000));
}
