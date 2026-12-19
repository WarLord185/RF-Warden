#include "store.h"
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "board.h"
#include "bootloader_random.h"
#include "driver/sdspi_host.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/gcm.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdmmc_cmd.h"

#define LINE_MAX_LEN 160

static const char *TAG = "store";
static nvs_handle_t  s_nvs;
static uint8_t       s_id_key[32], s_log_key[32], s_lora_key[32];
static uint32_t      s_boot;
static QueueHandle_t s_lines;
static FILE         *s_file;
static SemaphoreHandle_t s_file_lock;    /* writer task vs factory reset */

static void load_or_make_key(const char *name, uint8_t key[32])
{
    size_t n = 32;
    if (nvs_get_blob(s_nvs, name, key, &n) == ESP_OK && n == 32) return;
    bootloader_random_enable();             /* true randomness while no radio of the S3 is on */
    esp_fill_random(key, 32);
    bootloader_random_disable();
    ESP_ERROR_CHECK(nvs_set_blob(s_nvs, name, key, 32));
}

void store_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(nvs_open("rfw", NVS_READWRITE, &s_nvs));
    load_or_make_key("idkey", s_id_key);
    load_or_make_key("logkey", s_log_key);
    load_or_make_key("lorakey", s_lora_key);
    nvs_get_u32(s_nvs, "boot", &s_boot);    /* stays 0 on first start */
    s_boot++;                               /* part of every nonce, so nonces never repeat under one key */
    ESP_ERROR_CHECK(nvs_set_u32(s_nvs, "boot", s_boot));
    ESP_ERROR_CHECK(nvs_commit(s_nvs));
#if PRINT_LOG_KEY
    printf("LOG KEY (bench only): ");
    for (int i = 0; i < 32; i++) printf("%02x", s_log_key[i]);
    printf("\n");
#endif
}

bool store_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                const uint8_t *in, size_t len, uint8_t *out, uint8_t tag[16])
{
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    bool ok = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
              mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, len, nonce, 12, aad, aad_len, in, out, 16, tag) == 0;
    mbedtls_gcm_free(&g);
    return ok;
}

/* Record on disk: length (2, LE) | nonce (12) | ciphertext | tag (16). One record per line of text. */
static void log_task(void *arg)
{
    static char line[LINE_MAX_LEN];
    static uint8_t rec[2 + 12 + LINE_MAX_LEN + 16];
    uint64_t seq = 0;
    TickType_t synced = xTaskGetTickCount();
    bool unsynced = false;
    for (;;) {
        bool got = xQueueReceive(s_lines, line, pdMS_TO_TICKS(500)) == pdTRUE;
        xSemaphoreTake(s_file_lock, portMAX_DELAY);
        if (got && s_file) {
            size_t n = strnlen(line, LINE_MAX_LEN);
            rec[0] = (uint8_t)n;
            rec[1] = (uint8_t)(n >> 8);
            memcpy(rec + 2, &s_boot, 4);
            seq++;
            memcpy(rec + 6, &seq, 8);
            if (store_seal(s_log_key, rec + 2, NULL, 0, (uint8_t *)line, n, rec + 14, rec + 14 + n)) {
                if (fwrite(rec, 1, 14 + n + 16, s_file) != 14 + n + 16) {
                    ESP_LOGE(TAG, "card write failed; logging stopped");
                    fclose(s_file);
                    s_file = NULL;
                } else {
                    unsynced = true;
                }
            }
        }
        if (s_file && unsynced && xTaskGetTickCount() - synced >= pdMS_TO_TICKS(2000)) {
            fflush(s_file);
            fsync(fileno(s_file));
            synced = xTaskGetTickCount();
            unsynced = false;
        }
        xSemaphoreGive(s_file_lock);
    }
}

bool store_sd_start(void)
{
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    host.max_freq_khz = 10000;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = PIN_SD_CS;
    slot.host_id = SPI2_HOST;
    esp_vfs_fat_sdmmc_mount_config_t mount = {.format_if_mount_failed = false, .max_files = 3};
    sdmmc_card_t *card;
    esp_err_t err = esp_vfs_fat_sdspi_mount("/sd", &host, &slot, &mount, &card);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no usable SD card (%s). It must be FAT32", esp_err_to_name(err));
        return false;
    }
    char path[24];
    struct stat st;
    for (int i = 1; i < 10000; i++) {
        snprintf(path, sizeof(path), "/sd/RFW%04d.LOG", i);
        if (stat(path, &st) != 0) {
            s_file = fopen(path, "wb");
            break;
        }
    }
    if (!s_file) return false;
    s_lines = xQueueCreate(64, LINE_MAX_LEN);
    s_file_lock = xSemaphoreCreateMutex();
    configASSERT(s_lines && s_file_lock);
    xTaskCreate(log_task, "log", 5120, NULL, 2, NULL);
    ESP_LOGI(TAG, "logging to %s", path);
    return true;
}

void store_logf(const char *fmt, ...)
{
    if (!s_lines) return;
    char line[LINE_MAX_LEN] = {0};
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    xQueueSend(s_lines, line, 0);           /* never block the detector on a slow card */
}

void store_load_trusted(rfw_trusted_list_t *t)
{
    size_t n = sizeof(*t);
    if (nvs_get_blob(s_nvs, "trusted", t, &n) != ESP_OK || n != sizeof(*t) || t->count > RFW_MAX_TRUSTED)
        memset(t, 0, sizeof(*t));
}

void store_save_trusted(const rfw_trusted_list_t *t)
{
    if (nvs_set_blob(s_nvs, "trusted", t, sizeof(*t)) == ESP_OK) nvs_commit(s_nvs);
}

bool store_load_touch(touch_cal_t *c)
{
    size_t n = sizeof(*c);
    return nvs_get_blob(s_nvs, "touch", c, &n) == ESP_OK && n == sizeof(*c);
}

void store_save_touch(const touch_cal_t *c)
{
    if (nvs_set_blob(s_nvs, "touch", c, sizeof(*c)) == ESP_OK) nvs_commit(s_nvs);
}

const uint8_t *store_id_key(void) { return s_id_key; }
const uint8_t *store_lora_key(void) { return s_lora_key; }
uint32_t store_boot_count(void) { return s_boot; }

void store_factory_reset(void)
{
    if (s_file_lock) xSemaphoreTake(s_file_lock, portMAX_DELAY);   /* kept until restart */
    if (s_file) { fclose(s_file); s_file = NULL; }
    DIR *d = opendir("/sd");
    if (d) {
        struct dirent *e;
        char path[300];
        while ((e = readdir(d)) != NULL) {
            size_t n = strlen(e->d_name);
            if (strncasecmp(e->d_name, "RFW", 3) != 0 || n < 4 || strcasecmp(e->d_name + n - 4, ".LOG") != 0) continue;
            snprintf(path, sizeof(path), "/sd/%s", e->d_name);
            unlink(path);
        }
        closedir(d);
    }
    nvs_close(s_nvs);
    nvs_flash_erase();      /* the keys go with it, so any recovered log stays unreadable */
    esp_restart();
}
