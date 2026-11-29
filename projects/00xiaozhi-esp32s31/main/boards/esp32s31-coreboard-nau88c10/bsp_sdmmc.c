/* SD 卡 (SDMMC 主机) 驱动 —— 基于 ESP-IDF 官方 sdcard 示例适配本板:
 *   - 去掉示例的 CONFIG_EXAMPLE_* 宏依赖与读写测试/卸载逻辑
 *   - 挂载失败容错: 仅记录日志并返回错误码, 不阻塞系统启动
 *   - ESP32-S31 的 SDMMC 只走 IOMUX 固定引脚 (SOC 无 GPIO_MATRIX 支持),
 *     因此无需也不能在 slot_config 里配置 clk/cmd/d0~d3 引脚
 *   - 固定 4-bit 总线 + 默认 20MHz (SDMMC_FREQ_DEFAULT), 不使用 UHS-I
 * 示例原始代码处于公共域 (CC0 licensed, at your option)。 */

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"

#include "bsp_sdmmc.h"

static const char *TAG = "bsp_sdmmc";

#define BSP_SDMMC_MOUNT_POINT "/sdcard"

static sdmmc_card_t *s_card = NULL;

esp_err_t bsp_sdmmc_mount(void)
{
    if (s_card != NULL) {
        return ESP_OK;  /* 已挂载 */
    }

    /* 挂载选项: 失败不格式化 (用户卡上的音乐数据不能被破坏) */
    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.unaligned_multi_block_rw_max_chunk_size = 8;

    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.width = 4;  /* 4-bit 总线 (D0~D3), 吞吐 4 倍于 1-bit */
    /* 使能内部上拉 (仅调试用途, 硬件最好仍接 10k 外部上拉) */
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    ESP_LOGI(TAG, "Mounting SD card at %s", BSP_SDMMC_MOUNT_POINT);
    esp_err_t ret = esp_vfs_fat_sdmmc_mount(BSP_SDMMC_MOUNT_POINT, &host, &slot_config,
                                            &mount_config, &s_card);
    if (ret != ESP_OK) {
        s_card = NULL;
        if (ret == ESP_FAIL) {
            ESP_LOGE(TAG, "Failed to mount FAT filesystem (card not formatted?)");
        } else {
            ESP_LOGE(TAG, "Failed to initialize SD card: %s (check pull-ups / power)",
                     esp_err_to_name(ret));
        }
        return ret;
    }

    ESP_LOGI(TAG, "SD card mounted");
    sdmmc_card_print_info(stdout, s_card);
    return ESP_OK;
}

bool bsp_sdmmc_is_mounted(void)
{
    return s_card != NULL;
}
