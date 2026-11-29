#ifndef _BSP_SDMMC_H_
#define _BSP_SDMMC_H_

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 挂载 SD 卡到 /sdcard (SDMMC 主机, 4-bit 总线)。
 * 重复调用安全: 已挂载时直接返回 ESP_OK。
 * 失败仅记录日志并返回错误码, 不影响系统其余部分启动。 */
esp_err_t bsp_sdmmc_mount(void);

/* SD 卡是否已成功挂载 */
bool bsp_sdmmc_is_mounted(void);

#ifdef __cplusplus
}
#endif

#endif /* _BSP_SDMMC_H_ */
#ifndef _BSP_SDMMC_H_
#define _BSP_SDMMC_H_
 
void sdmmc_init(void);
void sdmmc_test(void);
 
#endif
