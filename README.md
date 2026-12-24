# Sistem Pemantauan Kualitas Udara dan Kebocoran Gas Cerdas Menggunakan ESP32 dan FreeRTOS

Prototipe berbasis ESP32 yang memantau gas (sensor MQ), suhu, dan kelembapan (DHT22), lalu mengatur kipas exhaust dan buzzer. Data tampil di OLED dan Serial Monitor.

## Fitur
- Mode **AUTO**: kecepatan kipas mengikuti suhu dan kadar gas
- Mode **MANUAL**: kecepatan kipas 0–100% lewat Serial
- Ambang suhu dan gas dapat diubah saat berjalan
- Alarm: mati (<50%), berkedip (50–75%), menyala terus (>75%)
- Multitasking FreeRTOS pada dua core

## Komponen
ESP32 DevKit, sensor MQ (mis. MQ-2), DHT22, OLED 128x64 I2C (SH1106), driver L298N, kipas DC, buzzer aktif, resistor pembagi tegangan, catu daya.

## Wiring
| Komponen | Pin ESP32 |
|---|---|
| MQ AO (lewat pembagi tegangan, maks. 3,3 V) | GPIO34 |
| DHT22 OUT | GPIO4 |
| L298N ENA (lepas jumper ENA) | GPIO25 |
| L298N IN1 / IN2 | GPIO26 / GPIO27 |
| Buzzer (+) | GPIO33 |
| OLED SDA / SCL | GPIO21 / GPIO22 |

Semua GND harus tersambung menjadi satu.

## Arsitektur FreeRTOS
| Task | Core | Prioritas | Periode | Fungsi |
|---|---|---|---|---|
| TaskSensor | 1 | 2 | 2000 ms | Baca sensor, hitung kipas |
| TaskActuator | 1 | 3 | 50 ms | Kendali kipas dan buzzer |
| TaskDisplay | 0 | 1 | 250 ms | Tampilan OLED |
| TaskSerial | 0 | 2 | 20 ms | Terima perintah (queue) |

Data bersama dilindungi dengan `portMUX` (critical section).

## Logika AUTO
- Suhu ≥ ambang (default 35 °C): kipas 40%, naik sampai 100% pada ambang +10 °C
- Gas ≥ ambang (default ADC 2200): kipas 50%, naik sampai 100% pada ADC 3600
- Jika keduanya aktif, dipakai nilai terbesar

## Instalasi
1. Pasang Arduino IDE dan board **esp32 by Espressif** versi **3.x** (wajib, karena memakai `ledcAttach`).
2. Pasang library **U8g2**, **DHT sensor library**, dan **Adafruit Unified Sensor**.
3. Buka `esp32-smart-air-monitor/esp32-smart-air-monitor.ino`, pilih board, lalu upload.
4. Buka Serial Monitor pada 115200 baud dengan line ending *Newline*.

Jika memakai OLED SSD1306, ganti baris konstruktor `u8g2` di kode.

## Perintah Serial
| Perintah | Fungsi |
|---|---|
| `0`–`100` | Mode manual, atur kipas |
| `AUTO` | Kembali ke mode otomatis |
| `T:35.0` | Ubah ambang suhu |
| `G:1800` | Ubah ambang gas |

## Keterbatasan
- Nilai gas adalah ADC mentah, bukan ppm. Sensor perlu pemanasan dan kalibrasi.
- Pada mode manual, gas tidak mengubah kipas maupun alarm.
- Ini prototipe pembelajaran, **bukan** detektor gas bersertifikat. Kipas DC dan driver dapat memicu percikan, jadi jangan diuji di ruang berisi gas mudah terbakar.
