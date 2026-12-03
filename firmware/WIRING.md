# Wiring ARTA-C (CYD + ESP32-CAM)

## Daya

| Dari | Pin | Ke | Pin |
|---|---|---|---|
| USB-C | VBUS | TP4056 | `IN+` |
| USB-C | GND | TP4056 | `IN−` |
| LiPo | (+) | TP4056 | `B+` |
| LiPo | (−) | TP4056 | `B−` |
| TP4056 | `OUT+` | Saklar | kaki tengah |
| Saklar | kaki sisi | XL6009 | `IN+` |
| TP4056 | `OUT−` | XL6009 | `IN−` |
| XL6009 | `OUT+` | CYD P5 `VIN`, ESP32-CAM `5V`, merah ketiga servo, kapasitor 470 µF (+) | |
| XL6009 | `OUT−` | CYD P5 `GND`, CYD CN1 `GND`, ESP32-CAM `GND`, coklat ketiga servo, kapasitor 470 µF (−) | |

**Setel XL6009 ke 5,0 V dengan multimeter SEBELUM menyambung modul apa pun.**
Pasang kapasitor dekat percabangan servo dan ESP32-CAM.

## Sinyal

| Dari | Pin | Ke |
|---|---|---|
| CYD CN1 | `IO27` | Servo vertical (oranye) |
| CYD CN1 | `IO22` | Servo horizontal (oranye) |
| CYD P5 | `TX` (IO1) | Servo pelatuk (oranye) |
| ESP32-CAM | `GPIO13` | DHT22 `DATA` (+ 10 kΩ ke `3V3`) |
| ESP32-CAM | `GPIO15` | MAX30102 `SDA` |
| ESP32-CAM | `GPIO14` | MAX30102 `SCL` |
| ESP32-CAM | `GPIO2` | Buzzer aktif (+), (−) ke `GND` |
| ESP32-CAM | `3V3`, `GND` | DHT22 `VCC`/`GND`, MAX30102 `VIN`/`GND` |

## Catatan

- **IO1 (pelatuk)** mengeluarkan log boot dan dipakai upload USB, jadi servo bisa berkedut. Saat upload CYD lewat USB, cabut kabel sinyal pelatuk. Sketch CYD tidak boleh memakai `Serial`.
- Label header CYD berbeda antar papan (P1 atau P5). Ikuti tulisan `TX`/`VIN` di PCB.
- Buzzer yang menarik lebih dari ±12 mA perlu transistor (2N2222 + resistor basis 1 kΩ).
- MAX30102 tanpa pull-up di papannya perlu 4,7 kΩ ke 3V3 pada SDA dan SCL.
- Slot microSD ESP32-CAM tidak boleh dipakai.
- Bila ESP32-CAM gagal upload, lepas sementara kabel GPIO2 dan GPIO15.
