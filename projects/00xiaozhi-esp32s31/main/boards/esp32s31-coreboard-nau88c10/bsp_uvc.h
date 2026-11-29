#ifndef BSP_UVC_H
#define BSP_UVC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 本文件函数由 bsp_uvc.c (C) 实现, 供板级 C++ 调用, 必须 extern "C" */
void uvc_task_create(void);

/* === 摄像头挂起/恢复 ===
 * 挂起后 frame_handling_task 关闭 UVC 流 (释放 URB 与 USB 传输运行时占用的内部 DMA 堆),
 * 内部 DMA 堆紧张时可用 self.camera.disable 挂起腾挪。
 * 拍照 (bsp_uvc_jpeg_snapshot_get) 或 self.camera.enable 时自动恢复。
 * 注: JPEG 解码引擎不再常驻, 由拍照方 (UvcCamera::Capture) 即用即释放。 */
/* 请求挂起: 关闭 UVC 流, 释放 USB 传输占用的内部 DMA 堆 */
void bsp_uvc_suspend_request(void);
/* 请求恢复: frame_handling_task 重新尝试打开 UVC 流 */
void bsp_uvc_resume_request(void);
/* 是否处于挂起状态 */
bool bsp_uvc_is_suspended(void);
/* 流是否工作中 (已打开且未挂起) —— BT 启动前决定是否走挂起腾挪路径 */
bool bsp_uvc_stream_active(void);

/* 视觉快照: frame_handling_task 每帧更新最新 MJPEG 帧, self.camera.take_photo 读取。
 * 流分辨率 1280x720 的 MJPEG 帧 50-300KB, 400KB 与 UVC frame_size 对齐 (帧超 400KB 已被驱动丢弃)。 */
#define BSP_UVC_JPEG_SNAPSHOT_MAX (400 * 1024)

/* 拷贝最新一帧 JPEG 到调用方缓冲 (spinlock 保护, 阻塞极短)。
 * @param dst     输出缓冲 (建议 PSRAM, 大小 >= BSP_UVC_JPEG_SNAPSHOT_MAX)
 * @param dst_cap 输出缓冲容量
 * @param out_len 实际 JPEG 长度
 * @return true=成功, false=无可用帧或缓冲太小 */
bool bsp_uvc_jpeg_snapshot_get(uint8_t *dst, size_t dst_cap, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif
 