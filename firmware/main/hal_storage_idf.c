#include "hal_storage.h"
#include "telemetry_v3.h"

#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SD_CS_GPIO 5
#define SD_SCK_GPIO 18
#define SD_MISO_GPIO 19
#define SD_MOSI_GPIO 23
#define SD_MOUNT_POINT "/sdcard"
#define SD_LOG_PATH SD_MOUNT_POINT "/telemetry.jsonl"

static const char *TAG = "hal_storage";
static bool sd_ready = false;

bool hal_storage_init(void)
{
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    spi_bus_config_t bus_cfg = {
        .mosi_io_num = SD_MOSI_GPIO,
        .miso_io_num = SD_MISO_GPIO,
        .sclk_io_num = SD_SCK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };

    esp_err_t err = spi_bus_initialize(host.slot, &bus_cfg, SDSPI_DEFAULT_DMA);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "No se pudo iniciar bus SPI para microSD (%s)", esp_err_to_name(err));
        return false;
    }

    sdspi_device_config_t slot_cfg = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_cfg.gpio_cs = SD_CS_GPIO;
    slot_cfg.host_id = host.slot;

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 1,
    };

    err = esp_vfs_fat_sdspi_mount(SD_MOUNT_POINT, &host, &slot_cfg, &mount_cfg, NULL);
    if (err != ESP_OK) {
        spi_bus_free(host.slot);
        ESP_LOGW(TAG, "No se pudo montar la microSD (%s)", esp_err_to_name(err));
        return false;
    }

    sd_ready = true;
    ESP_LOGI(TAG, "microSD montada en %s", SD_MOUNT_POINT);
    return true;
}

static bool write_line(const char *path, int flags, bool append, const char *json_line)
{
    if (!sd_ready || !json_line) {
        return false;
    }
    int fd = open(path, O_WRONLY | flags, 0600);
    bool ok = false;
    if (fd >= 0) {
        const size_t length = strlen(json_line);
        bool written = (!append || lseek(fd, 0, SEEK_END) >= 0) &&
                       write(fd, json_line, length) == (ssize_t)length && write(fd, "\n", 1) == 1;
        ok = close(fd) == 0 && written;
    }
    if (!ok) {
        sd_ready = false;
        ESP_LOGW(TAG, "Falló la escritura en %s. Registro suspendido hasta reiniciar.", path);
    }
    return ok;
}

bool hal_storage_append_line(const char *json_line)
{
    return write_line(SD_LOG_PATH, O_CREAT, true, json_line);
}

bool hal_storage_write_trip_line(const char *trip_id, bool session, const char *json_line)
{
    if (!telemetry_trip_id_valid(trip_id)) {
        return false;
    }
    char path[sizeof SD_MOUNT_POINT + TELEMETRY_TRIP_ID_MAX + sizeof ".jsonl"];
    snprintf(path, sizeof path, SD_MOUNT_POINT "/%s.jsonl", trip_id);
    // En FATFS, O_APPEND crearía el archivo si falta. Solo la sesión puede crearlo.
    return write_line(path, session ? O_CREAT | O_EXCL : 0, !session, json_line);
}

static bool capture_path(char *path, size_t size, const char *name)
{
    const int length = snprintf(path, size, SD_MOUNT_POINT "/%s", name);
    return sd_ready && length > 0 && (size_t)length < size;
}

static bool capture_append(void *context, const char *name, const char *data, size_t length)
{
    (void)context;
    char path[sizeof SD_MOUNT_POINT + CAPTURE_LOG_NAME_MAX];
    if (!capture_path(path, sizeof path, name)) {
        return false;
    }
    const int fd = open(path, O_WRONLY | O_CREAT, 0600);
    if (fd < 0) {
        return false;
    }
    const bool written =
        lseek(fd, 0, SEEK_END) >= 0 && write(fd, data, length) == (ssize_t)length;
    return close(fd) == 0 && written;
}

static bool capture_list(void *context,
                         void (*visit)(void *arg, const char *name, uint64_t size), void *arg)
{
    (void)context;
    DIR *dir = sd_ready ? opendir(SD_MOUNT_POINT) : NULL;
    if (!dir) {
        return false;
    }
    bool ok = true;
    for (const struct dirent *entry; ok && (entry = readdir(dir));) {
        // stat es lento en FATFS: solo los que pueden ser capturas.
        if (strncmp(entry->d_name, "capture-", 8) != 0) {
            continue;
        }
        char path[sizeof SD_MOUNT_POINT + CAPTURE_LOG_NAME_MAX];
        struct stat info;
        if (!capture_path(path, sizeof path, entry->d_name)) {
            continue; // nombre demasiado largo: no es una captura
        }
        ok = stat(path, &info) == 0;
        if (ok) {
            visit(arg, entry->d_name, (uint64_t)info.st_size);
        }
    }
    closedir(dir);
    return ok;
}

static bool capture_remove(void *context, const char *name)
{
    (void)context;
    char path[sizeof SD_MOUNT_POINT + CAPTURE_LOG_NAME_MAX];
    return capture_path(path, sizeof path, name) && unlink(path) == 0;
}

static bool capture_free_bytes(void *context, uint64_t *bytes)
{
    (void)context;
    uint64_t total = 0;
    return sd_ready && esp_vfs_fat_info(SD_MOUNT_POINT, &total, bytes) == ESP_OK;
}

capture_fs_t hal_storage_capture_fs(void)
{
    return (capture_fs_t){capture_append, capture_list, capture_remove, capture_free_bytes, NULL};
}

bool hal_storage_is_ready(void)
{
    return sd_ready;
}
