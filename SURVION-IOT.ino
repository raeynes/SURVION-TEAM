
  =====================================================================
   SURVION TEAM 13  -  IoT ROBOT CONTROL (ESP32)
   Versi final: MQTT + Firebase + MLX90614 + DS3231 + MicroSD + Servo
   + WiFiManager (portal konfigurasi WiFi)
   + Optimasi delay kontrol (WiFi sleep off, timeout & failsafe lebih cepat)
   + Pengiriman Firebase disamakan dengan kode yang sudah terbukti masuk
     (payload {"hotspot":true}, HTTPClient memakai klien TLS-nya sendiri)
  =====================================================================

#include <Arduino.h>            // library dasar Arduino
#include <WiFi.h>               // library WiFi ESP32
#include <WiFiManager.h>        // library portal setting WiFi lewat HP
#include <HTTPClient.h>         // library untuk kirim data ke internet (HTTP)
#include <PubSubClient.h>       // library MQTT
#include <Wire.h>               // library I2C
#include <Adafruit_MLX90614.h>  // library sensor suhu inframerah
#include <RTClib.h>             // library jam RTC DS3231
#include <ESP32Servo.h>         // library servo untuk ESP32
#include <SPI.h>                // library SPI (untuk SD card)
#include <SD.h>                 // library SD card

// ======================================================================
//  KONFIGURASI
// ======================================================================
const char*   MQTT_SERVER = "broker.hivemq.com";   // alamat server MQTT
const uint16_t MQTT_PORT  = 1883;                  // port server MQTT
const String  NAMA_MOBIL  = "mobil_survion";       // nama robot, dipakai jadi awalan topik

// Sandi WiFi portal konfigurasi (minimal 8 karakter)
const char* PORTAL_PASSWORD = "masukkan password";         // sandi WiFi portal setting

// Firebase Realtime Database (akhiri dengan .json)
const char* FIREBASE_URL =                         // alamat database Firebase
  "https://garudaoperationiot-default-rtdb.asia-southeast1.firebasedatabase.app/missions/team13.json"; // link node tim 13

const float         BATAS_SUHU_C     = 45.0;   // kirim ke Firebase jika suhu objek >= nilai ini
const unsigned long FIREBASE_JEDA_MS = 1000;   // jeda antar pengiriman Firebase (sama dengan kode yang sudah terbukti)
const unsigned long TELEMETRI_MS     = 2000;   // kirim data ke dashboard tiap 2 detik
const unsigned long SD_JEDA_MS       = 3000;   // simpan ke SD tiap 3 detik
const unsigned long WIFI_TIMEOUT_MS  = 10000;  // batas menunggu WiFi tersimpan sebelum buka portal
const unsigned long FAILSAFE_MS      = 500;    // mobil berhenti jika tidak ada perintah arah selama ini (0 = nonaktif)
                                               // dashboard mengirim ulang arah tiap 250 ms

// ======================================================================
//  PIN
// ======================================================================
// Motor kiri (L298N)
#define ENA 14      // pin kecepatan motor kiri
#define IN1 27      // pin arah motor kiri 1
#define IN2 26      // pin arah motor kiri 2
// Motor kanan (L298N)
#define ENB 12      // catatan: GPIO12 = strapping pin. Jika gagal boot, pindah ke GPIO13.
#define IN3 25      // pin arah motor kanan 1
#define IN4 33      // pin arah motor kanan 2

// Servo
#define ARM_PIN     16   // pin servo lengan
#define GRIPPER_PIN 17   // pin servo capit

// MicroSD (SPI khusus)
#define SD_CS   4    // pin CS SD card
#define SD_SCK  32   // pin clock SD card
#define SD_MISO 19   // pin data masuk dari SD card
#define SD_MOSI 18   // pin data keluar ke SD card

// I2C
#define SDA_PIN 21   // pin data I2C
#define SCL_PIN 22   // pin clock I2C

// Tombol BOOT (reset WiFi)
#define PIN_BOOT 0   // pin tombol BOOT

// ======================================================================
//  OBJEK & VARIABEL
// ======================================================================
const String T_ARAH      = NAMA_MOBIL + "/arah";       // topik perintah arah
const String T_KECEPATAN = NAMA_MOBIL + "/kecepatan";  // topik perintah kecepatan
const String T_LENGAN    = NAMA_MOBIL + "/lengan";     // topik sudut lengan
const String T_CAPIT     = NAMA_MOBIL + "/capit";      // topik sudut capit
const String T_WIFI      = NAMA_MOBIL + "/wifi";       // topik reset WiFi
const String T_SUHU      = NAMA_MOBIL + "/suhu";       // topik kirim suhu objek
const String T_AMBIENT   = NAMA_MOBIL + "/ambient";    // topik kirim suhu sekitar
const String T_WAKTU     = NAMA_MOBIL + "/waktu";      // topik kirim jam
const String T_SD        = NAMA_MOBIL + "/sd";         // topik status SD card
const String T_FIREBASE  = NAMA_MOBIL + "/firebase";   // topik status Firebase
const String T_SERIAL    = NAMA_MOBIL + "/serial";     // topik pesan log

WiFiClient   espClient;          // koneksi internet dasar
PubSubClient client(espClient);  // koneksi MQTT memakai espClient
WiFiManager  wm;                 // objek portal WiFi

Adafruit_MLX90614 mlx;           // objek sensor suhu
RTC_DS3231        rtc;           // objek jam RTC
SPIClass          spiSD(VSPI);   // jalur SPI khusus SD card
Servo             servoLengan;   // objek servo lengan
Servo             servoCapit;    // objek servo capit

bool mlxOk = false;              // status sensor suhu siap atau tidak
bool rtcOk = false;              // status RTC siap atau tidak
bool sdOk  = false;              // status SD card siap atau tidak

// Motor & servo
int    kecepatanMotor = 150;     // kecepatan motor awal (0-255)
String arahSekarang   = "STOP";  // arah gerak saat ini
int    armAngle       = 90;      // sudut lengan awal
int    gripperAngle   = 90;      // sudut capit awal
unsigned long lastArahCmd = 0;   // waktu terakhir menerima perintah arah

// Data bersama antar-core (ditulis Core 0, dibaca Core 1)
volatile float suhuObjek   = NAN;       // suhu benda (awal kosong)
volatile float suhuAmbient = NAN;       // suhu sekitar (awal kosong)
char jamTerkini[12] = "--:--:--";       // teks jam saat ini
char statusSD[16]   = "Tidak Ada";      // teks status SD card
volatile bool fbBaru = false;           // tanda ada hasil kirim Firebase baru
volatile bool fbOK   = false;           // hasil kirim Firebase berhasil/gagal

unsigned long lastTelemetri = 0;        // waktu terakhir kirim data ke dashboard

// ======================================================================
//  LOG (Serial + MQTT)
// ======================================================================
void kirimLog(const String& pesan) {                                       // fungsi kirim pesan log
  Serial.println(pesan);                                                   // tampilkan di Serial Monitor
  if (client.connected()) client.publish(T_SERIAL.c_str(), pesan.c_str()); // kirim juga ke dashboard jika MQTT nyambung
}

// ======================================================================
//  KONTROL MOTOR
// ======================================================================
void setMotor(bool a1, bool a2, bool b1, bool b2, int pwm) {  // fungsi atur arah & kecepatan motor
  digitalWrite(IN1, a1); digitalWrite(IN2, a2);               // atur arah motor kiri
  digitalWrite(IN3, b1); digitalWrite(IN4, b2);               // atur arah motor kanan
  analogWrite(ENA, pwm);                                      // atur kecepatan motor kiri
  analogWrite(ENB, pwm);                                      // atur kecepatan motor kanan
}

void berhenti()   { arahSekarang = "STOP";   setMotor(LOW,  LOW,  LOW,  LOW,  0); }               // semua motor mati
void maju()       { arahSekarang = "MAJU";   setMotor(HIGH, LOW,  HIGH, LOW,  kecepatanMotor); }  // kedua motor ke depan
void mundur()     { arahSekarang = "MUNDUR"; setMotor(LOW,  HIGH, LOW,  HIGH, kecepatanMotor); }  // kedua motor ke belakang
void belokKiri()  { arahSekarang = "KIRI";   setMotor(LOW,  HIGH, HIGH, LOW,  kecepatanMotor); }  // kiri mundur, kanan maju
void belokKanan() { arahSekarang = "KANAN";  setMotor(HIGH, LOW,  LOW,  HIGH, kecepatanMotor); }  // kiri maju, kanan mundur

// ======================================================================
//  CALLBACK MQTT MASUK
// ======================================================================
void callback(char* topic, byte* payload, unsigned int length) {    // dipanggil saat ada pesan MQTT masuk
  String t(topic);                                                  // ubah nama topik jadi String
  String pesan;                                                     // tempat isi pesan
  pesan.reserve(length);                                            // siapkan memori sesuai panjang pesan
  for (unsigned int i = 0; i < length; i++) pesan += (char)payload[i]; // gabungkan isi pesan huruf per huruf
  pesan.trim();                                                     // buang spasi di awal/akhir

  if (t == T_ARAH) {                                 // jika pesan dari topik arah
    lastArahCmd = millis();                          // catat waktu perintah masuk
    if      (pesan == "MAJU")   maju();              // perintah maju
    else if (pesan == "MUNDUR") mundur();            // perintah mundur
    else if (pesan == "KIRI")   belokKiri();         // perintah belok kiri
    else if (pesan == "KANAN")  belokKanan();        // perintah belok kanan
    else                        berhenti();          // selain itu berhenti
  }
  else if (t == T_KECEPATAN) {                                  // jika pesan dari topik kecepatan
    kecepatanMotor = constrain(pesan.toInt(), 100, 255);        // ubah ke angka, batasi 100-255
    if (arahSekarang != "STOP") {                               // jika mobil sedang jalan
      analogWrite(ENA, kecepatanMotor);                         // langsung ubah kecepatan motor kiri
      analogWrite(ENB, kecepatanMotor);                         // langsung ubah kecepatan motor kanan
    }
  }
  else if (t == T_LENGAN) {                              // jika pesan dari topik lengan
    armAngle = constrain(pesan.toInt(), 0, 180);         // ubah ke angka, batasi 0-180 derajat
    servoLengan.write(armAngle);                         // gerakkan servo lengan
  }
  else if (t == T_CAPIT) {                               // jika pesan dari topik capit
    gripperAngle = constrain(pesan.toInt(), 0, 180);     // ubah ke angka, batasi 0-180 derajat
    servoCapit.write(gripperAngle);                      // gerakkan servo capit
  }
  else if (t == T_WIFI && pesan == "RESET") {            // jika ada perintah reset WiFi
    berhenti();                                          // hentikan mobil dulu
    kirimLog("Perintah reset WiFi diterima. Restart & buka portal konfigurasi..."); // beri info
    delay(500);                                          // tunggu sebentar agar pesan terkirim
    wm.resetSettings();                                  // hapus WiFi yang tersimpan
    ESP.restart();                                       // restart ESP32
  }
}

// ======================================================================
//  KONEKSI ULANG MQTT (tidak memblokir lama)
// ======================================================================
void reconnectMQTT() {                                   // fungsi sambung ulang MQTT
  static unsigned long lastTry = 0;                      // waktu terakhir mencoba
  if (millis() - lastTry < 3000) return;                 // coba hanya tiap 3 detik
  lastTry = millis();                                    // catat waktu mencoba
  if (WiFi.status() != WL_CONNECTED) return;             // jika WiFi putus, jangan coba

  String clientId = "ESP32_" + NAMA_MOBIL + "_" + String((uint32_t)esp_random(), HEX); // buat ID unik acak
  if (client.connect(clientId.c_str())) {                // jika berhasil tersambung
    client.subscribe(T_ARAH.c_str());                    // dengarkan topik arah
    client.subscribe(T_KECEPATAN.c_str());               // dengarkan topik kecepatan
    client.subscribe(T_LENGAN.c_str());                  // dengarkan topik lengan
    client.subscribe(T_CAPIT.c_str());                   // dengarkan topik capit
    client.subscribe(T_WIFI.c_str());                    // dengarkan topik wifi

    // Sinkronkan posisi servo SAAT INI ke dashboard (servo tidak digerakkan ulang)
    client.publish(T_LENGAN.c_str(), String(armAngle).c_str());     // kirim sudut lengan sekarang
    client.publish(T_CAPIT.c_str(),  String(gripperAngle).c_str()); // kirim sudut capit sekarang

    kirimLog("MQTT terhubung (" + NAMA_MOBIL + ")");     // beri info berhasil tersambung
  }
}

// ======================================================================
//  KIRIM HOTSPOT KE FIREBASE
// ======================================================================
bool kirimDataHotspot() {                                        // fungsi kirim data hotspot ke Firebase
  if (WiFi.status() != WL_CONNECTED) {                           // jika WiFi tidak nyambung
    Serial.println("[FIREBASE] WiFi tidak terhubung!");          // tampilkan pesan
    return false;                                                // batal, hasil gagal
  }

  HTTPClient http;                                               // buat objek HTTP
  if (!http.begin(FIREBASE_URL)) {                               // buka koneksi ke Firebase
    Serial.println("[FIREBASE] http.begin() gagal");             // jika gagal, tampilkan pesan
    return false;                                                // batal, hasil gagal
  }
  http.addHeader("Content-Type", "application/json");            // beri tahu server data berformat JSON
  String data = "{\"hotspot\":true}";                            // isi data yang dikirim

  int code = http.PATCH(data);                                   // kirim data, simpan kode balasan
  if (code > 0) {                                                // jika server membalas
    Serial.printf("[FIREBASE] HTTP %d | %s\n", code, http.getString().c_str()); // tampilkan kode & isi balasan
  } else {                                                       // jika tidak ada balasan
    Serial.printf("[FIREBASE] Gagal mengirim: %d (%s)\n", code, http.errorToString(code).c_str()); // tampilkan error
  }
  http.end();                                                    // tutup koneksi

  return (code >= 200 && code < 300);                            // berhasil jika kode 200-an
}

// ======================================================================
//  TASK LATAR BELAKANG (CORE 0): sensor, RTC, SD, Firebase
// ======================================================================
void taskBackground(void* pv) {                                  // tugas yang jalan terus di Core 0
  unsigned long lastSD = 0, lastFirebase = 0, lastMlxRetry = 0;  // pencatat waktu masing-masing tugas

  for (;;) {                                                     // ulang terus tanpa henti
    // ---- 1. MLX90614 (objek & ambient) ----
    if (!mlxOk && millis() - lastMlxRetry > 5000) {              // jika sensor belum siap, coba tiap 5 detik
      lastMlxRetry = millis();                                   // catat waktu mencoba
      mlxOk = mlx.begin();                                       // coba nyalakan sensor
      if (mlxOk) Serial.println("[INFO] MLX90614 terdeteksi.");  // beri info jika berhasil
    }
    if (mlxOk) {                                                 // jika sensor siap
      float o = mlx.readObjectTempC();                           // baca suhu benda
      float a = mlx.readAmbientTempC();                          // baca suhu sekitar
      if (!isnan(o) && o > -70 && o < 380) suhuObjek   = o;      // simpan jika nilainya wajar
      if (!isnan(a) && a > -40 && a < 125) suhuAmbient = a;      // simpan jika nilainya wajar
    }

    // ---- 2. RTC ----
    if (rtcOk) {                                                 // jika RTC siap
      DateTime now = rtc.now();                                  // ambil waktu sekarang
      snprintf(jamTerkini, sizeof(jamTerkini), "%02d:%02d:%02d", now.hour(), now.minute(), now.second()); // ubah jadi teks jam:menit:detik
    }

    // ---- 3. Simpan ke SD ----
    if (sdOk && millis() - lastSD >= SD_JEDA_MS) {               // jika SD siap dan sudah 3 detik
      lastSD = millis();                                         // catat waktu simpan
      File f = SD.open("/log_robot.csv", FILE_APPEND);           // buka file untuk ditambah isinya
      if (f) {                                                   // jika file berhasil dibuka
        f.printf("%s,%.2f,%.2f\n", jamTerkini, (float)suhuObjek, (float)suhuAmbient); // tulis jam & suhu
        f.close();                                               // tutup file
        strcpy(statusSD, "Tersimpan");                           // ubah status jadi tersimpan
      } else {                                                   // jika file gagal dibuka
        strcpy(statusSD, "Gagal Tulis");                         // ubah status jadi gagal
      }
    }

    // ---- 4. Kirim hotspot ke Firebase jika suhu objek >= batas ----
    float o = suhuObjek;                                         // salin suhu objek
    if (mlxOk && !isnan(o) && o >= BATAS_SUHU_C &&               // jika suhu >= 45 C
        millis() - lastFirebase >= FIREBASE_JEDA_MS) {           // dan sudah lewat 1 detik dari kiriman terakhir
      lastFirebase = millis();                                   // catat waktu kirim
      fbOK   = kirimDataHotspot();                               // kirim ke Firebase, simpan hasilnya
      fbBaru = true;                    // kegagalan juga dilaporkan ke dashboard
    }

    vTaskDelay(500 / portTICK_PERIOD_MS);                        // istirahat 0,5 detik
  }
}

// ======================================================================
//  SETUP
// ======================================================================
void setup() {                                                   // dijalankan sekali saat ESP32 menyala
  Serial.begin(115200);                                          // nyalakan Serial Monitor
  delay(200);                                                    // tunggu sebentar
  Serial.println("\n=== SURVION TEAM 13 - " + NAMA_MOBIL + " ==="); // tampilkan judul
  pinMode(PIN_BOOT, INPUT_PULLUP);                               // jadikan tombol BOOT sebagai input

  // --- Servo dipasang PALING AWAL (timer PWM 2 & 3 khusus servo) ---
  ESP32PWM::allocateTimer(2);                                    // pakai timer 2 untuk servo
  ESP32PWM::allocateTimer(3);                                    // pakai timer 3 untuk servo
  servoLengan.setPeriodHertz(50);                                // frekuensi servo lengan 50 Hz
  servoCapit.setPeriodHertz(50);                                 // frekuensi servo capit 50 Hz
  servoLengan.attach(ARM_PIN, 500, 2400);                        // sambungkan servo lengan ke pinnya
  servoCapit.attach(GRIPPER_PIN, 500, 2400);                     // sambungkan servo capit ke pinnya
  servoLengan.write(armAngle);                                   // posisikan lengan ke sudut awal
  servoCapit.write(gripperAngle);                                // posisikan capit ke sudut awal

  // --- Motor ---
  pinMode(ENA, OUTPUT); pinMode(IN1, OUTPUT); pinMode(IN2, OUTPUT); // pin motor kiri jadi output
  pinMode(ENB, OUTPUT); pinMode(IN3, OUTPUT); pinMode(IN4, OUTPUT); // pin motor kanan jadi output
  berhenti();                                                    // pastikan motor diam saat awal

  // --- I2C: MLX90614 + DS3231 ---
  Wire.begin(SDA_PIN, SCL_PIN);                                  // nyalakan jalur I2C

  mlxOk = mlx.begin();                                           // nyalakan sensor suhu
  Serial.println(mlxOk ? "[OK] MLX90614 siap."                   // pesan jika berhasil
                       : "[PERINGATAN] MLX90614 tidak terdeteksi di SDA(21)/SCL(22)!"); // pesan jika gagal

  rtcOk = rtc.begin();                                           // nyalakan RTC
  if (!rtcOk) {                                                  // jika RTC gagal
    Serial.println("[PERINGATAN] RTC DS3231 tidak terdeteksi di SDA(21)/SCL(22)!"); // tampilkan peringatan
  } else if (rtc.lostPower()) {                                  // jika RTC pernah mati baterainya
    Serial.println("[INFO] RTC kehilangan daya, jam disetel sesuai waktu compile."); // beri info
    rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));              // setel jam sesuai waktu upload kode
  }

  // --- MicroSD ---
  spiSD.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);                  // nyalakan jalur SPI untuk SD
  sdOk = SD.begin(SD_CS, spiSD);                                 // nyalakan SD card
  if (sdOk) {                                                    // jika SD berhasil
    if (!SD.exists("/log_robot.csv")) {                          // jika file log belum ada
      File f = SD.open("/log_robot.csv", FILE_WRITE);            // buat file baru
      if (f) { f.println("waktu,suhu_objek_c,suhu_ambient_c"); f.close(); } // tulis judul kolom lalu tutup
    }
    Serial.println("[OK] SD Card siap.");                        // beri info SD siap
  } else {                                                       // jika SD gagal
    Serial.println("[PERINGATAN] SD Card gagal / tidak terpasang."); // tampilkan peringatan
  }

  // --- Jendela 3 detik: tahan BOOT untuk reset WiFi ---
  bool resetWiFi = false;                                        // awalnya tidak reset WiFi
  Serial.println("[INFO] Tahan tombol BOOT sekarang jika ingin reset WiFi (3 detik)..."); // beri petunjuk
  unsigned long t0 = millis();                                   // catat waktu mulai
  while (millis() - t0 < 3000 && !resetWiFi) {                   // tunggu selama 3 detik
    if (digitalRead(PIN_BOOT) == LOW) {                          // jika tombol BOOT ditekan
      unsigned long h = millis();                                // catat waktu mulai ditekan
      while (digitalRead(PIN_BOOT) == LOW && millis() - h < 1000) delay(10); // tunggu sampai 1 detik
      if (digitalRead(PIN_BOOT) == LOW) resetWiFi = true;        // jika masih ditekan, berarti mau reset
    }
    delay(10);                                                   // jeda kecil
  }

  // --- WiFi (WiFiManager) ---
  WiFi.mode(WIFI_STA);                // ESP32 jadi penerima WiFi biasa
  WiFi.setSleep(false);               // matikan power save radio -> respons perintah lebih cepat
  WiFi.setAutoReconnect(true);        // otomatis sambung ulang jika WiFi putus
  if (resetWiFi) {                    // jika tombol BOOT tadi ditahan
    Serial.println("[NOTIF] BOOT ditahan -> WiFi tersimpan dihapus."); // beri info
    wm.resetSettings();               // hapus WiFi tersimpan
  }

  WiFi.begin();                                                  // sambung ke WiFi yang tersimpan
  Serial.print("Menyambung ke WiFi tersimpan");                  // beri info
  unsigned long mulai = millis();                                // catat waktu mulai
  while (WiFi.status() != WL_CONNECTED && millis() - mulai < WIFI_TIMEOUT_MS) { // tunggu maks 10 detik
    delay(250);                                                  // jeda 0,25 detik
    Serial.print(".");                                           // tampilkan titik tanda menunggu
  }

  if (WiFi.status() != WL_CONNECTED) {                           // jika tetap belum nyambung
    String portalAP = NAMA_MOBIL + "_Setup";                     // nama WiFi portal
    Serial.println("\n[NOTIF] WiFi belum tersambung. Membuka WiFiManager."); // beri info
    Serial.println("[NOTIF] Sambungkan HP ke WiFi: " + portalAP + "  lalu buka 192.168.4.1"); // beri petunjuk
    if (!wm.startConfigPortal(portalAP.c_str(), PORTAL_PASSWORD)) { // buka portal setting WiFi
      Serial.println("Gagal mengatur WiFi baru, restart...");    // jika gagal, beri info
      delay(1000);                                               // tunggu 1 detik
      ESP.restart();                                             // restart ESP32
    }
  }
  WiFi.setSleep(false);               // dipasang ulang setelah tersambung (portal bisa mengubah mode)
  Serial.println("\nWiFi terhubung! IP: " + WiFi.localIP().toString()); // tampilkan alamat IP

  // --- MQTT ---
  espClient.setNoDelay(true);         // kirim data langsung tanpa ditunda
  client.setServer(MQTT_SERVER, MQTT_PORT); // atur alamat server MQTT
  client.setCallback(callback);       // atur fungsi penerima pesan
  client.setKeepAlive(15);            // cek koneksi tiap 15 detik
  client.setSocketTimeout(1);         // sebelumnya 3 -> loop() tidak tertahan lama saat jaringan buruk
  client.setBufferSize(512);          // ukuran tempat pesan 512 byte

  // --- Task latar belakang di Core 0 ---
  xTaskCreatePinnedToCore(taskBackground, "TaskBackground", 12288, NULL, 1, NULL, 0); // jalankan taskBackground di Core 0
}

// ======================================================================
//  LOOP UTAMA (CORE 1)
// ======================================================================
void loop() {                                                    // dijalankan berulang terus
  if (!client.connected()) reconnectMQTT();                      // jika MQTT putus, coba sambung ulang
  client.loop();                                                 // proses pesan MQTT masuk/keluar

  unsigned long now = millis();                                  // ambil waktu sekarang

  // --- Pengaman: berhenti jika koneksi putus / tidak ada perintah terbaru ---
  if (arahSekarang != "STOP") {                                  // jika mobil sedang jalan
    if (!client.connected()) {                                   // dan MQTT putus
      berhenti();                                                // hentikan mobil
      Serial.println("[FAILSAFE] MQTT putus -> motor berhenti."); // beri info
    } else if (FAILSAFE_MS > 0 && now - lastArahCmd > FAILSAFE_MS) { // atau tidak ada perintah > 0,5 detik
      berhenti();                                                // hentikan mobil
      kirimLog("Failsafe: tidak ada perintah arah -> motor berhenti."); // beri info
    }
  }

  // --- Laporan status Firebase ke dashboard ---
  if (fbBaru) {                                                  // jika ada hasil Firebase baru
    fbBaru = false;                                              // tandai sudah dibaca
    if (client.connected())                                      // jika MQTT nyambung
      client.publish(T_FIREBASE.c_str(), fbOK ? "Terkirim (>=45C)" : "Gagal"); // kirim status ke dashboard
  }

  // --- Telemetri ---
  if (now - lastTelemetri >= TELEMETRI_MS) {                     // jika sudah 2 detik
    lastTelemetri = now;                                         // catat waktu kirim
    if (client.connected()) {                                    // jika MQTT nyambung
      char buf[16];                                              // tempat teks angka
      float o = suhuObjek, a = suhuAmbient;                      // salin nilai suhu
      if (!isnan(o)) { snprintf(buf, sizeof(buf), "%.2f", o); client.publish(T_SUHU.c_str(),    buf); } // kirim suhu objek
      if (!isnan(a)) { snprintf(buf, sizeof(buf), "%.2f", a); client.publish(T_AMBIENT.c_str(), buf); } // kirim suhu sekitar
      client.publish(T_WAKTU.c_str(), jamTerkini);               // kirim jam
      client.publish(T_SD.c_str(),    statusSD);                 // kirim status SD card
    }
  }
}
