/* ============================================================================
 * Smart Spirometry — ESP8266 (NodeMCU ESP-12E)
 * Versi: LCD I2C dipertahankan seperti kode referensi + dual dashboard
 * ----------------------------------------------------------------------------
 * Perubahan dari kode referensi:
 *   - WiFi credentials diisi (JamurCrispyy).
 *   - Wire.begin(D2, D1) ditambahkan agar LCD I2C lebih pasti terbaca.
 *   - Data tiupan dikirim ke DUA website: smart-spirometry + Spiro Rakyat.
 *   - Heartbeat ke kedua website tiap interval supaya indikator device ON.
 *   - Tampilan LCD, pin LED, pin sensor, dan logika PEF dipertahankan.
 * ==========================================================================*/

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>

// ===== Wi-Fi Credentials =====
char ssid[] = "JamurCrispyy";
char pass[] = "11111111111";

// ===== URL Server Vercel Cloud =====
const char* serverUrl     = "https://smart-spirometry-web.vercel.app/api/data";
const char* serverUrl2    = "https://spirorakyat.vercel.app/api/data";
const char* heartbeatUrl  = "https://smart-spirometry-web.vercel.app/api/device/heartbeat";
const char* heartbeatUrl2 = "https://spirorakyat.vercel.app/api/device/heartbeat";
const char* DEVICE_ID     = "SPIRO-01";
const bool  KIRIM_KE_SPIRORAKYAT = true;

// ===== Pin LCD I2C (default NodeMCU) =====
// NodeMCU ESP8266: D2 = GPIO4 = SDA, D1 = GPIO5 = SCL
// Alamat I2C umum: 0x27. Jika kosong, coba 0x3F.
const int SDA_PIN = D2;
const int SCL_PIN = D1;
const uint8_t LCD_ADDR = 0x27;

// ===== Konfigurasi Pin Hardware =====
const int redLedPin     = D8;
const int yellowLedPin  = D7;
const int greenLedPin   = D6;
const int flowSensorPin = D5;

volatile unsigned long pulseCount = 0;
float calibrationFactor = 4.5;

// ===== Logika 2: conversionFactor = 0.325 =====
float conversionFactor = 0.325;

// ===== Variabel Penanganan Inersia & Peak Flow =====
unsigned long lastPulseTime = 0;
bool isBlowing = false;
float peakPressure = 0.0;
float currentVolumeML = 0.0;

const unsigned long blowTimeout = 1500;
const int minPulseThreshold = 2;

// ===== Heartbeat =====
const unsigned long HEARTBEAT_INTERVAL = 8000UL;
unsigned long lastHeartbeat = 0;
const unsigned long HTTP_TIMEOUT_MS = 6000;

LiquidCrystal_I2C lcd(LCD_ADDR, 16, 2);

// ===== Animasi LCD sederhana =====
const char LCD_SPIN[4] = {'|', '/', '-', '\\'};
byte lcdSpinIndex = 0;
unsigned long lastLcdAnim = 0;
byte lcdBarPos = 0;

// 6 level batang LCD: kosong -> penuh
byte barChars[6][8] = {
  {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
  {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x1F},
  {0x00,0x00,0x00,0x00,0x00,0x00,0x1F,0x1F},
  {0x00,0x00,0x00,0x00,0x00,0x1F,0x1F,0x1F},
  {0x00,0x00,0x00,0x00,0x1F,0x1F,0x1F,0x1F},
  {0x1F,0x1F,0x1F,0x1F,0x1F,0x1F,0x1F,0x1F}
};

char lcdSpinner() {
  return LCD_SPIN[lcdSpinIndex++ & 3];
}

void lcdWifiAnim(int step) {
  byte n = step & 15;
  lcd.setCursor(0, 0);
  lcd.print("Connecting WiFi");
  lcd.setCursor(0, 1);
  for (byte i = 0; i < n; i++) lcd.print('.');
  for (byte i = n; i < 15; i++) lcd.print(' ');
  lcd.setCursor(15, 1);
  lcd.print(lcdSpinner());
}

void tulisBar(byte startCol, byte baris, int level) {
  lcd.setCursor(startCol, baris);
  for (byte i = 0; i < 6; i++) {
    lcd.write((byte)(i < level ? 5 : 0));
  }
}

void lcdStandbyAnim() {
  if (millis() - lastLcdAnim < 180) return;
  lastLcdAnim = millis();

  lcdBarPos = (lcdBarPos + 1) % 12;
  int level = (lcdBarPos < 6) ? lcdBarPos : (11 - lcdBarPos);

  lcd.setCursor(0, 0);
  lcd.print("Siap Ditiup... ");
  lcd.setCursor(0, 1);
  lcd.print("0 L/m ");
  tulisBar(6, 1, level);
  lcd.setCursor(15, 1);
  lcd.print(lcdSpinner());
}

void ICACHE_RAM_ATTR pulseCounter() {
  pulseCount++;
}

int postJson(const char* url, const String& payload) {
  if (WiFi.status() != WL_CONNECTED) return -1;

  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(HTTP_TIMEOUT_MS / 1000);

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setReuse(false);

  if (http.begin(client, url)) {
    http.addHeader("Content-Type", "application/json");
    int code = http.POST(payload);
    http.end();
    return code;
  }
  return -1;
}

void sendDataToWeb(float pressure, String status) {
  String jsonPayload = "{\"device_id\":\"" + String(DEVICE_ID) +
                       "\",\"pressure\":" + String(pressure) +
                       ",\"status\":\"" + status + "\"}";

  int code1 = postJson(serverUrl, jsonPayload);
  Serial.print("Data ke Smart Spirometry: "); Serial.println(code1);

  if (KIRIM_KE_SPIRORAKYAT) {
    int code2 = postJson(serverUrl2, jsonPayload);
    Serial.print("Data ke Spiro Rakyat: "); Serial.println(code2);
  }
}

void sendHeartbeat() {
  String payload = "{\"device_id\":\"" + String(DEVICE_ID) + "\"}";

  // Kirim ke dua dashboard setiap interval supaya status ON lebih stabil.
  postJson(heartbeatUrl, payload);
  if (KIRIM_KE_SPIRORAKYAT) postJson(heartbeatUrl2, payload);
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("BOOT ESP8266");

  pinMode(redLedPin, OUTPUT);
  pinMode(yellowLedPin, OUTPUT);
  pinMode(greenLedPin, OUTPUT);
  pinMode(flowSensorPin, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(flowSensorPin), pulseCounter, RISING);

  // ===== Perbaikan LCD I2C =====
  Wire.begin(SDA_PIN, SCL_PIN);   // D2 = SDA, D1 = SCL
  Serial.println("WIRE OK");
  lcd.init();
  lcd.backlight();
  lcd.clear();
  for (byte i = 0; i < 6; i++) lcd.createChar(i, barChars[i]);
  Serial.println("LCD OK");

  lcd.setCursor(0, 0);
  lcd.print("Connecting WiFi");

  WiFi.begin(ssid, pass);
  WiFi.setAutoReconnect(true);
  unsigned long wifiMulai = millis();
  int wifiLangkah = 0;
  while (WiFi.status() != WL_CONNECTED && millis() - wifiMulai < 15000) {
    delay(500);
    wifiLangkah++;
    lcdWifiAnim(wifiLangkah);
    Serial.print(".");
  }

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("\nWiFi GAGAL - cek SSID/password");
  } else {
    Serial.println("\nWiFi Connected!");
    Serial.print("IP: "); Serial.println(WiFi.localIP());
  }

  lcd.clear();
  lastLcdAnim = 0;
  lcdStandbyAnim();

  sendHeartbeat();
  lastHeartbeat = millis();
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    delay(500);
    return;
  }

  if (millis() - lastHeartbeat >= HEARTBEAT_INTERVAL) {
    lastHeartbeat = millis();
    sendHeartbeat();
  }

  noInterrupts();
  unsigned long pulses = pulseCount;
  pulseCount = 0;
  interrupts();

  // Filter inersia
  if (pulses > minPulseThreshold) {
    lastPulseTime = millis();
    isBlowing = true;

    float flowRate = pulses / calibrationFactor;
    float flowML = (flowRate / 60.0) * 1000.0;
    currentVolumeML += flowML;

    float calculatedPressure = currentVolumeML * conversionFactor;
    if (calculatedPressure < 0.0) calculatedPressure = 0.0;
    if (calculatedPressure > peakPressure) peakPressure = calculatedPressure;

    lcd.setCursor(0, 0);
    lcd.print("Meniup...");
    int levelBlow = (int)constrain(peakPressure / 170.0, 0.0, 6.0);
    tulisBar(9, 0, levelBlow);
    lcd.setCursor(15, 0);
    lcd.print(lcdSpinner());
    lcd.setCursor(0, 1);
    lcd.print((int)peakPressure);
    lcd.print(" L/m   ");
  }

  // Deteksi tiupan berhenti (timeout 1.5 detik)
  if (isBlowing && (millis() - lastPulseTime > blowTimeout)) {
    isBlowing = false;

    String zoneStatus = "";
    if (peakPressure < 500) {
      digitalWrite(redLedPin, HIGH);
      digitalWrite(yellowLedPin, LOW);
      digitalWrite(greenLedPin, LOW);
      lcd.setCursor(0, 0);
      lcd.print("Hasil: Merah   ");
      zoneStatus = "Zona Merah";
    } else if (peakPressure < 800) {
      digitalWrite(redLedPin, LOW);
      digitalWrite(yellowLedPin, HIGH);
      digitalWrite(greenLedPin, LOW);
      lcd.setCursor(0, 0);
      lcd.print("Hasil: Kuning  ");
      zoneStatus = "Zona Kuning";
    } else {
      digitalWrite(redLedPin, LOW);
      digitalWrite(yellowLedPin, LOW);
      digitalWrite(greenLedPin, HIGH);
      lcd.setCursor(0, 0);
      lcd.print("Hasil: Hijau   ");
      zoneStatus = "Zona Hijau";
    }

    if (peakPressure > 0) {
      sendDataToWeb(peakPressure, zoneStatus);
    }

    unsigned long hasilMulai = millis();
    while (millis() - hasilMulai < 5000) {
      unsigned long el = millis() - hasilMulai;
      if ((el / 500) % 2 == 0) {
        lcd.setCursor(0, 1);
        lcd.print((int)peakPressure);
        lcd.print(" L/m   ");
      } else {
        tulisBar(0, 1, (el % 1500) / 250);
      }
      lcd.setCursor(15, 1);
      lcd.print(lcdSpinner());
      delay(60);
    }

    digitalWrite(redLedPin, LOW);
    digitalWrite(yellowLedPin, LOW);
    digitalWrite(greenLedPin, LOW);

    currentVolumeML = 0.0;
    peakPressure = 0.0;

    lastLcdAnim = 0;
    lcdStandbyAnim();
  }

  if (!isBlowing) lcdStandbyAnim();

  delay(200);
}
