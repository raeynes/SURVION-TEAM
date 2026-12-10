
#include "esp_camera.h"        // Memanggil library untuk mengatur kamera ESP32
#include "esp_http_server.h"   // Memanggil library untuk membuat web server
#include <WiFi.h>              // Memanggil library untuk koneksi WiFi

const char* ssid = "ESP32 Cam SURVION";   // Menentukan nama WiFi kamera
const char* password = "Masukkan sandi anda";    // Menentukan password WiFi kamera

// ---------- Pin kamera AI Thinker ----------
#define PWDN_GPIO_NUM     32   // Pin untuk mengaktifkan atau mematikan kamera
#define RESET_GPIO_NUM    -1   // Pin reset kamera tidak digunakan
#define XCLK_GPIO_NUM      0   // Pin clock utama kamera
#define SIOD_GPIO_NUM     26   // Pin data komunikasi kamera
#define SIOC_GPIO_NUM     27   // Pin clock komunikasi kamera
#define Y9_GPIO_NUM       35   // Pin data kamera bit 7
#define Y8_GPIO_NUM       34   // Pin data kamera bit 6
#define Y7_GPIO_NUM       39   // Pin data kamera bit 5
#define Y6_GPIO_NUM       36   // Pin data kamera bit 4
#define Y5_GPIO_NUM       21   // Pin data kamera bit 3
#define Y4_GPIO_NUM       19   // Pin data kamera bit 2
#define Y3_GPIO_NUM       18   // Pin data kamera bit 1
#define Y2_GPIO_NUM        5   // Pin data kamera bit 0
#define VSYNC_GPIO_NUM    25   // Pin sinkronisasi vertikal kamera
#define HREF_GPIO_NUM     23   // Pin penanda data gambar
#define PCLK_GPIO_NUM     22   // Pin clock pembacaan data gambar
#define LED_FLASH_PIN      4   // Pin untuk mengontrol lampu flash

// ---------- Pengaturan format stream MJPEG ----------
#define STREAM_BOUNDARY "123456789000000000000987654321" // Pembatas antar gambar dalam video
static const char* STREAM_CONTENT_TYPE = "multipart/x-mixed-replace;boundary=" STREAM_BOUNDARY; // Format data video MJPEG
static const char* STREAM_PART_HEADER = "\r\n--" STREAM_BOUNDARY "\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n"; // Header setiap gambar

httpd_handle_t webServer = NULL;      // Menyimpan server halaman web pada port 80
httpd_handle_t streamServer = NULL;   // Menyimpan server video pada port 81
bool flashAktif = false;              // Menandai kondisi lampu flash

// ---------- Halaman web ----------
static esp_err_t indexHandler(httpd_req_t *req) { // Fungsi untuk menampilkan halaman web
  const char* halamanHtml = R"rawliteral( // Menyimpan tampilan halaman web dalam HTML
<!DOCTYPE html>
<html>
<head>
  <meta name="viewport" content="width=device-width, initial-scale=1"> <!-- Menyesuaikan tampilan dengan ukuran layar -->
  <title>ESP32-CAM Live</title> <!-- Judul halaman web -->
  <style>
    body { font-family: sans-serif; text-align: center; background: #121212; color: #fff; margin: 0; padding: 15px; } /* Mengatur tampilan dasar halaman */
    img { width: 100%; max-width: 560px; max-height: 65vh; object-fit: contain; border-radius: 10px; border: 2px solid #333; background: #000; } /* Mengatur ukuran tampilan kamera */
    #status { font-size: 13px; color: #aaa; margin-top: 8px; } /* Mengatur tampilan status kamera */
    button { margin-top: 10px; padding: 10px 22px; font-size: 15px; border: none; border-radius: 6px; cursor: pointer; background: #007bff; color: white; } /* Mengatur tampilan tombol flash */
  </style>
</head>
<body>
  <h3>Monitoring ESP32-Cam SURVION</h3> <!-- Judul monitoring kamera -->
  <img id="videoStream" alt="Memuat stream kamera..." /> <!-- Tempat menampilkan video kamera -->
  <div id="status">Menghubungkan ke stream kamera...</div> <!-- Menampilkan status koneksi kamera -->
  <button onclick="fetch('/flash')">Toggle Lampu Flash</button> <!-- Tombol untuk menyalakan atau mematikan flash -->
  <script>
    const img = document.getElementById('videoStream'); // Mengambil elemen tampilan video
    const statusText = document.getElementById('status'); // Mengambil elemen status kamera
    const streamUrl = 'http://' + window.location.hostname + ':81/stream'; // Menentukan alamat video kamera

    function muatStream() { // Fungsi untuk memuat video kamera
      img.src = streamUrl + '?t=' + Date.now(); // Membuka stream dengan penanda waktu terbaru
    }

    img.onload = () => { statusText.innerText = 'Stream aktif'; statusText.style.color = '#4caf50'; }; // Menampilkan status jika stream berhasil dimuat
    img.onerror = () => { // Menjalankan fungsi jika stream mengalami gangguan
      statusText.innerText = 'Stream terputus, menghubungkan ulang...'; // Memberi informasi bahwa koneksi terputus
      statusText.style.color = '#ff9800'; // Mengubah warna status menjadi oranye
      setTimeout(muatStream, 1500); // Mencoba menghubungkan kembali setelah 1,5 detik
    };

    muatStream(); // Memulai pemuatan video kamera
  </script>
</body>
</html>
)rawliteral"; // Akhir kode HTML halaman web

  httpd_resp_set_type(req, "text/html"); // Menentukan bahwa data yang dikirim berupa HTML
  return httpd_resp_send(req, halamanHtml, HTTPD_RESP_USE_STRLEN); // Mengirim halaman web ke browser
}

// ---------- Stream video ----------
static esp_err_t streamHandler(httpd_req_t *req) { // Fungsi untuk mengirim video kamera
  camera_fb_t *fb = NULL;     // Menyiapkan variabel untuk menyimpan gambar kamera
  esp_err_t res = ESP_OK;     // Menyiapkan status hasil proses
  char partBuf[128];          // Menyiapkan tempat penyimpanan header gambar

  res = httpd_resp_set_type(req, STREAM_CONTENT_TYPE); // Menentukan format video MJPEG
  if (res != ESP_OK) return res; // Menghentikan proses jika pengaturan gagal
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*"); // Mengizinkan stream diakses dari halaman lain

  while (true) { // Mengulang proses pengiriman video
    fb = esp_camera_fb_get(); // Mengambil satu gambar dari kamera
    if (!fb) { // Memeriksa apakah gambar berhasil diambil
      vTaskDelay(pdMS_TO_TICKS(30)); // Menunggu sebentar jika gambar gagal diambil
      continue; // Mengulangi proses pengambilan gambar
    }

    size_t hlen = snprintf(partBuf, sizeof(partBuf), STREAM_PART_HEADER, fb->len); // Membuat header sesuai ukuran gambar
    res = httpd_resp_send_chunk(req, partBuf, hlen); // Mengirim header gambar ke browser
    if (res == ESP_OK) { // Memeriksa apakah header berhasil dikirim
      res = httpd_resp_send_chunk(req, (const char *)fb->buf, fb->len); // Mengirim data gambar ke browser
    }
    esp_camera_fb_return(fb); // Mengembalikan memori gambar agar bisa digunakan kembali

    if (res != ESP_OK) break; // Menghentikan stream jika koneksi terputus
    vTaskDelay(pdMS_TO_TICKS(15)); // Memberikan jeda antar pengiriman gambar
  }

  return res; // Mengembalikan hasil proses stream
}

// ---------- Flash ----------
static esp_err_t flashHandler(httpd_req_t *req) { // Fungsi untuk mengontrol lampu flash
  flashAktif = !flashAktif; // Membalik kondisi lampu dari ON ke OFF atau sebaliknya
  digitalWrite(LED_FLASH_PIN, flashAktif ? HIGH : LOW); // Mengatur kondisi lampu flash
  httpd_resp_set_type(req, "text/plain"); // Menentukan format balasan berupa teks
  return httpd_resp_send(req, flashAktif ? "ON" : "OFF", HTTPD_RESP_USE_STRLEN); // Mengirim status lampu ke browser
}

// ---------- Jalankan server ----------
void mulaiServerKamera() { // Fungsi untuk menjalankan kedua server kamera
  httpd_config_t configWeb = HTTPD_DEFAULT_CONFIG(); // Mengambil konfigurasi standar web server
  configWeb.server_port = 80; // Menentukan port halaman web
  configWeb.max_open_sockets = 3; // Membatasi jumlah koneksi yang dapat dibuka
  httpd_uri_t uriIndex = { .uri = "/", .method = HTTP_GET, .handler = indexHandler, .user_ctx = NULL }; // Mengatur alamat utama halaman web
  httpd_uri_t uriFlash = { .uri = "/flash", .method = HTTP_GET, .handler = flashHandler, .user_ctx = NULL }; // Mengatur alamat kontrol lampu flash

  if (httpd_start(&webServer, &configWeb) == ESP_OK) { // Menjalankan web server jika konfigurasi berhasil
    httpd_register_uri_handler(webServer, &uriIndex); // Mendaftarkan halaman utama
    httpd_register_uri_handler(webServer, &uriFlash); // Mendaftarkan kontrol lampu flash
  }

  httpd_config_t configStream = HTTPD_DEFAULT_CONFIG(); // Mengambil konfigurasi standar server video
  configStream.server_port = 81; // Menentukan port khusus untuk video
  configStream.ctrl_port = 32769; // Menentukan port komunikasi kontrol server
  configStream.max_open_sockets = 3; // Membatasi jumlah koneksi video
  configStream.core_id = 1; // Menjalankan server pada Core 1
  httpd_uri_t uriStream = { .uri = "/stream", .method = HTTP_GET, .handler = streamHandler, .user_ctx = NULL }; // Mengatur alamat stream video

  if (httpd_start(&streamServer, &configStream) == ESP_OK) { // Menjalankan server video jika konfigurasi berhasil
    httpd_register_uri_handler(streamServer, &uriStream); // Mendaftarkan alamat stream video
  }
}

// ---------- Setup ----------
void setup() { // Fungsi yang dijalankan satu kali saat ESP32 dinyalakan
  Serial.begin(115200); // Memulai komunikasi serial dengan kecepatan 115200 bps
  pinMode(LED_FLASH_PIN, OUTPUT); // Mengatur pin flash sebagai keluaran
  digitalWrite(LED_FLASH_PIN, LOW); // Memastikan flash dalam kondisi mati

  camera_config_t config; // Membuat variabel untuk konfigurasi kamera
  config.ledc_channel = LEDC_CHANNEL_0; // Menentukan kanal PWM untuk clock kamera
  config.ledc_timer   = LEDC_TIMER_0; // Menentukan timer PWM kamera
  config.pin_d0       = Y2_GPIO_NUM; // Menghubungkan data kamera bit 0
  config.pin_d1       = Y3_GPIO_NUM; // Menghubungkan data kamera bit 1
  config.pin_d2       = Y4_GPIO_NUM; // Menghubungkan data kamera bit 2
  config.pin_d3       = Y5_GPIO_NUM; // Menghubungkan data kamera bit 3
  config.pin_d4       = Y6_GPIO_NUM; // Menghubungkan data kamera bit 4
  config.pin_d5       = Y7_GPIO_NUM; // Menghubungkan data kamera bit 5
  config.pin_d6       = Y8_GPIO_NUM; // Menghubungkan data kamera bit 6
  config.pin_d7       = Y9_GPIO_NUM; // Menghubungkan data kamera bit 7
  config.pin_xclk     = XCLK_GPIO_NUM; // Mengatur pin clock kamera
  config.pin_pclk     = PCLK_GPIO_NUM; // Mengatur pin clock pembacaan gambar
  config.pin_vsync    = VSYNC_GPIO_NUM; // Mengatur pin sinkronisasi vertikal
  config.pin_href     = HREF_GPIO_NUM; // Mengatur pin penanda data gambar
  config.pin_sccb_sda = SIOD_GPIO_NUM; // Mengatur pin data komunikasi sensor
  config.pin_sccb_scl = SIOC_GPIO_NUM; // Mengatur pin clock komunikasi sensor
  config.pin_pwdn     = PWDN_GPIO_NUM; // Mengatur pin daya kamera
  config.pin_reset    = RESET_GPIO_NUM; // Mengatur pin reset kamera
  config.xclk_freq_hz = 16000000; // Mengatur frekuensi clock kamera sebesar 16 MHz
  config.pixel_format = PIXFORMAT_JPEG; // Menggunakan format gambar JPEG
  config.grab_mode    = CAMERA_GRAB_WHEN_EMPTY; // Mengambil gambar saat buffer tersedia

  if (psramFound()) { // Memeriksa apakah ESP32 memiliki memori tambahan PSRAM
    config.frame_size   = FRAMESIZE_CIF; // Mengatur resolusi gambar CIF
    config.jpeg_quality = 15; // Mengatur kualitas gambar JPEG
    config.fb_count     = 2; // Menggunakan dua buffer gambar
  } else { // Jika PSRAM tidak ditemukan
    config.frame_size   = FRAMESIZE_QVGA; // Menggunakan resolusi QVGA yang lebih kecil
    config.jpeg_quality = 16; // Mengatur kualitas gambar JPEG
    config.fb_count     = 1; // Menggunakan satu buffer gambar
  }

  esp_err_t err = esp_camera_init(&config); // Memulai kamera dengan konfigurasi yang dibuat
  if (err != ESP_OK) { // Memeriksa apakah kamera berhasil dinyalakan
    Serial.printf("[GAGAL] Inisialisasi kamera error: 0x%x\n", err); // Menampilkan pesan kesalahan pada Serial Monitor
    return; // Menghentikan setup jika kamera gagal diinisialisasi
  }

  // ---------- Pengaturan sensor OV2640 ----------
  sensor_t *s = esp_camera_sensor_get(); // Mengambil pengaturan sensor kamera
  if (s != NULL) { // Memeriksa apakah sensor berhasil ditemukan
    s->set_brightness(s, 1); // Menaikkan tingkat kecerahan gambar
    s->set_contrast(s, 0); // Mengatur kontras pada nilai normal
    s->set_saturation(s, 0); // Mengatur tingkat warna pada nilai normal
    s->set_whitebal(s, 1); // Mengaktifkan pengaturan keseimbangan warna putih
    s->set_awb_gain(s, 1); // Mengaktifkan penguatan white balance otomatis
    s->set_exposure_ctrl(s, 1); // Mengaktifkan pengaturan cahaya otomatis
    s->set_aec2(s, 1); // Mengaktifkan pengaturan eksposur tambahan
    s->set_ae_level(s, 1); // Menaikkan tingkat eksposur sedikit
    s->set_gain_ctrl(s, 1); // Mengaktifkan pengaturan gain otomatis
    s->set_gainceiling(s, (gainceiling_t)6); // Membatasi tingkat penguatan sensor
  }

  // ---------- Menstabilkan kamera ----------
  for (int i = 0; i < 3; i++) { // Mengulang proses sebanyak tiga kali
    camera_fb_t *fb = esp_camera_fb_get(); // Mengambil gambar dari kamera
    if (fb) esp_camera_fb_return(fb); // Mengembalikan buffer jika gambar berhasil diambil
    delay(50); // Memberikan jeda 50 milidetik
  }

  // ---------- Pengaturan WiFi ----------
  WiFi.mode(WIFI_AP); // Mengatur ESP32-CAM sebagai Access Point
  WiFi.softAP(ssid, password, 1, 0, 2); // Membuat WiFi dengan channel 1 dan maksimal 2 perangkat
  WiFi.setSleep(false); // Menonaktifkan mode hemat daya WiFi
  WiFi.setTxPower(WIFI_POWER_15dBm); // Mengatur daya pancar WiFi sebesar 15 dBm

  mulaiServerKamera(); // Menjalankan server halaman web dan video
}

void loop() { // Fungsi yang berjalan terus-menerus setelah setup
  delay(1000); // Memberikan jeda satu detik karena proses ditangani oleh server
}