#!/usr/bin/env python3
"""生成 gbk_utf8.cc: GBK(CP936) -> Unicode 映射表 + GbkToUtf8() 实现

用法:
    python main/boards/esp32s31-coreboard-nau88c10/gen_gbk_table.py

输出 (覆盖写):
    main/boards/esp32s31-coreboard-nau88c10/gbk_utf8.cc

表结构: 首字节 0x81-0xFE (126 行) x 尾字节 0x40-0xFE 去 0x7F (190 列),
共 23940 项 uint16 (约 47KB flash); 0 表示该组合在 CP936 中无定义。
"""
import os

ROWS = 126  # 0x81..0xFE
COLS = 190  # 0x40..0xFE, 跳过 0x7F

HEADER = r'''/* 本文件由 gen_gbk_table.py 自动生成, 勿手改; 重新生成:
 *   python main/boards/esp32s31-coreboard-nau88c10/gen_gbk_table.py
 *
 * GBK(CP936) 双字节区 -> Unicode 映射表:
 *   首字节 0x81-0xFE (126 行) x 尾字节 0x40-0xFE 去 0x7F (190 列) = 23940 项
 * 索引: (b1-0x81)*190 + (b2 < 0x7F ? b2-0x40 : b2-0x41); 0 = 无定义
 */

#include "gbk_utf8.h"

#include <cstdint>
#include <cstring>

namespace {

constexpr int kGbkRows = 126;
constexpr int kGbkCols = 190;

const uint16_t kGbkToUnicode[kGbkRows * kGbkCols] = {
'''

TAIL = r'''};

void AppendUtf8(std::string& out, uint16_t uni) {
    if (uni < 0x80) {
        out.push_back((char)uni);
    } else if (uni < 0x800) {
        out.push_back((char)(0xC0 | (uni >> 6)));
        out.push_back((char)(0x80 | (uni & 0x3F)));
    } else {
        out.push_back((char)(0xE0 | (uni >> 12)));
        out.push_back((char)(0x80 | ((uni >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (uni & 0x3F)));
    }
}

}  // namespace

std::string GbkToUtf8(const char* src) {
    std::string out;
    if (src == nullptr) {
        return out;
    }
    out.reserve(strlen(src));
    const uint8_t* p = (const uint8_t*)src;
    while (*p != 0) {
        uint8_t b1 = p[0];
        if (b1 < 0x80) {  // ASCII 直通
            out.push_back((char)b1);
            ++p;
            continue;
        }
        if (b1 == 0x80) {  // CP936 单字节区: 欧元符号
            out += "\xE2\x82\xAC";
            ++p;
            continue;
        }
        uint16_t uni = 0;
        bool has_second = false;
        if (b1 <= 0xFE) {  // 防 0xFF 越界
            uint8_t b2 = p[1];
            if (b2 >= 0x40 && b2 != 0x7F && b2 <= 0xFE) {
                uni = kGbkToUnicode[(b1 - 0x81) * kGbkCols + (b2 < 0x7F ? b2 - 0x40 : b2 - 0x41)];
                has_second = true;
            }
        }
        if (uni != 0) {
            AppendUtf8(out, uni);
            p += 2;
        } else {  // 未定义组合 / 非法字节: '?' 兜底
            out.push_back('?');
            p += has_second ? 2 : 1;
        }
    }
    return out;
}
'''


def build_table():
    entries = []
    for b1 in range(0x81, 0xFF):
        for b2 in range(0x40, 0xFF):
            if b2 == 0x7F:
                continue
            try:
                ch = bytes((b1, b2)).decode("gbk")
                entries.append(ord(ch) if len(ch) == 1 else 0)
            except UnicodeDecodeError:
                entries.append(0)
    assert len(entries) == ROWS * COLS, len(entries)
    return entries


def main():
    entries = build_table()
    out_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "gbk_utf8.cc")
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(HEADER)
        for i in range(0, len(entries), 16):
            row = entries[i:i + 16]
            f.write("    " + ",".join("0x%04X" % v for v in row) + ",\n")
        f.write(TAIL)
    print("generated:", out_path)
    print("entries:", len(entries))


if __name__ == "__main__":
    main()
