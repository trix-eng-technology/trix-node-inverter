# TRIX Node Inverter (TN-INV) v3 (ESP32-S3 / ESP32 WROOM / Heltec LoRa 32 V2)

ชื่อสินค้า TRIX Node Inverter รหัสรุ่น TN-INV อยู่ในตระกูล TRIX Node · รหัสภายใน (`FW_TYPE`, ชื่อ repo นี้, ชื่อไฟล์ release) ยังเป็น `deye-gateway` ห้ามเปลี่ยน เพราะ TRIX จับคู่ OTA กับเครื่องที่ติดตั้งแล้วด้วยรหัสนี้

Firmware ESP32-S3, ESP32 WROOM-32 รุ่นธรรมดา หรือ Heltec WiFi LoRa 32 V2 อ่านอินเวอร์เตอร์ไฮบริด Deye ผ่าน RS485 Modbus RTU แล้วส่งขึ้น **TRIX**
(`trix.technology`) ตามมาตรฐาน `trix-node/1` พร้อมหน้าเว็บในเครื่องและ MQTT สำรองสำหรับ Home Assistant

```
Deye inverter --RS485 Modbus RTU--> ESP32 --WiFi--> TRIX broker  trix/<site>/<device>/telemetry
                                         |                          + signed OTA จาก trix.technology
                                         +--> หน้าเว็บในเครื่อง  http://<ip>/  หรือ http://<device-id>.local/
                                         +--> broker ในบ้าน (ถ้าเปิด)  <topic>/status + HA discovery
```

ผู้ใช้ทั่วไปอ่าน [USER_MANUAL.md](USER_MANUAL.md)

## เปลี่ยนอะไรจาก v2

| เรื่อง | v2.x (ESP32 dev board) | v3 (ESP32-S3, ESP32 WROOM หรือ Heltec V2) |
|---|---|---|
| ที่เก็บค่าตั้ง | extEEPROM ภายนอก (I2C 0x50) | NVS ในตัวชิป namespace `deye` |
| MQTT หลัก | broker ที่กรอกเอง topic อิสระ | TRIX ผ่าน library `TrixNode` (provisioning URL, LWT, cmd/ack) |
| OTA | manifest จากเซิร์ฟเวอร์เดิม ไม่ตรวจลายเซ็น แยก firmware/filesystem | TRIX OTA ตรวจลายเซ็น Ed25519 + sha256 ไฟล์เดียว |
| หน้าเว็บ | LittleFS แยกต้องอัป `littlefs.bin` | ฝังใน firmware (gzip ราว 106 KB รวมภาพบ้าน) |
| อ่าน Modbus | ทีละ register ราว 45 frame ต่อรอบ, timeout 2 s ต่อ frame | อ่านเป็นบล็อก 2 frame ต่อรอบ (SG04LP1) timeout ตั้งได้ |
| ทิศทาง RS485 | สลับ DE ด้วยซอฟต์แวร์ | UART hardware RS485 (RTS) เป็นค่าเริ่มต้น |
| ล็อกอิน | cookie คงที่ = hash ของรหัส ไม่หมดอายุ รหัสเก็บ plaintext | session สุ่มใน RAM อายุ 7 วัน รหัสเก็บเป็น salted SHA-256 |
| ปลดล็อกการเขียน | สวิตช์ค้างข้ามรีบูต | admin unlock ต่อ session 15 นาที หายเมื่อรีบูต |
| WiFi | AP+STA, static IP | STA จาก portal ของ TrixNode (ใช้ DHCP reservation แทน static IP) |

ค่าที่ยังเข้ากันกับ v2: payload `<topic>/status` บน broker สำรองยังเป็นรูปแบบเดิมทุก key
และ HA discovery ใช้ `uniq_id` เดิม entity ใน Home Assistant จึงไม่หาย (ถ้าตั้ง Display name เหมือนเดิม)

ค่าตั้งของ v2 ย้ายมาอัตโนมัติไม่ได้ เพราะเปลี่ยนชิปและเลิกใช้ EEPROM ภายนอก ต้องตั้งใหม่ครั้งเดียว

## Hardware

| สัญญาณ | ESP32-S3 (`esp32s3`) | WROOM (`esp32`) | Heltec V2 (`heltec_v2`) | หมายเหตุ |
|---|---|---|---|---|
| RS485 RX (RO) | 17 | 16 | 23 | เปลี่ยนได้ในหน้า Modbus |
| RS485 TX (DI) | 18 | 17 | 17 | |
| RS485 DE/RE | 16 | 5 | 22 | -1 ถ้าโมดูลสลับทิศทางเอง |
| ปุ่มล้างค่า | 0 (BOOT) | 0 | 0 | กดค้าง 5 วินาทีขณะทำงาน = ล้างค่า TRIX/WiFi เปิด portal |
| LED สถานะ | ไม่มี | ไม่มี | 25 | ตั้งได้ในหน้า System |

ขาของ S3 ตรงกับบอร์ด gateway ESP32-S3-WROOM-1U ของ TRIX (ทดสอบกับอินเวอร์เตอร์จริง 2026-10-23) และ**ล็อกตายตัว** (`BOARD_PINS_FIXED` ใน env `esp32s3`) ค่าขาที่บันทึกไว้ใน NVS ถูกข้าม และหน้า Modbus ไม่มีช่องให้แก้ขา ส่วน Heltec V2 ย้ายขาเพราะขา 5 กับ 16 ของบอร์ดนี้ต่อกับ LoRa และจอ OLED อยู่

| ชิป | env | GPIO ที่ยอมให้ตั้ง | Partition |
|---|---|---|---|
| ESP32-S3 (8 MB ขึ้นไป) | `esp32s3` | 1-18 (ยกเว้น 3), 21, 38-42, 47, 48 | `partitions/ota_8mb.csv` NVS 80 KB, app0/app1 อย่างละ 3 MB, LittleFS 1.8 MB, coredump 64 KB |
| ESP32 WROOM-32 (4 MB) | `esp32` | 4, 5, 13, 14, 16-19, 21-23, 25-27, 32, 33 | `partitions/esp32_4mb.csv` NVS 80 KB, app0/app1 อย่างละ 1.5 MB, LittleFS 816 KB, coredump 64 KB |
| Heltec WiFi LoRa 32 V2 (8 MB) | `heltec_v2` | 17, 22, 23, 25, 32, 33 | `partitions/ota_8mb.csv` เหมือน S3 |

ขาที่ตัดออกคือขา strapping, UART0, SPI flash/PSRAM, USB (S3), ขา input-only 34-39 (WROOM, Heltec) และขาที่บอร์ด Heltec ต่อกับ SX1276, OLED, Vext และวัดแบตเตอรี่
บน Heltec ไม่ได้ใช้วิทยุ LoRa และจอ OLED (จอดับ เพราะ Vext ไม่ได้เปิด)
firmware WROOM ใช้ app slot ไป 78% (เหลือราว 340 KB สำหรับรุ่นต่อไป)
โมดูล WROVER ใช้ GPIO 16/17 กับ PSRAM ต้องย้ายขา RS485 ก่อน

## โครงโค้ด

```
esp32DEYE/
├── platformio.ini            env esp32s3, esp32 (WROOM), heltec_v2 + native (เทสต์บนเครื่อง)
├── partitions/              ota_8mb.csv, esp32_4mb.csv
├── lib/DeyeCore/src/         ส่วนที่ไม่พึ่ง Arduino เทสต์บน Mac ได้
│   ├── modbus_frame.*        สร้าง/ตรวจเฟรม Modbus RTU, CRC
│   ├── inverter_model.*      รุ่นอินเวอร์เตอร์, register map, บล็อกที่อ่าน, ตัวถอดค่า
│   └── payload.*             telemetry TRIX (flat) และ JSON แบบ v2 (nested)
├── src/
│   ├── main.cpp              ประกอบทุกส่วน + TrixNode + คำสั่งจาก TRIX + schedule
│   ├── app_config.*          ค่าตั้งใน NVS ขับด้วยตาราง field เดียว
│   ├── modbus_bus.*          UART1 + mutex + timeout
│   ├── poller.*              task อ่านอินเวอร์เตอร์ (core 1) + เขียนพร้อมอ่านยืนยัน
│   ├── inverter_settings.*   ตารางค่าที่เขียนได้, TOU, ตัวดู Q/PF
│   ├── energy.*              พลังงาน GEN port + ประวัติ 30 วัน/24 ชม. ใน NVS
│   ├── auth.*                hash รหัสผ่าน, session, admin unlock
│   ├── web_server.*          REST API + หน้าเว็บ
│   ├── local_mqtt.*          broker สำรอง + HA discovery
│   └── audit.*               audit log ใน LittleFS
├── web/                      index.html, app.js, style.css (ฝังลง firmware ตอน build)
├── scripts/embed_web.py      gzip web/ เป็น src/web_assets.gen.h
├── include/trix_ota_pubkey.h public key ของ TRIX (ไม่ commit ดูหัวข้อ Build)
└── test/test_core/           Unity: เฟรม, ตัวถอดค่าจากค่าจริง, ขนาด payload
```

TrixNode ไม่ได้คัดลอกมา PlatformIO ดึงจาก https://github.com/trix-eng-technology/trix-node (Apache-2.0)
ถ้าจะ build กับสำเนา TrixNode ในเครื่อง สร้างไฟล์ `local.ini` (ไม่เข้า git) แบบนี้

```ini
[trixnode]
lib = symlink:///path/to/trix-node
```

## Build

```bash
# ครั้งแรก (ถ้าจะใช้ OTA ของ TRIX): คัดลอก include/trix_ota_pubkey.example.h เป็น trix_ota_pubkey.h
# แล้วใส่ public key ที่ได้จาก TRIX

pio test -e native          # 16 เทสต์ ต้องผ่านก่อนปล่อยรุ่น
pio run                     # S3: ~/.pio-ws/deye-gateway/build/esp32s3/firmware.bin
pio run -e esp32            # WROOM: ~/.pio-ws/deye-gateway/build/esp32/firmware.bin
pio run -e heltec_v2        # Heltec V2: ~/.pio-ws/deye-gateway/build/heltec_v2/firmware.bin
pio run -t upload           # แฟลช S3 ผ่านสาย USB ครั้งแรก (บอร์ดอื่นเติม -e esp32 หรือ -e heltec_v2)
pio device monitor
```

build output อยู่ที่ `~/.pio-ws/deye-gateway` (ตั้งใน `workspace_dir`)
ไม่มี `trix_ota_pubkey.h` ก็ build ได้ แต่ OTA จะปิด

## ปล่อยรุ่นใหม่ผ่าน TRIX

1. ขยับ `FW_VERSION` ใน `platformio.ini` (semver: แก้บั๊ก PATCH, เพิ่มค่าที่ส่ง MINOR, เปลี่ยน topic/payload MAJOR)
2. `pio test -e native && pio run -e esp32s3 -e esp32 -e heltec_v2`
3. TRIX admin `/admin/firmwares/new`: device type `deye-gateway` (S3), `deye-gateway-esp32` (WROOM) และ `deye-gateway-heltec-v2` (Heltec V2) อัปโหลด `firmware.bin` ของ env นั้นแล้วตั้งเป็น latest
   แต่ละชิปมี type ของตัวเอง TRIX จึงไม่ส่งไฟล์ผิดชิป (ถ้าส่งผิด เครื่องก็ปฏิเสธเพราะรหัสชิปไม่ตรง)
4. เครื่องอัปเองภายใน 6 ชั่วโมง หรือทันทีเมื่อส่ง `{"action":"ota_check"}` ไปที่ `trix/<site>/<device>/cmd`
5. ดูผลที่ channel `ota` หรือ `firmware_ver` ในหน้า device ของ TRIX

## TRIX

| topic | เนื้อหา |
|---|---|
| `trix/<site>/<device>/telemetry` | ทุก `interval_s` (ค่าเริ่มต้น 30 s) ดูตารางด้านล่าง |
| `.../status` | birth/LWT ของ TrixNode |
| `.../meta` | type `deye-gateway`, `deye-gateway-esp32` หรือ `deye-gateway-heltec-v2`, fw, `model`, `model_verified`, `phase`, `pv_strings`, `web` |
| `.../cmd` ตอบที่ `.../ack` | คำสั่งในตัวของ TrixNode + `inverter_status`, `read_registers`, `inv_get`, `inv_set` |

```json
{"id":"c-1","action":"read_registers","addr":39,"count":4}
{"id":"c-2","action":"inverter_status"}
{"id":"c-3","action":"set","interval_s":15}
{"id":"c-4","action":"inv_get"}
{"id":"c-5","action":"inv_set","solar_sell_enable":1,"limit_control":0}
{"id":"c-6","action":"inv_set","tou":{"enabled":true,"slots":[[100,3000,49.0],null,null,null,null,null]}}
```

### ควบคุมจาก TRIX (ตั้งแต่ 3.1.0)

- ปิดอยู่เป็นค่าเริ่มต้น เปิดที่หน้า System การ์ด General ในเครื่อง ช่อง "Remote control from TRIX" ต้องปลด admin ก่อน
- `inv_set` เขียนได้เฉพาะ `solar_sell_enable`, `limit_control`, `energy_mode`, `min_soc_shutdown`, `max_charge_current`, `max_discharge_current`, `grid_charge_enable` และตาราง TOU (`slots` แต่ละช่องเป็น `[เวลา HHMM, กำลัง W, แรงดันแบต V]` หรือ `null` = ไม่แก้)
- ค่าที่**ไม่เปิดให้แก้จากระยะไกล**: `max_export_power_w` (พิกัดขายไฟ ตั้งในเครื่องให้ตรงกับที่การไฟฟ้าอนุมัติ), PF/Q และค่าป้องกันกริดทุกตัว
- ตรวจทุกค่าก่อนเขียน ถ้ามีค่าใดไม่ผ่านจะไม่เขียนอะไรเลย เขียนแล้วอ่านกลับทุกค่า หยุดที่ค่าแรกที่ไม่ผ่านและบอกใน `key`
- ack: `{"ok":true,"remote_control":true,"done":["solar_sell_enable",...]}` หรือ `{"ok":false,"error":"remote_disabled"|"not_allowed"|"out_of_range"|...,"key":"..."}`
- `inv_get` ตอบ `values`, `max_export_power_w` (อ่านอย่างเดียว) และ `tou` ทุกครั้งที่เขียนบันทึกลง audit log ในเครื่อง (who = trix)

Telemetry (SG04LP1 ส่ง 43 ค่า ขนาดราว 1 KB; มีเทสต์คุมไม่ให้เกิน 1,500 ไบต์และ 64 ค่า ทุกรุ่น)

| กลุ่ม | key |
|---|---|
| PV | `pv_s1_v` `pv_s1_a` `pv_s1_w` (ต่อ string) `pv_power_w` `pv_today_kwh` `pv_total_kwh` `production_today_kwh` `production_total_kwh` |
| แบตเตอรี่ | `battery_v` `battery_a` `battery_w` (+ ชาร์จ / - คายประจุ) `battery_soc_pct` `battery_temp_c` `battery_charge_today_kwh` `battery_discharge_today_kwh` `battery_charge_total_kwh` `battery_discharge_total_kwh` |
| กริด | `grid_power_w` (+ ซื้อ / - ขาย) `grid_freq_hz` `grid_l1_v` `grid_l1_a` (3 เฟสมี l2, l3 และ `_w` ต่อเฟส) `grid_import_today_kwh` `grid_export_today_kwh` `grid_import_total_kwh` `grid_export_total_kwh` |
| โหลด | `load_power_w` `load_l1_v` `load_l1_a` `load_today_kwh` `load_total_kwh` `pv_to_load_today_kwh` |
| GEN port | `gen_power_w` `gen_relay_on` `gen_today_kwh` `gen_total_kwh` (gateway integrate เอง) |
| อื่น ๆ | `inverter_dc_temp_c` `inverter_ac_temp_c` `run_state` `rssi_dbm` |

ถ้าอินเวอร์เตอร์ไม่ตอบ ส่ง `{"sensor_error":true,"rssi_dbm":...}` แทนค่าเก่าหรือศูนย์ (ตามมาตรฐานข้อ 4)

## Modbus

- อ่าน FC 0x03 เป็นบล็อก: SG04LP1/SG05LP1 = 59-114 และ 150-195, 3 เฟส 3 บล็อก, Huawei 6 บล็อก
- บล็อกที่อินเวอร์เตอร์ตอบ exception จะถูกอ่านทีละ word ในรอบถัดไป (register ข้างเคียงไม่หายทั้งบล็อก)
- timeout บล็อกแรก = ข้ามรอบนั้นทันที ไม่รอบล็อกที่เหลือ
- เขียน FC 0x10 ทีละ register แล้วอ่านกลับเสมอ ผลและผู้สั่งลง audit log
- หน้า Inverter อ่าน 210-267 (ค่าตั้ง + TOU), 39-42 (PF/Q ทดลอง), 86-93 (ตัวดู Q/PF ค่าดิบ)

| รุ่น | ยืนยันกับเครื่องจริง |
|---|---|
| SG04LP1 | ใช่ (SUN-5K-SG04LP1-EU-SM2 ที่บ้าน) |
| SG05LP1-EU | ใช่ |
| SG04LP3, SG05LP3 | ไม่ (register map จากเอกสาร) |
| HW-SUN2000-L1 | ไม่ |

## REST API (หน้าเว็บในเครื่อง)

| สิทธิ์ | endpoint |
|---|---|
| ไม่ต้องล็อกอิน | `GET /api/auth`, `POST /api/auth/setup` (เฉพาะครั้งแรก), `POST /api/auth/login`, `POST /api/auth/logout` |
| session | `GET /api/data` `/api/status` `/api/history` `/api/models` `/api/config` `/api/inverter` `/api/modbus/read?addr=&count=` `/api/audit` `/api/system/backup`; `POST /api/config` `/api/auth/password` `/api/auth/admin` `/api/auth/elevate` `/api/auth/unelevate` `/api/system/reboot` |
| admin unlock | `POST /api/inverter/settings` `/api/inverter/tou` `/api/system/restore` `/api/system/firmware` `/api/system/factory_reset` `/api/audit/clear` |

ล็อกอินผิด 5 ครั้งติด ระงับ 60 วินาที · POST ทุกตัวเป็น JSON และ cookie เป็น `SameSite=Strict`

## ข้อจำกัดที่รู้อยู่

- ยังไม่มี store-and-forward: ช่วงเน็ตหลุด telemetry ไม่ถูกเก็บย้อน (ประวัติพลังงานในเครื่องยังเก็บ)
- MQTT over TLS ตรวจใบรับรอง broker ด้วยชุด root CA ที่ฝังใน TrixNode ส่วนการดาวน์โหลด OTA ไม่ตรวจ CA โดยตั้งใจ ความถูกต้องมาจากลายเซ็น Ed25519 และ sha256
- หน้าเว็บในเครื่องเปิดค้าง ต่างจากมาตรฐานข้อ 8 ที่ให้ปิดหลังตั้งค่า (ตั้งใจ เพราะหน้า Inverter ต้องใช้ในเครื่อง) ป้องกันด้วยรหัสผ่านสองชั้น
- อัป firmware จากเบราว์เซอร์ไม่ตรวจลายเซ็น จึงต้องปลด admin ก่อน

## หน้า Power flow

ภาพบ้าน `web/house.webp` (webp 90 KB) เจ้าของโครงการทำเองสำหรับแอป SolarMonitor พิกัดสายไฟและจุดวิ่ง `HERO_PATHS` ใน `web/app.js` ตรงกับสายในภาพ (สเปซ 400x620) เปลี่ยนภาพต้องแก้พิกัดตาม
Deye ขายไฟเข้า grid ได้ จุดบนสาย grid จึงวิ่งกลับทางและขึ้นป้าย TO GRID
ไฟล์ในหน้าเว็บส่ง ETag เป็น hash ของเนื้อไฟล์ แฟลชซ้ำเลขเวอร์ชันเดิม browser ก็โหลดหน้าใหม่

## ข้อควรระวัง

- โปรเจกต์นี้ไม่ได้เกี่ยวข้องหรือได้รับการรับรองจาก Deye ชื่อและเลข register ใช้เพื่ออธิบายการเชื่อมต่อเท่านั้น
- การเขียนค่าเข้าอินเวอร์เตอร์ ทั้งจากหน้าเว็บในเครื่องและจาก TRIX มีผลกับระบบไฟฟ้าจริง ผู้ติดตั้งรับผิดชอบเอง
- ระบบที่เชื่อมต่อกับการไฟฟ้า ต้องตั้งค่าป้องกันกริดและพิกัดขายไฟให้ตรงกับที่ได้รับอนุมัติ firmware นี้จึงไม่เปิดให้แก้ค่าเหล่านั้นจากระยะไกล

## License

Apache License 2.0 ดู [LICENSE](LICENSE) และ [NOTICE](NOTICE)
Copyright 2026 Trix Engineering and Technology Co., Ltd.
