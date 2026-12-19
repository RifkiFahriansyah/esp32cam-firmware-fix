
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>

#include "esp_camera.h"
#include "img_converters.h"
#include "esp_system.h"

#include "mbedtls/base64.h"
#include "mbedtls/sha1.h"

#include "freertos/FreeRTOS.h"
#include "freertos/timers.h"
#include "freertos/semphr.h"

// ==========================================
// KONFIGURASI WIFI
// ==========================================

#ifdef SMARTBELL_LAN
#include "lan_config.h"
using CameraClient = WiFiClient;
#else
using CameraClient = WiFiClientSecure;
const char *WIFI_SSID = "Fahri Ganteng";
const char *WIFI_PASSWORD = "Halohalobandung";

// ==========================================
// KONFIGURASI SMARTBELL WEB
// ==========================================

const char *SERVER_URL = "https://live.fahriganteng.my.id";

// ==========================================
// KONFIGURASI SMARTBELL LIVE
// ==========================================

const char *HOST = "live-relay.fahriganteng.my.id";
const int PORT = 443;


// ==========================================
// AUTENTIKASI DEVICE
// ==========================================

const char *DEVICE_ID = "smartbell-001";
const char *DEVICE_API_KEY = "e3179553b8f0fe2e8e91e4a246835cca10430feba4f01f44b38f70ab77037a6a";
#endif
const char *PATH = "/ws/camera";

// ==========================================
// KONFIGURASI BUTTON DAN BUZZER
// ==========================================

const int PIN_BUTTON = 12;
const int PIN_BUZZER = 13;

const unsigned long DURASI_BUZZER = 3000;
const unsigned long JEDA_DEBOUNCE = 50;

// ==========================================
// KONFIGURASI STREAMING DAN HEARTBEAT
// ==========================================

#ifdef SMARTBELL_LAN
constexpr unsigned int TARGET_STREAM_FPS = 30;
#else
constexpr unsigned int TARGET_STREAM_FPS = 2;
#endif
constexpr unsigned long JEDA_FRAME_US = 1000000UL / TARGET_STREAM_FPS;
const unsigned long JEDA_RECONNECT = 5000;
const unsigned long JEDA_PING = 15000;
const unsigned long TIMEOUT_PONG = 10000;
const unsigned long JEDA_HEARTBEAT = 30000;

const size_t MAX_FRAME_SIZE = 262144;

// ==========================================
// VARIABEL GLOBAL
// ==========================================

unsigned long waktuFrame = 0;
unsigned long waktuReconnect = 0;
unsigned long waktuPing = 0;
unsigned long waktuHeartbeat = 0;
unsigned long waktuDebounce = 0;

unsigned long jumlahFrame = 0;
unsigned long jumlahTekan = 0;

int kondisiButtonTerakhir = HIGH;
int kondisiButtonStabil = HIGH;

bool kameraSiap = false;
bool liveTerhubung = false;
bool menungguPong = false;

CameraClient client;
struct Photo
{
    uint8_t *data;
    size_t size;
};

SemaphoreHandle_t photoRequests = nullptr;
QueueHandle_t photoUploads = nullptr;
bool photosReady = false;

TimerHandle_t timerBuzzer = nullptr;

// ==========================================
// INISIALISASI KAMERA AI THINKER
// ==========================================

bool inisialisasiKamera()
{
    camera_config_t config = {};

    config.ledc_channel = LEDC_CHANNEL_0;
    config.ledc_timer = LEDC_TIMER_0;

    config.pin_d0 = 5;
    config.pin_d1 = 18;
    config.pin_d2 = 19;
    config.pin_d3 = 21;
    config.pin_d4 = 36;
    config.pin_d5 = 39;
    config.pin_d6 = 34;
    config.pin_d7 = 35;

    config.pin_xclk = 0;
    config.pin_pclk = 22;
    config.pin_vsync = 25;
    config.pin_href = 23;

    config.pin_sccb_sda = 26;
    config.pin_sccb_scl = 27;

    config.pin_pwdn = 32;
    config.pin_reset = -1;

    config.xclk_freq_hz = 20000000;

    config.pixel_format = PIXFORMAT_RGB565;
    config.frame_size = FRAMESIZE_QVGA;

    config.jpeg_quality = 12;
    config.fb_count = 1;

    config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;

    config.fb_location = psramFound()
        ? CAMERA_FB_IN_PSRAM
        : CAMERA_FB_IN_DRAM;

    if (psramFound())
    {
        Serial.printf(
            "[CAMERA] PSRAM: %u bytes\n",
            (unsigned int)ESP.getPsramSize()
        );
    }

    esp_err_t hasil = esp_camera_init(&config);

    if (hasil != ESP_OK)
    {
        Serial.printf(
            "[CAMERA] Kamera gagal: 0x%x\n",
            hasil
        );

        return false;
    }

    Serial.println("[CAMERA] Kamera berhasil!");
    Serial.println("[CAMERA] Resolusi: 320 x 240");
    Serial.println("[CAMERA] Format: RGB565");

    return true;
}

// ==========================================
// KONEKSI WIFI
// ==========================================

void hubungkanWiFi()
{
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);

    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    Serial.print("Menghubungkan ke WiFi");

    unsigned long mulai = millis();

    while (
        WiFi.status() != WL_CONNECTED &&
        millis() - mulai < 20000
    )
    {
        delay(500);
        Serial.print(".");
    }

    Serial.println();

    if (WiFi.status() == WL_CONNECTED)
    {
        Serial.println("WiFi berhasil terhubung!");

        Serial.print("IP ESP32-CAM: ");
        Serial.println(WiFi.localIP());

        Serial.printf(
            "Kekuatan sinyal: %d dBm\n",
            WiFi.RSSI()
        );
    }
    else
    {
        Serial.println("WiFi belum terhubung");
    }
}

// ==========================================
// KONTROL BUZZER
// ==========================================

void matikanBuzzer(TimerHandle_t timer)
{
    digitalWrite(PIN_BUZZER, LOW);

    Serial.println("[BUZZER] Buzzer mati");
}

void nyalakanBuzzer()
{
    if (timerBuzzer == nullptr)
    {
        Serial.println("[BUZZER] Timer tidak tersedia");
        return;
    }

    digitalWrite(PIN_BUZZER, HIGH);

    if (xTimerReset(timerBuzzer, 0) != pdPASS)
    {
        digitalWrite(PIN_BUZZER, LOW);

        Serial.println("[BUZZER] Timer gagal");

        return;
    }

    Serial.println("[BUZZER] Menyala selama 3 detik");
}

// ==========================================
// ENCODE BASE64
// ==========================================

String encodeBase64(
    const uint8_t *data,
    size_t panjang
)
{
    unsigned char output[128] = {};
    size_t outputLength = 0;

    int hasil = mbedtls_base64_encode(
        output,
        sizeof(output),
        &outputLength,
        data,
        panjang
    );

    if (hasil != 0)
    {
        return "";
    }

    return String((const char *)output);
}

// ==========================================
// MEMBUAT WEBSOCKET KEY
// ==========================================

String buatWebSocketKey()
{
    uint8_t nonce[16];

    esp_fill_random(nonce, sizeof(nonce));

    return encodeBase64(
        nonce,
        sizeof(nonce)
    );
}

// ==========================================
// VALIDASI SEC-WEBSOCKET-ACCEPT
// ==========================================

String buatExpectedAccept(const String &key)
{
    String gabungan =
        key +
        "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

    unsigned char hash[20];

    int hasil = mbedtls_sha1(
        (const unsigned char *)gabungan.c_str(),
        gabungan.length(),
        hash
    );

    if (hasil != 0)
    {
        return "";
    }

    return encodeBase64(hash, sizeof(hash));
}

// ==========================================
// MENUTUP KONEKSI WEBSOCKET
// ==========================================

void tutupWebSocket()
{
    client.stop();

    liveTerhubung = false;
    menungguPong = false;

    waktuReconnect = millis();

    Serial.println("[WSS] Koneksi ditutup");
}

// ==========================================
// MENULIS DATA KE TLS
// ==========================================

bool tulisSemua(
    const uint8_t *data,
    size_t panjang
)
{
    size_t terkirim = 0;
    unsigned long mulai = millis();

    while (terkirim < panjang)
    {
        if (!client.connected())
        {
            return false;
        }

        if (millis() - mulai >= 5000)
        {
            return false;
        }

        size_t hasil = client.write(
            data + terkirim,
            panjang - terkirim
        );

        if (hasil > 0)
        {
            terkirim += hasil;
        }
        else
        {
            delay(1);
        }
    }

    return true;
}

// ==========================================
// MEMBACA HEADER HTTP
// ==========================================

bool bacaBarisHTTP(String &baris)
{
    baris = "";

    unsigned long mulai = millis();

    while (millis() - mulai < 5000)
    {
        if (client.available())
        {
            int karakter = client.read();

            if (karakter == '\n')
            {
                baris.trim();

                return true;
            }

            if (karakter >= 0)
            {
                baris += (char)karakter;
            }

            if (baris.length() > 4096)
            {
                return false;
            }
        }
        else
        {
            if (!client.connected())
            {
                return false;
            }

            delay(1);
        }
    }

    return false;
}

// ==========================================
// HANDSHAKE WEBSOCKET SECURE
// ==========================================

bool hubungkanWebSocket()
{
    if (WiFi.status() != WL_CONNECTED)
    {
        return false;
    }

    client.stop();

    liveTerhubung = false;
    menungguPong = false;

    Serial.println();
    Serial.println("[WSS] Menghubungkan ke server...");

    Serial.printf(
        "[WS] Server: %s:%d%s\n",
        HOST, PORT,
        PATH
    );

    // Verifikasi sertifikat dinonaktifkan
    // sementara untuk pengujian.
#ifndef SMARTBELL_LAN
    client.setInsecure();

    client.setHandshakeTimeout(15);
#endif
    client.setTimeout(5000);

    unsigned long mulai = millis();

    if (!client.connect(HOST, PORT))
    {
#ifndef SMARTBELL_LAN
        char pesanError[160] = {};

        client.lastError(
            pesanError,
            sizeof(pesanError)
        );

        Serial.println("[TLS] Koneksi gagal");
        Serial.println(pesanError);
#else
        Serial.println("[WS] Koneksi gagal");
#endif

        tutupWebSocket();

        return false;
    }

    Serial.printf(
        "[TLS] Berhasil dalam %lu ms\n",
        millis() - mulai
    );

    String key = buatWebSocketKey();
    String expectedAccept = buatExpectedAccept(key);

    if (
        key.length() == 0 ||
        expectedAccept.length() == 0
    )
    {
        tutupWebSocket();

        return false;
    }

    String request = "";

    request += "GET ";
    request += PATH;
    request += " HTTP/1.1\r\n";

    request += "Host: ";
    request += HOST;
#ifdef SMARTBELL_LAN
    request += ":";
    request += String(PORT);
#endif
    request += "\r\n";

    request += "Upgrade: websocket\r\n";
    request += "Connection: Upgrade\r\n";
    request += "Sec-WebSocket-Version: 13\r\n";

    request += "Sec-WebSocket-Key: ";
    request += key;
    request += "\r\n";

    request += "X-Device-ID: ";
    request += DEVICE_ID;
    request += "\r\n";

    request += "X-API-Key: ";
    request += DEVICE_API_KEY;
    request += "\r\n\r\n";

    if (!tulisSemua(
        (const uint8_t *)request.c_str(),
        request.length()
    ))
    {
        tutupWebSocket();

        return false;
    }

    String statusLine;

    if (!bacaBarisHTTP(statusLine))
    {
        Serial.println("[WSS] Response timeout");

        tutupWebSocket();

        return false;
    }

    Serial.print("[WSS] Response: ");
    Serial.println(statusLine);

    if (!statusLine.startsWith("HTTP/1.1 101 "))
    {
        Serial.println("[WSS] Upgrade ditolak");

        tutupWebSocket();

        return false;
    }

    String receivedAccept = "";

    bool upgradeValid = false;
    bool connectionValid = false;
    bool headerSelesai = false;
    bool extensionValid = true;

    for (int i = 0; i < 64; i++)
    {
        String line;

        if (!bacaBarisHTTP(line))
        {
            break;
        }

        if (line.length() == 0)
        {
            headerSelesai = true;

            break;
        }

        int posisi = line.indexOf(':');

        if (posisi < 0)
        {
            continue;
        }

        String nama = line.substring(0, posisi);
        String nilai = line.substring(posisi + 1);

        nama.trim();
        nama.toLowerCase();

        nilai.trim();

        if (nama == "sec-websocket-accept")
        {
            receivedAccept = nilai;
        }
        else if (nama == "upgrade")
        {
            nilai.toLowerCase();

            upgradeValid = nilai == "websocket";
        }
        else if (nama == "connection")
        {
            nilai.toLowerCase();

            nilai.replace(" ", "");
            nilai.replace("\t", "");

            connectionValid =
                ("," + nilai + ",").indexOf(
                    ",upgrade,"
                ) >= 0;
        }
        else if (nama == "sec-websocket-extensions")
        {
            extensionValid = false;
        }
        else if (nama == "sec-websocket-protocol")
        {
            extensionValid = false;
        }
    }

    if (
        !headerSelesai ||
        !upgradeValid ||
        !connectionValid ||
        !extensionValid ||
        receivedAccept != expectedAccept
    )
    {
        Serial.println("[WSS] Handshake tidak valid");

        tutupWebSocket();

        return false;
    }

    liveTerhubung = true;

    jumlahFrame = 0;
    waktuFrame = micros();
    waktuPing = millis();

    Serial.println("[WSS] Handshake valid!");
    Serial.println("[WSS] BERHASIL TERHUBUNG!");

    Serial.printf(
        "[WSS] Free heap: %u bytes\n",
        (unsigned int)ESP.getFreeHeap()
    );

    return true;
}

// ==========================================
// MENGIRIM WEBSOCKET FRAME
// ==========================================

bool kirimWebSocketFrame(
    uint8_t opcode,
    const uint8_t *payload,
    size_t panjang
)
{
    if (!liveTerhubung || !client.connected())
    {
        return false;
    }

    if (panjang > MAX_FRAME_SIZE)
    {
        return false;
    }

    if (opcode >= 0x08 && panjang > 125)
    {
        return false;
    }

    uint8_t header[14];
    size_t headerLength = 0;

    // FIN = 1
    header[headerLength++] = 0x80 | opcode;

    // Client WebSocket wajib menggunakan masking.
    if (panjang <= 125)
    {
        header[headerLength++] =
            0x80 | (uint8_t)panjang;
    }
    else if (panjang <= 65535)
    {
        header[headerLength++] = 0x80 | 126;

        header[headerLength++] =
            (panjang >> 8) & 0xFF;

        header[headerLength++] =
            panjang & 0xFF;
    }
    else
    {
        header[headerLength++] = 0x80 | 127;

        uint64_t panjang64 = panjang;

        for (int i = 7; i >= 0; i--)
        {
            header[headerLength++] =
                (panjang64 >> (i * 8)) & 0xFF;
        }
    }

    // Masking key acak.
    uint8_t mask[4];

    esp_fill_random(mask, sizeof(mask));

    for (int i = 0; i < 4; i++)
    {
        header[headerLength++] = mask[i];
    }

    if (!tulisSemua(header, headerLength))
    {
        return false;
    }

    // Pengiriman bertahap agar hemat RAM.
    uint8_t buffer[1024];

    size_t offset = 0;

    while (offset < panjang)
    {
        size_t chunk = panjang - offset;

        if (chunk > sizeof(buffer))
        {
            chunk = sizeof(buffer);
        }

        for (size_t i = 0; i < chunk; i++)
        {
            buffer[i] =
                payload[offset + i] ^
                mask[(offset + i) % 4];
        }

        if (!tulisSemua(buffer, chunk))
        {
            return false;
        }

        offset += chunk;
    }

    return true;
}

// ==========================================
// MEMBACA DATA WEBSOCKET
// ==========================================

bool bacaData(
    uint8_t *buffer,
    size_t panjang
)
{
    size_t diterima = 0;

    unsigned long mulai = millis();

    while (diterima < panjang)
    {
        if (millis() - mulai >= 2000)
        {
            return false;
        }

        if (client.available())
        {
            int hasil = client.read(
                buffer + diterima,
                panjang - diterima
            );

            if (hasil > 0)
            {
                diterima += hasil;
            }
        }
        else
        {
            if (!client.connected())
            {
                return false;
            }

            delay(1);
        }
    }

    return true;
}

// ==========================================
// MEMPROSES FRAME DARI SERVER
// ==========================================

void prosesWebSocket()
{
    if (!liveTerhubung)
    {
        return;
    }

    if (!client.connected())
    {
        tutupWebSocket();

        return;
    }

    while (client.available() > 0)
    {
        uint8_t header[2];

        if (!bacaData(header, 2))
        {
            tutupWebSocket();

            return;
        }

        bool fin = (header[0] & 0x80) != 0;

        uint8_t opcode = header[0] & 0x0F;

        bool masked = (header[1] & 0x80) != 0;

        uint64_t panjang = header[1] & 0x7F;

        if (masked || (header[0] & 0x70))
        {
            Serial.println("[WSS] Frame server tidak valid");

            tutupWebSocket();

            return;
        }

        if (
            opcode != 0x08 &&
            opcode != 0x09 &&
            opcode != 0x0A
        )
        {
            Serial.println("[WSS] Opcode tidak didukung");

            tutupWebSocket();

            return;
        }

        if (!fin || panjang > 125)
        {
            tutupWebSocket();

            return;
        }

        uint8_t payload[125];

        if (
            panjang > 0 &&
            !bacaData(payload, (size_t)panjang)
        )
        {
            tutupWebSocket();

            return;
        }

        // CLOSE
        if (opcode == 0x08)
        {
            Serial.println("[WSS] Server meminta close");

            if (panjang >= 2)
            {
                uint16_t closeCode =
                    ((uint16_t)payload[0] << 8) |
                    payload[1];

                Serial.printf(
                    "[WSS] Close code: %u\n",
                    closeCode
                );
            }

            if (panjang != 1)
            {
                kirimWebSocketFrame(
                    0x08,
                    payload,
                    (size_t)panjang
                );
            }

            tutupWebSocket();

            return;
        }

        // PING
        if (opcode == 0x09)
        {
            Serial.println("[WSS] Ping diterima");

            bool berhasil = kirimWebSocketFrame(
                0x0A,
                payload,
                (size_t)panjang
            );

            if (!berhasil)
            {
                tutupWebSocket();

                return;
            }

            Serial.println("[WSS] Pong dikirim");
        }

        // PONG
        if (opcode == 0x0A)
        {
            if (panjang == 0)
            {
                menungguPong = false;
            }

            Serial.println("[WSS] Pong diterima");
        }
    }
}

// ==========================================
// PING/PONG WEBSOCKET
// ==========================================

void jalankanPing()
{
    if (!liveTerhubung)
    {
        return;
    }

    unsigned long sekarang = millis();

    if (menungguPong)
    {
        if (sekarang - waktuPing >= TIMEOUT_PONG)
        {
            Serial.println("[WSS] Pong timeout");

            tutupWebSocket();
        }

        return;
    }

    if (sekarang - waktuPing >= JEDA_PING)
    {
        bool berhasil = kirimWebSocketFrame(
            0x09,
            nullptr,
            0
        );

        if (!berhasil)
        {
            tutupWebSocket();

            return;
        }

        waktuPing = millis();
        menungguPong = true;

        Serial.println("[WSS] Ping dikirim");
    }
}

// ==========================================
// CAPTURE DAN KONVERSI JPEG
// ==========================================

bool ambilJPEG(
    uint8_t **jpegBuffer,
    size_t *jpegLength
)
{
    *jpegBuffer = nullptr;
    *jpegLength = 0;

    camera_fb_t *foto = esp_camera_fb_get();

    if (!foto)
    {
        Serial.println("[CAMERA] Capture gagal");

        return false;
    }

    bool berhasil = frame2jpg(
        foto,
        80,
        jpegBuffer,
        jpegLength
    );

    esp_camera_fb_return(foto);

    if (
        !berhasil ||
        *jpegBuffer == nullptr ||
        *jpegLength == 0
    )
    {
        free(*jpegBuffer);

        *jpegBuffer = nullptr;
        *jpegLength = 0;

        Serial.println("[CAMERA] Konversi gagal");

        return false;
    }

    return true;
}

// ==========================================
// MENGIRIM FRAME LIVE STREAMING
// ==========================================

void kirimFrameLive()
{
    if (!liveTerhubung)
    {
        return;
    }

    uint8_t *jpegBuffer = nullptr;
    size_t jpegLength = 0;

    if (!ambilJPEG(&jpegBuffer, &jpegLength))
    {
        return;
    }

    if (jpegLength > MAX_FRAME_SIZE)
    {
        Serial.println("[LIVE] Frame terlalu besar");

        free(jpegBuffer);

        return;
    }

    unsigned long mulai = millis();

    bool berhasil = kirimWebSocketFrame(
        0x02,
        jpegBuffer,
        jpegLength
    );

    free(jpegBuffer);

    if (!berhasil)
    {
        Serial.println("[LIVE] Pengiriman gagal");

        tutupWebSocket();

        return;
    }

    jumlahFrame++;

    Serial.printf(
        "[LIVE] Frame #%lu | JPEG: %u bytes | "
        "Kirim: %lu ms | Heap: %u bytes\n",
        jumlahFrame,
        (unsigned int)jpegLength,
        millis() - mulai,
        (unsigned int)ESP.getFreeHeap()
    );
}

// ==========================================
// MENJALANKAN LIVE STREAMING
// ==========================================

void jalankanLiveStreaming()
{
    if (WiFi.status() != WL_CONNECTED)
    {
        if (liveTerhubung)
        {
            tutupWebSocket();
        }

        return;
    }

    if (!liveTerhubung)
    {
        if (
            millis() - waktuReconnect >=
            JEDA_RECONNECT
        )
        {
            hubungkanWebSocket();

            waktuReconnect = millis();
        }

        return;
    }

    prosesWebSocket();

    if (!liveTerhubung)
    {
        return;
    }

    jalankanPing();

    if (!liveTerhubung)
    {
        return;
    }

    if (micros() - waktuFrame >= JEDA_FRAME_US)
    {
        waktuFrame = micros();

        kirimFrameLive();
    }
}

// ==========================================
// UPLOAD FOTO KE SMARTBELL WEB
// ==========================================

bool kirimFoto(
    uint8_t *jpegBuffer,
    size_t jpegLength
)
{
    if (WiFi.status() != WL_CONNECTED)
    {
        Serial.println("[UPLOAD] WiFi tidak terhubung");

        return false;
    }

    // Client terpisah dari koneksi WebSocket.
    CameraClient uploadClient;
    HTTPClient http;

#ifndef SMARTBELL_LAN
    uploadClient.setInsecure();
    uploadClient.setHandshakeTimeout(10);
#endif

    String alamatUpload =
        String(SERVER_URL) + "/api/upload";

    Serial.println("[UPLOAD] Mengirim foto...");

    if (!http.begin(uploadClient, alamatUpload))
    {
        Serial.println("[UPLOAD] HTTP begin gagal");

        return false;
    }

    http.setConnectTimeout(3000);
    http.setTimeout(5000);

    http.addHeader(
        "Content-Type",
        "image/jpeg"
    );

    http.addHeader("X-Device-ID", DEVICE_ID);
    http.addHeader("X-API-Key", DEVICE_API_KEY);

    unsigned long mulai = millis();

    int responseCode = http.POST(
        jpegBuffer,
        jpegLength
    );

    Serial.printf(
        "[UPLOAD] HTTP Response: %d\n",
        responseCode
    );

    Serial.printf(
        "[UPLOAD] Durasi: %lu ms\n",
        millis() - mulai
    );

    bool berhasil = responseCode == 201;

    if (berhasil)
    {
        Serial.println("[UPLOAD] FOTO BERHASIL DIKIRIM!");
    }
    else
    {
        Serial.println("[UPLOAD] Foto gagal dikirim");

        if (responseCode < 0)
        {
            Serial.println(
                HTTPClient::errorToString(responseCode)
            );
        }
    }

    http.end();
    uploadClient.stop();

    return berhasil;
}

// ==========================================
// CAPTURE FOTO SAAT BUTTON DITEKAN
// ==========================================

void photoTask(void *)
{
    for (;;)
    {
        xSemaphoreTake(photoRequests, portMAX_DELAY);
        Photo photo{};
        // The single camera framebuffer is returned after encoding in ambilJPEG.
        if (!ambilJPEG(&photo.data, &photo.size))
        {
            Serial.println("[CAPTURE] Kamera gagal menjepret");
            continue;
        }

        if (xQueueSend(photoUploads, &photo, 0) != pdTRUE)
        {
            free(photo.data);
            Serial.println("[CAPTURE] Antrean upload penuh");
        }
    }
}

// ==========================================
// HEARTBEAT SMARTBELL WEB
// ==========================================

void kirimHeartbeat()
{
    if (WiFi.status() != WL_CONNECTED)
    {
        Serial.println("[HEARTBEAT] WiFi tidak terhubung");

        return;
    }

    // Client terpisah dari koneksi WebSocket.
    CameraClient heartbeatClient;
    HTTPClient http;

#ifndef SMARTBELL_LAN
    heartbeatClient.setInsecure();
    heartbeatClient.setHandshakeTimeout(10);
#endif

    String alamatHeartbeat =
        String(SERVER_URL) + "/api/heartbeat";

    if (!http.begin(heartbeatClient, alamatHeartbeat))
    {
        Serial.println("[HEARTBEAT] HTTP begin gagal");

        return;
    }

    http.setConnectTimeout(3000);
    http.setTimeout(5000);

    http.addHeader(
        "Content-Type",
        "application/json"
    );

    http.addHeader("X-Device-ID", DEVICE_ID);
    http.addHeader("X-API-Key", DEVICE_API_KEY);

    String payload =
        "{\"device_id\":\"" +
        String(DEVICE_ID) +
        "\"}";

    int responseCode = http.POST(payload);

    if (responseCode >= 200 && responseCode < 300)
    {
        Serial.println("[HEARTBEAT] Berhasil dikirim");
    }
    else
    {
        Serial.printf(
            "[HEARTBEAT] Gagal: %d\n",
            responseCode
        );

        if (responseCode < 0)
        {
            Serial.println(
                HTTPClient::errorToString(responseCode)
            );
        }
    }

    http.end();
    heartbeatClient.stop();
}

// ==========================================
// MEMBACA PUSH BUTTON
// ==========================================

void bacaButton()
{
    int kondisiSekarang = digitalRead(PIN_BUTTON);

    if (kondisiSekarang != kondisiButtonTerakhir)
    {
        waktuDebounce = millis();
    }

    if (millis() - waktuDebounce >= JEDA_DEBOUNCE)
    {
        if (kondisiSekarang != kondisiButtonStabil)
        {
            kondisiButtonStabil = kondisiSekarang;

            if (kondisiButtonStabil == LOW)
            {
                jumlahTekan++;

                Serial.println();
                Serial.println("============================");
                Serial.println("BUTTON DITEKAN!");

                Serial.printf(
                    "Jumlah tekan: %lu\n",
                    jumlahTekan
                );

                // Buzzer berjalan menggunakan timer.
                nyalakanBuzzer();

                // Capture dan upload foto.
                if (photosReady)
                {
                    if (xSemaphoreGive(photoRequests) != pdTRUE)
                        Serial.println("[CAPTURE] Antrean tombol penuh");
                }
                else
                {
                    Serial.println("[CAMERA] Kamera belum siap");
                }

                Serial.println("============================");
            }
            else
            {
                Serial.println("Button dilepas");
            }
        }
    }

    kondisiButtonTerakhir = kondisiSekarang;
}

// ==========================================
// SETUP
// ==========================================

void networkTask(void *)
{
    // Menghubungkan ke WiFi.
    hubungkanWiFi();

    if (WiFi.status() == WL_CONNECTED)
    {
        // Heartbeat pertama.
        kirimHeartbeat();

        // Memulai live streaming.
        if (kameraSiap)
        {
            hubungkanWebSocket();
        }
    }

    waktuHeartbeat = millis();
    waktuReconnect = millis();

    for (;;)
    {
        Photo photo{};
        if (photoUploads && xQueueReceive(photoUploads, &photo, 0) == pdTRUE)
        {
            kirimFoto(photo.data, photo.size);
            free(photo.data);
        }
        if (kameraSiap) jalankanLiveStreaming();
        if (millis() - waktuHeartbeat >= JEDA_HEARTBEAT)
        {
            waktuHeartbeat = millis();
            kirimHeartbeat();
        }
        delay(1);
    }
}

void setup()
{
    Serial.begin(115200);

    delay(1000);

    Serial.println();
    Serial.println("============================");
    Serial.println("SMARTBELL ESP32-CAM");
    Serial.println("FULL SYSTEM");
    Serial.println("============================");

    // Inisialisasi button.
    pinMode(PIN_BUTTON, INPUT_PULLUP);

    // Inisialisasi buzzer.
    pinMode(PIN_BUZZER, OUTPUT);

    digitalWrite(PIN_BUZZER, LOW);

    // Timer buzzer 3 detik.
    timerBuzzer = xTimerCreate(
        "TimerBuzzer",
        pdMS_TO_TICKS(DURASI_BUZZER),
        pdFALSE,
        nullptr,
        matikanBuzzer
    );

    if (timerBuzzer == nullptr)
    {
        Serial.println("[BUZZER] Gagal membuat timer");
    }
    else
    {
        Serial.println("[BUZZER] Timer berhasil dibuat");
    }

    // Inisialisasi kamera.
    kameraSiap = inisialisasiKamera();

    if (!kameraSiap)
    {
        Serial.println("[CAMERA] Kamera gagal diinisialisasi");
    }

    photoUploads = xQueueCreate(2, sizeof(Photo));
    photoRequests = xSemaphoreCreateCounting(2, 0);
    if (xTaskCreate(networkTask, "smartbell-net", 12288, nullptr, 1, nullptr) != pdPASS)
    {
        Serial.println("[NETWORK] Gagal membuat task");
    }
    else if (kameraSiap && photoUploads && photoRequests)
    {
        photosReady = xTaskCreate(photoTask, "doorbell-photo", 8192, nullptr, 2, nullptr) == pdPASS;
    }
    if (!photosReady) Serial.println("[CAPTURE] Task foto tidak tersedia");

    Serial.println("============================");
    Serial.println("SMARTBELL SIAP DIGUNAKAN!");
    Serial.println("============================");
}

// ==========================================
// LOOP
// ==========================================

void loop()
{
    bacaButton();
    delay(5);
}
