/* ID3v2 专辑封面提取 (APIC / v2.2 PIC 帧)。
 *
 * 用途: MP3 播放界面在唱片位置显示歌曲内嵌封面; 不做完整 ID3 解析,
 * 只按帧表顺序扫描, 找到图片帧即返回; 仅接受 JPEG (硬件解码器
 * 只支持 JPEG), 其它格式 / 无封面返回 nullptr, 由界面回退默认黑胶。
 *
 * 支持: ID3v2.2 (PIC) / v2.3 / v2.4 (APIC)。
 * 不支持: 整体 unsynchronisation、压缩/加密等特殊编码的帧 (直接放弃)。 */

#include "id3_cover.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

namespace {

const char* TAG = "id3_cover";

constexpr size_t kMaxTagSize = 4 * 1024 * 1024;  // 标签上限: 防异常数据吞内存

/* ID3 同步安全整数 (每字节 7 位有效) */
uint32_t ReadSyncSafe32(const uint8_t* p) {
    return ((uint32_t)(p[0] & 0x7F) << 21) | ((uint32_t)(p[1] & 0x7F) << 14) |
           ((uint32_t)(p[2] & 0x7F) << 7) | (uint32_t)(p[3] & 0x7F);
}

uint32_t ReadBe32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

uint32_t ReadBe24(const uint8_t* p) {
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
}

bool IsJpeg(const uint8_t* p, size_t n) {
    return n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF;
}

uint8_t* CopyToPsram(const uint8_t* src, size_t size) {
    uint8_t* dst = (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (dst != nullptr) {
        memcpy(dst, src, size);
    }
    return dst;
}

/* 定位 PIC/APIC 帧内的图像数据。
 * 布局: 编码(1) + [v2.2: 格式 3 字节 | v2.3/4: MIME\0] + 图片类型(1)
 *       + 描述(按编码以 \0 或 0x00 0x00 结尾) + 图像数据 */
bool LocatePicture(uint8_t version, const uint8_t* d, size_t n, uint8_t* out_type,
                   const uint8_t** out_img, size_t* out_size) {
    if (n < 4) {
        return false;
    }
    const uint8_t enc = d[0];
    size_t p = 1;
    if (version == 2) {
        p += 3;  // 图像格式 3 字节 (如 "JPG")
    } else {
        while (p < n && d[p] != 0) {  // MIME 以 \0 结尾
            p++;
        }
        p++;
    }
    if (p >= n) {
        return false;  // 缺图片类型字节
    }
    *out_type = d[p++];
    if (enc == 1 || enc == 2) {  // UTF-16 (v2.2 无 BOM / v2.3+ 带 BOM)
        while (p + 1 < n && !(d[p] == 0 && d[p + 1] == 0)) {
            p += 2;
        }
        p += 2;
    } else {
        while (p < n && d[p] != 0) {
            p++;
        }
        p++;
    }
    if (p >= n) {
        return false;  // 无图像数据
    }
    *out_img = d + p;
    *out_size = n - p;
    return true;
}

}  // namespace

uint8_t* Id3ReadCover(const char* path, size_t* out_size) {
    if (path == nullptr || out_size == nullptr) {
        return nullptr;
    }
    *out_size = 0;

    FILE* fp = fopen(path, "rb");
    if (fp == nullptr) {
        return nullptr;
    }

    uint8_t header[10];
    if (fread(header, 1, sizeof(header), fp) != sizeof(header) ||
        memcmp(header, "ID3", 3) != 0) {
        fclose(fp);
        return nullptr;  // 无 ID3v2 标签
    }
    const uint8_t version = header[3];
    const uint8_t flags = header[5];
    const uint32_t tag_size = ReadSyncSafe32(&header[6]);
    /* 支持 v2.2-v2.4; 整体 unsynchronisation (0x80) 会改写字节序列, 罕见, 放弃 */
    if (version < 2 || version > 4 || tag_size < 10 || tag_size > kMaxTagSize ||
        (flags & 0x80)) {
        fclose(fp);
        return nullptr;
    }

    uint8_t* tag = (uint8_t*)heap_caps_malloc(tag_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (tag == nullptr) {
        fclose(fp);
        return nullptr;
    }
    if (fread(tag, 1, tag_size, fp) != tag_size) {
        heap_caps_free(tag);
        fclose(fp);
        return nullptr;  // 标签被截断
    }
    fclose(fp);

    /* 扩展头: v2.3 尺寸为 BE 不含自身 4 字节, v2.4 为 syncsafe 含自身 */
    size_t pos = 0;
    if (flags & 0x40) {
        if (version == 2) {
            heap_caps_free(tag);  // v2.2 的 bit6 是整体压缩标志, 不支持
            return nullptr;
        }
        if (tag_size < 4) {
            heap_caps_free(tag);
            return nullptr;
        }
        pos = (version == 4) ? (size_t)ReadSyncSafe32(tag) : 4 + (size_t)ReadBe32(tag);
        if (pos > tag_size) {
            heap_caps_free(tag);
            return nullptr;
        }
    }

    uint8_t* best = nullptr;      // 图片类型 3 (front cover) 优先
    size_t best_size = 0;
    uint8_t* fallback = nullptr;  // 其它类型的首个 JPEG 兜底
    size_t fallback_size = 0;
    const size_t frame_header = (version == 2) ? 6 : 10;

    while (pos + frame_header <= tag_size) {
        const uint8_t* f = tag + pos;
        if (f[0] == 0) {
            break;  // 填充区, 帧表结束
        }

        char id[5] = {0};
        uint32_t frame_size = 0;
        bool usable = true;
        if (version == 2) {
            memcpy(id, f, 3);
            frame_size = ReadBe24(f + 3);
        } else {
            memcpy(id, f, 4);
            frame_size = (version == 4) ? ReadSyncSafe32(f + 4) : ReadBe32(f + 4);
            /* 需额外解码处理的帧直接跳过:
             * v2.3: 压缩(0x80)/加密(0x40)/分组(0x20);
             * v2.4: 分组(0x40)/压缩(0x08)/加密(0x04)/帧级 unsync(0x02)/数据长度(0x01) */
            if ((version == 3 && (f[9] & 0xE0)) || (version == 4 && (f[9] & 0x4F))) {
                usable = false;
            }
        }
        if (frame_size == 0 || pos + frame_header + frame_size > tag_size) {
            break;  // 帧表损坏
        }

        if (usable && ((version == 2 && strncmp(id, "PIC", 3) == 0) ||
                       (version >= 3 && strcmp(id, "APIC") == 0))) {
            uint8_t pic_type = 0;
            const uint8_t* img = nullptr;
            size_t img_size = 0;
            if (LocatePicture(version, f + frame_header, frame_size, &pic_type, &img, &img_size) &&
                IsJpeg(img, img_size)) {
                if (pic_type == 3) {
                    best = CopyToPsram(img, img_size);
                    if (best != nullptr) {
                        best_size = img_size;
                        break;  // 前置封面已找到, 不再继续
                    }
                } else if (fallback == nullptr) {
                    fallback = CopyToPsram(img, img_size);
                    if (fallback != nullptr) {
                        fallback_size = img_size;
                    }
                }
            }
        }
        pos += frame_header + frame_size;
    }

    heap_caps_free(tag);
    if (best != nullptr) {
        *out_size = best_size;
        ESP_LOGI(TAG, "封面: %u 字节 (front cover)", (unsigned)best_size);
        return best;
    }
    if (fallback != nullptr) {
        *out_size = fallback_size;
        ESP_LOGI(TAG, "封面: %u 字节 (其它类型)", (unsigned)fallback_size);
        return fallback;
    }
    return nullptr;
}
