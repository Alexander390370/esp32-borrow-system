# ESP32-C3 实训室设备借用管理系统

> 基于 ESP32-C3 + RC522 RFID + SPI OLED 的实训室设备借用管理系统
>
> 刷卡借还 · 离线缓存 · WiFi 上传 · 网页看板

<div align="center">

### ![ESP32-C3](https://img.shields.io/badge/ESP32--C3_SuperMini-E7352C?style=flat-square&logo=espressif&logoColor=white) ![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v5.5.5-000000?style=flat-square&logo=espressif&logoColor=white)

![RC522](https://img.shields.io/badge/RC522-RFID-4B8BBE?style=flat-square) ![SPI OLED](https://img.shields.io/badge/SSD1306-SPI_OLED-6C5CE7?style=flat-square) ![WiFi](https://img.shields.io/badge/WiFi-2.4GHz_Only-2ECC71?style=flat-square&logo=wifi&logoColor=white) ![NVS](https://img.shields.io/badge/NVS-Offline_Cache-E67E22?style=flat-square)

![Python](https://img.shields.io/badge/Python-3.8+-3776AB?style=flat-square&logo=python&logoColor=white) ![SQLite](https://img.shields.io/badge/SQLite-003B57?style=flat-square&logo=sqlite&logoColor=white) ![MIT](https://img.shields.io/badge/License-MIT-yellow?style=flat-square)

[![Stars](https://img.shields.io/github/stars/Alexander390370/esp32-borrow-system?style=social)](https://github.com/Alexander390370/esp32-borrow-system/stargazers)
[![Forks](https://img.shields.io/github/forks/Alexander390370/esp32-borrow-system?style=social)](https://github.com/Alexander390370/esp32-borrow-system/network/members)
[![Last Commit](https://img.shields.io/github/last-commit/Alexander390370/esp32-borrow-system?color=blue&style=flat-square)](https://github.com/Alexander390370/esp32-borrow-system/commits)
[![Repo Size](https://img.shields.io/github/repo-size/Alexander390370/esp32-borrow-system?style=flat-square)](https://github.com/Alexander390370/esp32-borrow-system)

</div>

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
# 1. 接线（见 03_文档/操作手册.md）
# 2. 编译烧录
pio run -t upload --upload-port COMx

# 3. 启动服务端
cd 02_服务端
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
├── 01_固件源码/            ESP-IDF 工程
│   ├── main/
│   │   ├── main.c       主程序（状态机 + 业务）
│   │   ├── rc522.c/h    RC522 驱动（自研）
│   │   └── oled.c/h     OLED 驱动（自研，含 8x8 字体）
│   ├── partitions.csv
│   └── sdkconfig.defaults
├── 02_服务端/
│   └── server.py        PC 服务端（网页 + API + SQLite）
├── 03_文档/
│   ├── 操作手册.md
│   ├── 技术文档.md
│   └── 快速开始.txt
└── README.md
```

---

## 注意事项

- **WiFi 必须 2.4GHz**（ESP32-C3 不支持 5GHz）
- 服务器地址填电脑的局域网 IP，换网络需要重新配置
- 首次使用请先阅读 `03_文档/` 下的详细文档

---

## License

MIT
