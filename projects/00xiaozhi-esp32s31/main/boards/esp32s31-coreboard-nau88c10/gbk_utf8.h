#ifndef GBK_UTF8_H_
#define GBK_UTF8_H_

#include <string>

/* GBK(CP936) -> UTF-8 转换 (仅用于界面显示)
 *
 * 背景: 本板 SD 卡由 Windows 写入的中文文件名是 GBK 字节 (LFN 或 8.3 短名)。
 * FatFS 代码页已配置为 CP936 (DBCS, 见 sdkconfig CONFIG_FATFS_CODEPAGE_936):
 * readdir() 对磁盘上的 LFN 原样输出 GBK 字节序列 (无法编码时回退 8.3 短名),
 * 直接按 UTF-8 显示会变成乱码。
 *
 * 用法约定:
 *  - 显示 (歌名/日志): 先经 GbkToUtf8() 转换再交给 LVGL / 日志;
 *  - 打开文件 (fopen): 必须使用原始字节路径, 不能先转换 (FatFS 按原字节匹配)。
 *
 * 实现: 内置 CP936 双字节区映射表 (0x81-0xFE x 0x40-0xFE, 共 23940 项,
 * 约 47KB flash, 见 gbk_utf8.cc / gen_gbk_table.py); 无法映射的字节输出 '?'。
 */
std::string GbkToUtf8(const char* src);

#endif  // GBK_UTF8_H_
