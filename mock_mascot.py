/*
  ระบบเฝ้าระวังผู้สวมมาสคอต - ESP32 (Arduino core 3.x + FreeRTOS)

  สถาปัตยกรรม (Interrupt-driven เหมือนต้นฉบับ Python):

    [Hardware Timer 1 Hz] --interrupt--> onTimer() ISR  (สั้นมาก: แค่ส่ง tick เข้าคิว)
                                              |
                                           tickQ
                                              |
    sensorTask: หลับรอ tick -> อ่านเซ็นเซอร์ (I2C/DHT ทำใน ISR ไม่ได้) -> ใส่ dataQ
                                              |
                                           dataQ
                                              |
    alertTask : ประเมินระดับ / sustain / cooldown / ส่งอีเมล (ใช้เวลาหลายวินาที เลยแยก task)

    pulseTask : อ่าน MAX30102 ต่อเนื่อง~100 Hz เพื่อตรวจจับจังหวะชีพจร (ต้องการ sampling เร็ว)

  ฮาร์ดแวร์ที่สมมติ (เปลี่ยนได้):
    - MAX30205  (I2C 0x48)  อุณหภูมิร่างกาย
    - MAX30102  (I2C 0x57)  ชีพจร
    - DHT22     (GPIO 4)    อุณหภูมิ/ความชื้นในชุด
    - สัญญาณสถานะแอร์       (GPIO 5) ต่อกับ output ของวงจรแอร์ / ตัวตรวจกระแสพัดลม
    - I2C: SDA = GPIO 21, SCL = GPIO 22

  ไลบรารีที่ต้องติดตั้ง (Library Manager):
    - "ESP Mail Client" โดย Mobizt
    - "SparkFun MAX3010x Pulse and Proximity Sensor Library"
    - "DHT sensor library" + "Adafruit Unified Sensor" โดย Adafruit
  บอร์ด: esp32 by Espressif เวอร์ชัน 3.x ขึ้นไป
*/

#include <Arduino.h>
#include <WiFi.h>
#include <Wire.h>
#include <ESP_Mail_Client.h>
#include <MAX30105.h>
#include <heartRate.h>
#include <DHT.h>

// ===================== ตั้งค่าที่ต้องแก้ =====================
#define WIFI_SSID   "YOUR_WIFI"
#define WIFI_PASS   "YOUR_WIFI_PASSWORD"

#define SMTP_USER   "your@gmail.com"
#define SMTP_PASS   "app-password-16-digits"   // Gmail ต้องใช้ App Password
#define MAIL_TO     "staff@example.com"

// ===================== ค่าที่ปรับได้ =====================
static const int   AGE          = 25;
static const int   HR_MAX       = 220 - AGE;
static const int   SUSTAIN_SEC  = 10;     // ต้องเกินเกณฑ์ต่อเนื่องกี่วินาทีถึงส่ง
static const int   COOLDOWN_SEC = 180;    // ส่งซ้ำได้ทุกกี่วินาที

// ขา
#define PIN_DHT     4
#define PIN_AC      5
#define AC_ON_LEVEL HIGH                  // ระดับสัญญาณเมื่อแอร์ทำงาน
#define PIN_SDA     21
#define PIN_SCL     22

#define MAX30205_ADDR 0x48

// ===================== โครงสร้างข้อมูล =====================
enum Level : uint8_t { LV_NORMAL = 0, LV_WARN = 1, LV_DANGER = 2 };

struct Reading {
  uint32_t t;        // วินาทีนับจากเปิดเครื่อง
  float    body_t;
  int      bpm;
  float    suit_t;
  int      hum;
  bool     ac_on;
  bool     valid;    // false ถ้าเซ็นเซอร์ตัวใดอ่านไม่ได้
};

static const char* levelName(Level l) {
  switch (l) {
    case LV_DANGER: return "อันตราย";
    case LV_WARN:   return "เตือน";
    default:        return "ปกติ";
  }
}

// ===================== ตัวแปรระดับระบบ =====================
static QueueHandle_t tickQ;               // ISR -> sensorTask
static QueueHandle_t dataQ;               // sensorTask -> alertTask
static hw_timer_t*   sampleTimer = nullptr;
static volatile uint32_t isrCount = 0;

static MAX30105 particle;
static DHT dht(PIN_DHT, DHT22);
static SMTPSession smtp;

static volatile int   latestBpm = 0;      // เขียนโดย pulseTask อ่านโดย sensorTask
static volatile bool  fingerOn  = false;

// ===================== ISR =====================
// ต้องสั้นและเร็ว: ห้าม Serial.print / I2C / WiFi / ส่งอีเมล
void IRAM_ATTR onTimer() {
  isrCount++;
  uint8_t tick = 1;
  BaseType_t woken = pdFALSE;
  xQueueSendFromISR(tickQ, &tick, &woken);
  if (woken) portYIELD_FROM_ISR();
}

// ===================== อ่านเซ็นเซอร์ =====================
static float readMax30205() {
  Wire.beginTransmission(MAX30205_ADDR);
  Wire.write(0x00);                       // temperature register
  if (Wire.endTransmission(false) != 0) return NAN;
  if (Wire.requestFrom((uint8_t)MAX30205_ADDR, (uint8_t)2) != 2) return NAN;
  int16_t raw = (Wire.read() << 8) | Wire.read();
  return raw * 0.00390625f;               // 1 LSB = 0.00390625 C
}

// อ่านชีพจรต่อเนื่อง ~100 Hz แล้วเฉลี่ย 4 จังหวะล่าสุด
void pulseTask(void*) {
  const int N = 4;
  float rates[N] = {0};
  int idx = 0, filled = 0;
  uint32_t lastBeat = 0;

  for (;;) {
    long ir = particle.getIR();
    fingerOn = ir > 50000;                // ไม่มีนิ้ว/ผิวสัมผัส = ค่า IR ต่ำ

    if (fingerOn && checkForBeat(ir)) {
      uint32_t now = millis();
      uint32_t delta = now - lastBeat;
      lastBeat = now;
      if (delta > 0) {
        float bpm = 60000.0f / delta;
        if (bpm > 30 && bpm < 250) {
          rates[idx++ % N] = bpm;
          if (filled < N) filled++;
          float sum = 0;
          for (int i = 0; i < filled; i++) sum += rates[i];
          latestBpm = (int)(sum / filled);
        }
      }
    }
    if (!fingerOn) { filled = 0; latestBpm = 0; }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// รอ tick จาก ISR (หลับแบบ blocking ไม่ใช่ busy polling) แล้วอ่านค่าทั้งหมด
void sensorTask(void*) {
  uint32_t t = 0;
  uint8_t tick;
  for (;;) {
    xQueueReceive(tickQ, &tick, portMAX_DELAY);

    Reading r;
    r.t      = t++;
    r.body_t = readMax30205();
    r.bpm    = latestBpm;
    r.suit_t = dht.readTemperature();
    float h  = dht.readHumidity();
    r.hum    = isnan(h) ? -1 : (int)(h + 0.5f);
    r.ac_on  = (digitalRead(PIN_AC) == AC_ON_LEVEL);
    r.valid  = !isnan(r.body_t) && !isnan(r.suit_t) && r.hum >= 0 && fingerOn && r.bpm > 0;

    xQueueSend(dataQ, &r, 0);
  }
}

// ===================== ประเมินระดับความเสี่ยง =====================
static Level evaluate(const Reading& r, String& reasons) {
  Level level = LV_NORMAL;
  reasons = "";

  if (r.body_t >= 38.5f || r.bpm > 0.95f * HR_MAX) {
    level = LV_DANGER;
  } else if (r.body_t >= 37.5f || r.bpm > 0.85f * HR_MAX ||
             (r.suit_t >= 38.0f && r.hum >= 80)) {
    level = LV_WARN;
  }

  if (r.body_t >= 37.5f)
    reasons += "- อุณหภูมิร่างกายสูง (" + String(r.body_t, 1) + " C)\n";
  if (r.bpm > 0.85f * HR_MAX)
    reasons += "- ชีพจรสูง (" + String(r.bpm) + " bpm)\n";
  if (r.suit_t >= 38.0f && r.hum >= 80)
    reasons += "- ในชุดร้อนและชื้น (" + String(r.suit_t, 1) + " C / " + String(r.hum) + "%)\n";
  if (!r.ac_on && level != LV_NORMAL)
    reasons += "- ระบบแอร์ในชุดหยุดทำงาน\n";

  return level;
}

// ===================== ส่งอีเมล =====================
static bool ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  Serial.println("   WiFi หลุด กำลังต่อใหม่...");
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) delay(250);
  return WiFi.status() == WL_CONNECTED;
}

static bool sendMail(Level level, const String& reasons, const Reading& r) {
  if (!ensureWifi()) {
    Serial.println("   -> ส่งไม่ได้: ไม่มี WiFi");
    return false;
  }

  String subject = String("[") + levelName(level) + "] ผู้สวมมาสคอต" +
                   (level == LV_NORMAL ? " กลับมาปกติแล้ว" : " มีความเสี่ยง");

  String body;
  body += "เวลาตั้งแต่เปิดเครื่อง: " + String(r.t / 60) + ":" + (r.t % 60 < 10 ? "0" : "") + String(r.t % 60) + "\n";
  body += String("ระดับ: ") + levelName(level) + "\n\n";
  body += "อุณหภูมิร่างกาย: " + String(r.body_t, 1) + " C\n";
  body += "ชีพจร: " + String(r.bpm) + " bpm (สูงสุดโดยประมาณ " + String(HR_MAX) + ")\n";
  body += "อุณหภูมิในชุด: " + String(r.suit_t, 1) + " C\n";
  body += "ความชื้นในชุด: " + String(r.hum) + " %\n";
  body += String("แอร์: ") + (r.ac_on ? "ทำงาน" : "หยุดทำงาน") + "\n";
  if (reasons.length()) body += "\nสาเหตุ:\n" + reasons;
  if (level == LV_DANGER) body += "\nให้พาผู้สวมออกจากชุดและพักทันที\n";

  Session_Config config;
  config.server.host_name = "smtp.gmail.com";
  config.server.port      = 465;
  config.login.email      = SMTP_USER;
  config.login.password   = SMTP_PASS;
  config.login.user_domain = "";
  config.time.ntp_server  = "pool.ntp.org,time.nist.gov";
  config.time.gmt_offset  = 7;            // ไทย UTC+7
  config.time.day_light_offset = 0;

  SMTP_Message message;
  message.sender.name  = "Mascot Monitor";
  message.sender.email = SMTP_USER;
  message.subject      = subject;
  message.addRecipient("Staff", MAIL_TO);
  message.text.content = body.c_str();
  message.text.charSet = "utf-8";
  message.text.transfer_encoding = Content_Transfer_Encoding::enc_base64;
  if (level == LV_DANGER) message.priority = esp_mail_smtp_priority_high;

  bool ok = false;
  if (smtp.connect(&config)) {
    ok = MailClient.sendMail(&smtp, &message);
    smtp.closeSession();
  }
  if (ok) Serial.println("   -> ส่งอีเมลจริงแล้ว");
  else    Serial.printf("   -> ส่งไม่ได้: %s\n", smtp.errorReason().c_str());
  return ok;
}

// ===================== alertTask (deferred processing) =====================
void alertTask(void*) {
  int32_t  overStart      = -1;
  int32_t  lastAlert      = -1000000;
  Level    lastLevelSent  = LV_NORMAL;
  int      mailCount      = 0;
  Reading  r;

  Serial.println("  เวลา   ตัว  bpm   ชุด ชื้น แอร์  ระดับ");

  for (;;) {
    xQueueReceive(dataQ, &r, portMAX_DELAY);
    int32_t t = (int32_t)r.t;

    if (!r.valid) {
      // เซ็นเซอร์หลุด/ไม่มีนิ้ว: ไม่ประเมิน ไม่ตัดสินว่า "ปกติ" และไม่รีเซ็ตตัวนับ
      if (t % 30 == 0) Serial.printf("%3d:%02d  เซ็นเซอร์ไม่พร้อม (ตรวจสายหรือการสัมผัสผิว)\n", t / 60, t % 60);
      continue;
    }

    String reasons;
    Level level = evaluate(r, reasons);

    if (t % 30 == 0) {
      Serial.printf("%3d:%02d %5.1f %4d %5.1f %4d %s  %s\n", t / 60, t % 60,
                    r.body_t, r.bpm, r.suit_t, r.hum,
                    r.ac_on ? "ON " : "OFF", levelName(level));
    }

    if (level != LV_NORMAL) {
      if (overStart < 0) overStart = t;
      bool sustained = (t - overStart) >= SUSTAIN_SEC;
      bool cooled    = (t - lastAlert) >= COOLDOWN_SEC;
      bool escalated = (level == LV_DANGER && lastLevelSent != LV_DANGER);

      if (sustained && (cooled || escalated)) {
        Serial.printf("\n!! t=%ds แจ้งเตือนระดับ %s\n%s", t, levelName(level), reasons.c_str());
        // หมายเหตุ: ระหว่างส่งเมล (อาจหลายวินาที) ข้อมูลใหม่จะรอในคิว dataQ
        if (sendMail(level, reasons, r)) {
          mailCount++;
          lastAlert = t;
          lastLevelSent = level;
        }
      }
    } else {
      overStart = -1;
      if (lastLevelSent != LV_NORMAL) {
        Serial.printf("\n== t=%ds กลับมาปกติแล้ว\n", t);
        if (sendMail(LV_NORMAL, "", r)) {
          mailCount++;
          lastLevelSent = LV_NORMAL;
        }
      }
    }
  }
}

// ===================== setup / loop =====================
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\nMascot Monitor (ESP32) เริ่มทำงาน");

  pinMode(PIN_AC, INPUT_PULLUP);
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  dht.begin();

  if (!particle.begin(Wire, I2C_SPEED_FAST)) {
    Serial.println("หา MAX30102 ไม่เจอ ตรวจสายแล้วรีสตาร์ต");
    while (true) delay(1000);
  }
  particle.setup(0x1F, 4, 2, 100, 411, 4096);   // brightness, avg, mode(Red+IR), 100 sps, pulse width, range

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("กำลังต่อ WiFi");
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.printf("\nWiFi OK: %s\n", WiFi.localIP().toString().c_str());

  tickQ = xQueueCreate(4, sizeof(uint8_t));
  dataQ = xQueueCreate(30, sizeof(Reading));   // เผื่อข้อมูลค้างระหว่างส่งเมล

  xTaskCreatePinnedToCore(pulseTask,  "pulse",  4096,  nullptr, 2, nullptr, 1);
  xTaskCreatePinnedToCore(sensorTask, "sensor", 4096,  nullptr, 3, nullptr, 1);
  xTaskCreatePinnedToCore(alertTask,  "alert",  16384, nullptr, 1, nullptr, 0);   // SSL/SMTP ใช้ stack เยอะ

  // Hardware timer 1 Hz -> ยิง interrupt เข้า onTimer()
  sampleTimer = timerBegin(1000000);           // 1 MHz
  timerAttachInterrupt(sampleTimer, &onTimer);
  timerAlarm(sampleTimer, 1000000, true, 0);   // ทุก 1 วินาที, auto-reload
}

void loop() {
  vTaskDelete(nullptr);   // งานทั้งหมดอยู่ใน FreeRTOS tasks
}