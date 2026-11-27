/*
 * ============================================================
 *  实训室设备借用管理系统
 *  平台：ESP32-C6 (nanoESP32-C6 V1.0)
 *  框架：ESP-IDF v5.5.5
 * ============================================================
 *
 * 硬件接线（按板子丝印）：
 *   SPI SCK   = GPIO6  → OLED D0 + RC522 SCK（共用）
 *   SPI MOSI  = GPIO7  → OLED D1 + RC522 MOSI（共用）
 *   SPI MISO  = GPIO2  → RC522 MISO
 *   OLED CS   = GPIO4
 *   OLED DC   = GPIO5
 *   OLED RES  = GPIO10
 *   RC522 CS  = GPIO11
 *   RC522 RST = GPIO12
 *   按键      = GPIO13
 *   蜂鸣器    = GPIO18
 *   3.3V / GND
 *
 * 功能流程：
 *   1. 刷学生卡 → 屏幕显示学生姓名
 *   2. 刷设备标签 → 屏幕显示设备名称
 *   3. 短按按键（<1s）= 借出
 *   4. 长按按键（>1s）= 归还
 *   5. 记录先存 NVS（掉电不丢），再尝试 WiFi 上传
 *   6. 断网时缓存，恢复后自动补传
 * ============================================================
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "nvs.h"

#include "rc522.h"
#include "oled.h"

static const char* TAG = "APP";

// ==================== 配置 ====================
#define WIFI_SSID       "123"
#define WIFI_PASS       "12345678"
#define SERVER_URL      "http://192.168.43.14:8000/api/borrow"

#define PIN_BUTTON      13
#define PIN_BUZZER      18

#define LONG_PRESS_MS   1000
#define UPLOAD_PERIOD_MS 15000

#define NVS_NAMESPACE   "borrow"

// ==================== 卡片表 ====================
// 实测读到的 UID：4933 46E5 / 3417 EF01
// 用户可自行修改
typedef struct {
    uint8_t uid[4];
    const char* name;
    uint8_t type;      // 0 = 学生卡, 1 = 设备标签
} card_entry_t;

static const card_entry_t CARDS[] = {
    { {0x49, 0x33, 0x46, 0xE5}, "Student-A", 0 },
    { {0x34, 0x17, 0xEF, 0x01}, "Meter-01",  1 },
};
#define CARD_COUNT (sizeof(CARDS) / sizeof(CARDS[0]))

// ==================== 记录结构 ====================
typedef struct {
    uint32_t seq;
    char     student[24];
    char     device[24];
    char     action[8];       // "borrow" / "return"
    uint32_t ts;              // 开机后秒数
    uint8_t  synced;          // 0 = 待同步, 1 = 已同步
} record_t;

// ==================== 全局状态 ====================
typedef enum {
    ST_IDLE = 0,      // 等待学生卡
    ST_STUDENT,       // 已识别学生，等待设备
    ST_DEVICE,        // 已识别设备，等待按键
    ST_DONE,          // 操作完成
    ST_ERROR
} state_t;

static rc522_t s_rfid;
static oled_t  s_oled;

static bool s_rfid_ok = false;
static bool s_oled_ok = false;
static bool s_wifi_ok = false;

static state_t s_state = ST_IDLE;
static char s_student[24] = {0};
static char s_device[24] = {0};
static uint8_t s_student_uid[4];
static uint8_t s_device_uid[4];

static int32_t s_pending = 0;     // 待同步条数
static uint32_t s_poll = 0;
static uint32_t s_reads = 0;

// 按键
static bool s_last_btn = true;
static int64_t s_press_us = 0;

// ==================== 蜂鸣器 ====================
static void beep(int ms) {
    gpio_set_level(PIN_BUZZER, 1);
    vTaskDelay(pdMS_TO_TICKS(ms));
    gpio_set_level(PIN_BUZZER, 0);
}

static void beep_ok(void) {
    beep(80);
    vTaskDelay(pdMS_TO_TICKS(60));
    beep(80);
}

static void beep_err(void) {
    beep(500);
}

// ==================== NVS ====================
static void nvs_load(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        s_pending = 0;
        return;
    }
    nvs_get_i32(h, "cnt", &s_pending);
    nvs_close(h);
    ESP_LOGI(TAG, "NVS: %ld pending", (long)s_pending);
}

static uint32_t nvs_next_seq(void) {
    nvs_handle_t h;
    uint32_t seq = 1000;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        nvs_get_u32(h, "seq", &seq);
        seq++;
        nvs_set_u32(h, "seq", seq);
        nvs_commit(h);
        nvs_close(h);
    }
    return seq;
}

static void nvs_save_record(const record_t* r) {
    char key[16];
    snprintf(key, sizeof(key), "r%lu", (unsigned long)r->seq);

    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, key, r, sizeof(*r));
        nvs_set_i32(h, "cnt", s_pending);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void nvs_del_record(uint32_t seq) {
    char key[16];
    snprintf(key, sizeof(key), "r%lu", (unsigned long)seq);

    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, key);
        if (s_pending > 0) s_pending--;
        nvs_set_i32(h, "cnt", s_pending);
        nvs_commit(h);
        nvs_close(h);
    }
}

static bool nvs_read_record(uint32_t seq, record_t* out) {
    char key[16];
    snprintf(key, sizeof(key), "r%lu", (unsigned long)seq);

    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;

    size_t len = sizeof(*out);
    esp_err_t err = nvs_get_blob(h, key, out, &len);
    nvs_close(h);
    return (err == ESP_OK && len == sizeof(*out));
}

// ==================== WiFi ====================
static EventGroupHandle_t s_wifi_eg;
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static void wifi_event_handler(void* arg, esp_event_base_t base, int32_t id, void* data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_wifi_ok = false;
        xEventGroupClearBits(s_wifi_eg, WIFI_CONNECTED_BIT);
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* ev = (ip_event_got_ip_t*)data;
        ESP_LOGI(TAG, "WiFi OK  IP=" IPSTR, IP2STR(&ev->ip_info.ip));
        s_wifi_ok = true;
        xEventGroupSetBits(s_wifi_eg, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init(void) {
    s_wifi_eg = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                        &wifi_event_handler, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                        &wifi_event_handler, NULL, NULL);

    wifi_config_t wc = {0};
    strncpy((char*)wc.sta.ssid, WIFI_SSID, sizeof(wc.sta.ssid) - 1);
    strncpy((char*)wc.sta.password, WIFI_PASS, sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "WiFi connecting to %s...", WIFI_SSID);
}

// ==================== 上传 ====================
static bool upload_record(const record_t* r) {
    if (!s_wifi_ok) return false;

    char body[256];
    snprintf(body, sizeof(body),
             "{\"seq\":%lu,\"student\":\"%s\",\"device\":\"%s\","
             "\"action\":\"%s\",\"ts\":%lu}",
             (unsigned long)r->seq, r->student, r->device,
             r->action, (unsigned long)r->ts);

    esp_http_client_config_t cfg = {
        .url = SERVER_URL,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 5000,
    };

    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;

    esp_http_client_set_header(c, "Content-Type", "application/json");
    esp_http_client_set_post_field(c, body, strlen(body));

    esp_err_t err = esp_http_client_perform(c);
    int status = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "HTTP failed: %s", esp_err_to_name(err));
        return false;
    }

    ESP_LOGI(TAG, "HTTP %d", status);
    return (status == 200 || status == 201 || status == 409);
}

static void sync_pending(void) {
    if (!s_wifi_ok || s_pending <= 0) return;

    nvs_handle_t h;
    uint32_t seq = 1000;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "seq", &seq);
        nvs_close(h);
    }

    int done = 0;
    for (uint32_t s = seq; s > 0 && done < 20 && s_pending > 0; s--) {
        record_t r;
        if (nvs_read_record(s, &r) && r.synced == 0) {
            if (upload_record(&r)) {
                nvs_del_record(s);
                done++;
            } else {
                break;
            }
        }
    }

    if (done > 0) {
        ESP_LOGI(TAG, "Synced %d records, %ld left", done, (long)s_pending);
    }
}

// ==================== 显示 ====================
static void draw_header(const char* title) {
    oled_clear(&s_oled);
    oled_text(&s_oled, 0, 0, title);
    oled_hline(&s_oled, 0, 10, 128);
}

static void draw_idle(void) {
    if (!s_oled_ok) return;

    draw_header("== BORROW SYSTEM ==");

    oled_text(&s_oled, 0, 14, "Swipe STUDENT card");

    char buf[24];
    snprintf(buf, sizeof(buf), "R:%s O:%s W:%s",
             s_rfid_ok ? "1" : "0",
             s_oled_ok ? "1" : "0",
             s_wifi_ok ? "1" : "0");
    oled_text(&s_oled, 0, 26, buf);

    snprintf(buf, sizeof(buf), "Pending: %ld", (long)s_pending);
    oled_text(&s_oled, 0, 36, buf);

    snprintf(buf, sizeof(buf), "Poll:%lu Read:%lu",
             (unsigned long)s_poll, (unsigned long)s_reads);
    oled_text(&s_oled, 0, 46, buf);

    if (s_rfid_ok) {
        snprintf(buf, sizeof(buf), "RC522 ver 0x%02X", s_rfid.version);
        oled_text(&s_oled, 0, 56, buf);
    } else {
        oled_text(&s_oled, 0, 56, "RC522 NOT FOUND");
    }

    oled_flush(&s_oled);
}

static void draw_student(void) {
    if (!s_oled_ok) return;

    draw_header("== STUDENT OK ==");

    oled_text_size(&s_oled, 0, 18, s_student, 2);

    oled_text(&s_oled, 0, 44, "Swipe DEVICE tag");

    char buf[24];
    snprintf(buf, sizeof(buf), "%02X%02X%02X%02X",
             s_student_uid[0], s_student_uid[1],
             s_student_uid[2], s_student_uid[3]);
    oled_text(&s_oled, 0, 56, buf);

    oled_flush(&s_oled);
}

static void draw_device(void) {
    if (!s_oled_ok) return;

    draw_header("== DEVICE OK ==");

    oled_text_size(&s_oled, 0, 18, s_device, 2);

    oled_text(&s_oled, 0, 44, "Click=Borrow");
    oled_text(&s_oled, 0, 54, "Hold=Return");

    oled_flush(&s_oled);
}

static void draw_msg(const char* l1, const char* l2, const char* l3) {
    if (!s_oled_ok) return;

    draw_header(l1);
    if (l2) oled_text(&s_oled, 0, 20, l2);
    if (l3) oled_text(&s_oled, 0, 34, l3);
    oled_flush(&s_oled);
}

static void draw_done(const char* action, bool uploaded) {
    if (!s_oled_ok) return;

    draw_header(action[0] == 'b' ? "== BORROW OK ==" : "== RETURN OK ==");

    char buf[40];
    snprintf(buf, sizeof(buf), "Stu:%s", s_student);
    oled_text(&s_oled, 0, 16, buf);

    snprintf(buf, sizeof(buf), "Dev:%s", s_device);
    oled_text(&s_oled, 0, 28, buf);

    oled_text(&s_oled, 0, 42, uploaded ? "Status: UPLOADED" : "Status: CACHED");

    snprintf(buf, sizeof(buf), "Pending: %ld", (long)s_pending);
    oled_text(&s_oled, 0, 54, buf);

    oled_flush(&s_oled);
}

static void refresh(void) {
    switch (s_state) {
    case ST_IDLE:    draw_idle();    break;
    case ST_STUDENT: draw_student(); break;
    case ST_DEVICE:  draw_device();  break;
    default: break;
    }
}

// ==================== 业务 ====================
static void do_action(const char* action) {
    uint32_t seq = nvs_next_seq();

    record_t r;
    memset(&r, 0, sizeof(r));
    r.seq = seq;
    strncpy(r.student, s_student, sizeof(r.student) - 1);
    strncpy(r.device, s_device, sizeof(r.device) - 1);
    strncpy(r.action, action, sizeof(r.action) - 1);
    r.ts = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    r.synced = 0;

    // 先存本地
    s_pending++;
    nvs_save_record(&r);

    // 尝试上传
    bool uploaded = false;
    if (s_wifi_ok && upload_record(&r)) {
        nvs_del_record(seq);
        uploaded = true;
    }

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "  %s", strcmp(action, "borrow") == 0 ? "BORROW" : "RETURN");
    ESP_LOGI(TAG, "  Student : %s", r.student);
    ESP_LOGI(TAG, "  Device  : %s", r.device);
    ESP_LOGI(TAG, "  Seq     : %lu", (unsigned long)r.seq);
    ESP_LOGI(TAG, "  Status  : %s", uploaded ? "UPLOADED" : "CACHED");
    ESP_LOGI(TAG, "  Pending : %ld", (long)s_pending);
    ESP_LOGI(TAG, "========================================");

    s_state = ST_DONE;
    draw_done(action, uploaded);
    beep_ok();

    vTaskDelay(pdMS_TO_TICKS(2000));

    s_state = ST_IDLE;
    memset(s_student, 0, sizeof(s_student));
    memset(s_device, 0, sizeof(s_device));
    refresh();
}

static void handle_card(const uint8_t* uid) {
    ESP_LOGI(TAG, "[CARD] %02X %02X %02X %02X", uid[0], uid[1], uid[2], uid[3]);

    for (size_t i = 0; i < CARD_COUNT; i++) {
        if (memcmp(uid, CARDS[i].uid, 4) == 0) {
            beep(60);

            if (CARDS[i].type == 0) {
                // 学生卡
                strncpy(s_student, CARDS[i].name, sizeof(s_student) - 1);
                memcpy(s_student_uid, uid, 4);
                // ★ 如果已经刷了设备，保持 state=2，别退回 state=1
                if (s_state != ST_DEVICE) {
                    s_state = ST_STUDENT;
                }
                ESP_LOGI(TAG, "[CARD] Student = %s (state=%d)", CARDS[i].name, s_state);
            } else {
                // 设备标签
                if (s_state != ST_STUDENT) {
                    ESP_LOGW(TAG, "[CARD] Need student card first!");
                    draw_msg("!! ERROR !!", "Swipe STUDENT first", "then device tag");
                    beep_err();
                    vTaskDelay(pdMS_TO_TICKS(1500));
                    refresh();
                    return;
                }
                strncpy(s_device, CARDS[i].name, sizeof(s_device) - 1);
                memcpy(s_device_uid, uid, 4);
                s_state = ST_DEVICE;
                ESP_LOGI(TAG, "[CARD] Device = %s (READY - press button)", CARDS[i].name);
            }
            refresh();
            return;
        }
    }

    // 未注册的卡 → 打印 UID 方便录入
    ESP_LOGW(TAG, "[CARD] UNKNOWN: %02X%02X%02X%02X  (add to CARDS[])",
             uid[0], uid[1], uid[2], uid[3]);

    char l2[24], l3[24];
    snprintf(l2, sizeof(l2), "UID:%02X%02X%02X%02X", uid[0], uid[1], uid[2], uid[3]);
    snprintf(l3, sizeof(l3), "Not registered");
    draw_msg("!! UNKNOWN CARD !!", l2, l3);

    beep_err();
    vTaskDelay(pdMS_TO_TICKS(2000));
    refresh();
}

static void handle_button(void) {
    bool b = gpio_get_level(PIN_BUTTON);

    if (!b && s_last_btn) {
        s_press_us = esp_timer_get_time();
    }

    if (b && !s_last_btn) {
        int64_t dur_ms = (esp_timer_get_time() - s_press_us) / 1000;

        if (s_state == ST_DEVICE) {
            if (dur_ms > LONG_PRESS_MS) {
                ESP_LOGI(TAG, "[BTN] hold %lldms -> RETURN", dur_ms);
                do_action("return");
            } else {
                ESP_LOGI(TAG, "[BTN] click %lldms -> BORROW", dur_ms);
                do_action("borrow");
            }
        } else {
            ESP_LOGI(TAG, "[BTN] %lldms ignored (state=%d)", dur_ms, s_state);
        }
    }

    s_last_btn = b;
}

// ==================== 初始化 ====================
static void gpio_init(void) {
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_BUZZER),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&io);
    gpio_set_level(PIN_BUZZER, 0);

    gpio_config_t btn = {
        .pin_bit_mask = (1ULL << PIN_BUTTON),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn);
}

// ==================== 主程序 ====================
void app_main(void) {
    vTaskDelay(pdMS_TO_TICKS(500));

    printf("\n");
    printf("################################################\n");
    printf("#  实训室设备借用管理系统\n");
    printf("#  ESP32-C6 + RC522 + SPI OLED\n");
    printf("################################################\n");

    esp_chip_info_t info;
    esp_chip_info(&info);
    printf("芯片  : %s  rev v%d.%d\n", CONFIG_IDF_TARGET,
           info.revision / 100, info.revision % 100);
    printf("核心  : %d @ %d MHz\n", info.cores, CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
    printf("Heap  : %lu\n", (unsigned long)esp_get_free_heap_size());
    printf("\n");

    // ---------- NVS ----------
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    printf("[1/6] NVS OK\n");

    // ---------- GPIO ----------
    gpio_init();
    printf("[2/6] GPIO OK (button=%d, buzzer=%d)\n", PIN_BUTTON, PIN_BUZZER);

    // ---------- RC522（优先，拿到干净 SPI）----------
    printf("[3/6] RC522 init...\n");
    if (rc522_init(&s_rfid) == ESP_OK) {
        s_rfid_ok = true;
        printf("[3/6] RC522 OK  version=0x%02X\n", s_rfid.version);
    } else {
        s_rfid_ok = false;
        printf("[3/6] RC522 FAIL  version=0x%02X\n", s_rfid.version);
    }

    // ---------- OLED ----------
    printf("[4/6] OLED init...\n");
    if (oled_init(&s_oled) == ESP_OK) {
        s_oled_ok = true;
        printf("[4/6] OLED OK\n");

        // 开机画面
        oled_clear(&s_oled);
        oled_text(&s_oled, 0, 0, "BORROW SYSTEM");
        oled_hline(&s_oled, 0, 10, 128);
        oled_text(&s_oled, 0, 18, "ESP32-C6");
        oled_text(&s_oled, 0, 30, "RC522 + OLED");
        oled_text(&s_oled, 0, 48, "Booting...");
        oled_flush(&s_oled);
        vTaskDelay(pdMS_TO_TICKS(800));
    } else {
        s_oled_ok = false;
        printf("[4/6] OLED FAIL\n");
    }

    // ---------- NVS 记录 ----------
    nvs_load();
    printf("[5/6] NVS records: %ld pending\n", (long)s_pending);

    // ---------- WiFi ----------
    printf("[6/6] WiFi init...\n");
    wifi_init();

    // 等 WiFi（最多 15 秒，不阻塞启动）
    for (int i = 0; i < 30 && !s_wifi_ok; i++) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    printf("[6/6] WiFi %s\n", s_wifi_ok ? "OK" : "FAIL (offline mode)");

    // ---------- 启动汇总 ----------
    printf("\n");
    printf("================================================\n");
    printf("  OLED : %s\n", s_oled_ok ? "OK" : "FAIL");
    printf("  RFID : %s (0x%02X)\n", s_rfid_ok ? "OK" : "FAIL", s_rfid.version);
    printf("  WiFi : %s\n", s_wifi_ok ? "OK" : "FAIL");
    printf("  Pend : %ld\n", (long)s_pending);
    printf("================================================\n");
    printf("  流程: 刷学生卡 -> 刷设备 -> 短按借/长按还\n");
    printf("================================================\n\n");

    if (s_oled_ok && s_rfid_ok) beep_ok();
    else beep_err();

    s_state = ST_IDLE;
    refresh();

    // ---------- 主循环 ----------
    uint32_t last_beat = 0;
    uint32_t last_sync = 0;

    while (1) {
        // 心跳（5 秒）
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        if (now_ms - last_beat > 5000) {
            last_beat = now_ms;
            printf("[BEAT] %lus  poll=%lu  read=%lu  pend=%ld  state=%d  wifi=%d\n",
                   (unsigned long)(now_ms / 1000),
                   (unsigned long)s_poll, (unsigned long)s_reads,
                   (long)s_pending, s_state, s_wifi_ok);
            // 空闲时刷新显示（更新 Poll/Read 计数）
            if (s_state == ST_IDLE) refresh();
        }

        // 按键
        handle_button();

        // 读卡
        if (s_rfid_ok && s_state != ST_DONE) {
            s_poll++;
            uint8_t uid[4];
            if (rc522_read_card(&s_rfid, uid)) {
                s_reads++;
                handle_card(uid);
                vTaskDelay(pdMS_TO_TICKS(300));
            }
        }

        // 定时同步
        if (now_ms - last_sync > UPLOAD_PERIOD_MS) {
            last_sync = now_ms;
            if (s_wifi_ok && s_pending > 0) {
                sync_pending();
                if (s_state == ST_IDLE) refresh();
            }
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
