# ESP32-C3 实训室设备借用管理系统

`ESP32-C3` `ESP-IDF v5.5.5` `RC522` `SPI OLED` `SQLite`

基于 ESP32-C3 + RC522 RFID + SPI OLED 的实训室设备借用管理系统，支持刷卡借还、离线缓存、WiFi 上传与网页看板。

---

## 功能特性

- 刷学生卡 + 刷设备标签 + 按键确认，三秒完成借还
- 短按借出 / 长按归还，单键双功能
- 数据先写 NVS（掉电不丢），再尝试 WiFi 上传
- 断网自动缓存，网络恢复后按序号去重补传
- 网页看板：设备清单 / 借还流水 / 统计报表
- 驱动全部自研，不依赖第三方 Arduino 库

---

## 硬件清单

| 元件 | 用途 |
|---|---|
| ESP32-C3 SuperMini | 主控 |
| RC522 RFID 模块 | 读卡 |
| 0.96 寸 SPI OLED（7 针） | 显示 |
| 按键 | 借还确认 |
| 有源蜂鸣器 | 提示音 |

---

## 接线表

| 功能 | GPIO | 备注 |
|---|---|---|
| SPI SCK | **GPIO10** | OLED D0 + RC522 SCK |
| SPI MOSI | **GPIO7** | OLED D1 + RC522 MOSI |
| SPI MISO | **GPIO6** | RC522 MISO |
| OLED CS | **GPIO5** |  |
| OLED DC | **GPIO4** |  |
| OLED RES | **GPIO3** |  |
| RC522 CS | **GPIO2** |  |
| RC522 RST | **GPIO1** |  |
| 按键 | **GPIO0** | 另一脚接 GND |
| 蜂鸣器 | **GPIO8** | 负极接 GND |

---

## 快速开始

```bash
# 1. 接线（见 docs/操作手册.md）
# 2. 编译烧录
pio run -t upload --upload-port COMx

# 3. 启动服务端
cd server
python server.py

# 4. 浏览器打开
# http://localhost:8000
```

---

## 技术参数

| 项目 | 说明 |
|---|---|
| 主控 | ESP32-C3 (QFN32) rev v0.4 |
| 框架 | ESP-IDF v5.5.5 |
| RFID | RC522（SPI，1MHz） |
| 显示 | SSD1306 128x64（SPI，8MHz） |
| 存储 | NVS（Flash） |
| 通信 | WiFi + HTTP |
| 固件大小 | 1.04 MB |

---

## 项目结构

```
├── firmware/            ESP-IDF 工程
│   ├── main/
│   │   ├── main.c       主程序（状态机 + 业务）
│   │   ├── rc522.c/h    RC522 驱动（自研）
│   │   └── oled.c/h     OLED 驱动（自研，含 8x8 字体）
│   ├── partitions.csv
│   └── sdkconfig.defaults
├── server/
│   └── server.py        PC 服务端（网页 + API + SQLite）
├── docs/
│   ├── 操作手册.md
│   ├── 技术文档.md
│   └── 快速开始.txt
└── README.md
```

---

## 注意事项

- **WiFi 必须 2.4GHz**（ESP32-C3 不支持 5GHz）
- 服务器地址填电脑的局域网 IP，换网络需要重新配置
- 首次使用请先阅读 `docs/` 下的详细文档

---

## License

MIT
