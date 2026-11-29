#pragma once

#include <stddef.h>
#include <stdint.h>

/* 从 MP3 文件读取 ID3v2 内嵌专辑封面 (v2.2 PIC / v2.3+ APIC 帧)。
 *
 * 仅支持 JPEG 图像 (硬件解码器能力); 优先取图片类型 3 (front cover),
 * 没有则取首个其它类型的 JPEG。
 *
 * @param[in]  path     文件路径 (FatFS 原始字节, 与 fopen 一致)
 * @param[out] out_size 返回图像字节数 (失败时为 0)
 * @return PSRAM 分配的精确大小缓冲, 随用随 free (heap_caps_free);
 *         无封面 / 解析失败返回 nullptr
 */
uint8_t* Id3ReadCover(const char* path, size_t* out_size);
