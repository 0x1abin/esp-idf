// SPDX-License-Identifier: Apache-2.0
#include "esp_vfs_fat.h"
#include "sifli_board.h"
#include <bf0_hal.h>
#include <rtthread.h>
#include <rtdevice.h>
#include <drivers/mmcsd_core.h>
#include <dfs_fs.h>
#include <dfs_romfs.h>
#include <string.h>
static struct rt_mmcsd_host *host;
static rt_device_t block;
static sdmmc_card_t card;
static bool claimed, mounted, root_mounted, powered;
static const struct romfs_dirent folder = {ROMFS_DIRENT_DIR, "sdcard", NULL, 0};
static const struct romfs_dirent root = {ROMFS_DIRENT_DIR, "/", (const uint8_t *)&folder, 1};
extern void __real_mmcsd_change(struct rt_mmcsd_host *);
// Capture the SD host at startup. SDIO1 and other SDK devices remain independent.
void __wrap_mmcsd_change(struct rt_mmcsd_host *h)
{
    if (!strcmp(h->name, "sd1") && (h->flags & MMCSD_HOST_TYPE_MASK) == MMCSD_HOST_TYPE_SDCARD) {
        host = h;
        return;
    }
    __real_mmcsd_change(h);
}
esp_err_t sdmmc_host_init(void)
{
    const sifli_slot_t *slot = sifli_board()->sd;
    if (!slot || !host || !slot->supply || !slot->bus_connect || !slot->present)
        return ESP_ERR_INVALID_STATE;
    if (sifli_pins_claim(slot->pins))
        return ESP_ERR_INVALID_STATE;
    claimed = true;
    return ESP_OK;
}
esp_err_t sdmmc_host_init_slot(int index, const sdmmc_slot_config_t *cfg)
{
    if (!cfg || index != 1)
        return ESP_ERR_INVALID_ARG;
    if (cfg->width != 4 || cfg->flags & ~SDMMC_SLOT_FLAG_INTERNAL_PULLUP)
        return ESP_ERR_NOT_SUPPORTED;
    if (!claimed || powered)
        return ESP_ERR_INVALID_STATE;
    const sifli_slot_t *slot = sifli_board()->sd;
    if (!slot->present())
        return ESP_ERR_NOT_FOUND;
    slot->supply(true);
    powered = true;
    rt_thread_mdelay(10);
    slot->bus_connect();
    return ESP_OK;
}
static bool detect(bool insert)
{
    __real_mmcsd_change(host);
    for (unsigned i = 0; i < 50; i++) {
        mmcsd_wait_cd_changed(100);
        mmcsd_host_lock(host);
        // The SD probe drops the host lock while reading the partition table.
        // host->card is already set then, but the block device is not registered yet.
        bool done = insert ? host->card && rt_device_find(host->name) : !host->card;
        mmcsd_host_unlock(host);
        if (done)
            return true;
    }
    return false;
}
esp_err_t sdmmc_card_init(const sdmmc_host_t *c, sdmmc_card_t *out)
{
    if (!powered || !c || !out || c->slot != 1 || block)
        return ESP_ERR_INVALID_STATE;
    if (c->max_freq_khz <= 0 || c->max_freq_khz > 40000)
        return ESP_ERR_NOT_SUPPORTED;
    host->freq_max = c->max_freq_khz * 1000;
    if (!detect(true))
        return ESP_ERR_TIMEOUT;
    block = rt_device_find(host->name);
    struct rt_device_blk_geometry geo;
    if (!block || block->type != RT_Device_Class_Block || rt_device_control(block, RT_DEVICE_CTRL_BLK_GETGEOME, &geo))
        return ESP_FAIL;
    // io_cfg.clock is the card's requested rate. drv_sdio clamps it to
    // freq_max and rounds the HCLK divider up before programming SDMMC2.
    uint32_t div = ((hwp_sdmmc2->CLKCR & SD_CLKCR_DIV) >> SD_CLKCR_DIV_Pos) + 1;
    *out = (sdmmc_card_t){.host = *c,
                          .csd = {geo.sector_count, geo.bytes_per_sector},
                          .real_freq_khz = HAL_RCC_GetHCLKFreq(CORE_ID_HCPU) / div / 1000};
    for (int i = 0; i < 5; i++)
        out->cid.name[i] = host->card->resp_cid[(24 + i * 8) / 32] >> (24 - (24 + i * 8) % 32);
    return ESP_OK;
}
esp_err_t sdmmc_host_deinit(void)
{
    if (!claimed || mounted)
        return ESP_ERR_INVALID_STATE;
    if (host->card && !detect(false))
        return ESP_ERR_TIMEOUT;
    const sifli_slot_t *slot = sifli_board()->sd;
    if (powered)
        slot->supply(false);
    powered = false;
    block = NULL;
    claimed = false;
    sifli_pins_release(slot->pins);
    return ESP_OK;
}
void sdmmc_card_print_info(FILE *f, const sdmmc_card_t *c)
{
    fprintf(f, "Name: %.5s\nSize: %llu MiB\nSpeed: %d kHz\n", c->cid.name,
            ((unsigned long long)c->csd.capacity * c->csd.sector_size) >> 20, c->real_freq_khz);
}
static esp_err_t sectors(sdmmc_card_t *c, void *buf, size_t start, size_t num, bool write)
{
    if (!c || !buf || !num || start >= c->csd.capacity || num > c->csd.capacity - start)
        return ESP_ERR_INVALID_ARG;
    if (!block || !sifli_board()->sd->present() || (mounted && write))
        return ESP_ERR_INVALID_STATE;
    size_t done = write ? rt_device_write(block, start, buf, num) : rt_device_read(block, start, buf, num);
    return done == num ? ESP_OK : ESP_FAIL;
}
esp_err_t sdmmc_read_sectors(sdmmc_card_t *c, void *buf, size_t start, size_t n)
{
    return sectors(c, buf, start, n, false);
}
esp_err_t sdmmc_write_sectors(sdmmc_card_t *c, const void *buf, size_t start, size_t n)
{
    return sectors(c, (void *)buf, start, n, true);
}
esp_err_t esp_vfs_fat_sdmmc_mount(const char *path, const sdmmc_host_t *cfg, const void *slot,
                                  const esp_vfs_fat_mount_config_t *opts, sdmmc_card_t **out)
{
    if (!path || !cfg || !slot || !opts || !out)
        return ESP_ERR_INVALID_ARG;
    *out = NULL;
    if (strcmp(path, "/sdcard") || opts->format_if_mount_failed)
        return ESP_ERR_NOT_SUPPORTED;
    esp_err_t rc = sdmmc_host_init();
    if (rc)
        return rc;
    rc = sdmmc_host_init_slot(cfg->slot, slot);
    if (!rc)
        rc = sdmmc_card_init(cfg, &card);
    if (rc)
        rt_kprintf("sdmmc: card initialization failed (%d)\n", rc);
    if (!rc && !root_mounted) {
        if (dfs_mount(NULL, "/", "rom", 0, &root)) {
            rt_kprintf("sdmmc: DFS root mount failed (%d)\n", rt_get_errno());
            rc = ESP_FAIL;
        } else
            root_mounted = true;
    }
    if (!rc && dfs_mount(host->name, path, "elm", 0, NULL)) {
        rt_kprintf("sdmmc: FAT mount failed on %s (%d)\n", host->name, rt_get_errno());
        rc = ESP_FAIL;
    }
    if (rc) {
        sdmmc_host_deinit();
        return rc;
    }
    mounted = true;
    *out = &card;
    return ESP_OK;
}
esp_err_t esp_vfs_fat_sdcard_unmount(const char *path, sdmmc_card_t *c)
{
    if (!mounted || !path || strcmp(path, "/sdcard") || c != &card)
        return ESP_ERR_INVALID_ARG;
    if (dfs_unmount(path))
        return ESP_FAIL;
    mounted = false;
    return sdmmc_host_deinit();
}
