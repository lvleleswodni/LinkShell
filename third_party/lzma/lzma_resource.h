#pragma once

/*
 * ============================================================================
 * 通用可复用模块：Windows 内嵌资源的 LZMA 压缩与运行时解压（Win32 / C++17）
 * ============================================================================
 *
 * 【解决什么问题】
 * Windows 单文件 EXE 如果直接以 RT_RCDATA 内嵌大量资源（目录模板、DLL、EXE、
 * 固件镜像等），这些资源在 EXE 中是原样存储的，体积会很大。
 * 本模块在【构建阶段】用 LZMA 压缩资源，在【运行阶段】按需解压到内存缓冲区
 * 或写出为临时文件，程序仍然是单进程、单 EXE，不引入外层自解压壳。
 *
 * 【实测效果（供估算，数据来自一次实际改造）】
 * 某 Win32 C++ 项目直接内嵌的原始资源约 24.7 MB：
 *   压缩前 EXE：约 28.2 MB
 *   仅压缩内嵌资源 + 发布链接去掉调试信息/符号：约 8.3 MB（约减少 70%）
 * 其中压缩后的资源数据约 7.09 MB，程序代码及运行库约 0.8 MB。
 * 若希望进一步逼近纯 7z 整包压缩率（约 7 MB），必须连 PE 代码本身一起压缩
 * （UPX/自解压壳），会带来杀软误报、进程层级、命令行退出码转发等问题，通常
 * 不如“只压缩内嵌资源”划算。
 *
 * 【数据格式：LZMA_Alone】
 * 使用 7-Zip 官方 LZMA SDK 的 lzma.exe 默认编码输出：
 *   lzma.exe e 输入文件 输出文件.lzma
 * 文件头共 13 字节：
 *   [0..4]   5 字节 LZMA 属性（lc/lp/pb 与字典大小）
 *   [5..12]  8 字节小端无符号整数：解压后的原始大小
 *   [13..]   压缩数据
 * 本模块要求必须带已知原始大小（lzma.exe 的默认行为）；不支持大小为
 * 0xFFFFFFFFFFFFFFFF 的未知大小流，也不解析 .xz / .7z 容器。
 *
 * 【依赖准备（4 步）】
 * 1. 从 7-Zip 官方 LZMA SDK（如 lzma2606.7z，Public Domain 公有领域）复制：
 *      C/LzmaDec.c、C/LzmaDec.h、C/7zTypes.h、C/Compiler.h、C/Precomp.h
 *    到项目 third_party/lzma/；并把 bin/x64/lzma.exe 放到同一目录
 *    （lzma.exe 只在构建阶段压缩资源时使用，不会被嵌入 EXE）。
 *    本参考目录下的 lzma/ 已备好这 6 个文件，可直接复制到新项目使用。
 * 2. 把本目录的 lzma_resource.h / lzma_resource.cpp 加入项目。
 * 3. 把 lzma/LzmaDec.c 作为 C 文件编译（gcc），lzma_resource.cpp 按 C++17
 *    编译，编译选项加上 -Ithird_party/lzma。
 * 4. 资源脚本（.rc）引用构建阶段生成的 *.lzma 文件，windres 编译 UTF-8 源文件
 *    时使用 -c 65001。
 *
 * 【构建阶段：压缩 + 嵌入资源】
 * 在 Makefile 中（完整可复制片段见本目录 example_Makefile.fragment）：
 *   build/lzma/%.lzma: assets/% third_party/lzma/lzma.exe
 *       @mkdir -p $(dir $@)
 *       third_party/lzma/lzma.exe e $< $@
 * 资源脚本中（完整片段见 example_resources.rc）：
 *   IDR_TOOL RCDATA "../build/lzma/tool.exe.lzma"
 *
 * 【运行阶段调用示例】
 * // 示例 1：从当前 EXE 的 RT_RCDATA 解压并写出为文件（工具/DLL/模板镜像）
 * bool ok = LzmaResource::ExtractRcDataToFile(nullptr, IDR_TOOL, L"C:\\Temp\\tool.exe");
 *
 * // 示例 2：解压到内存后自行解析（如内存归档、配置模板等）
 * std::vector<uint8_t> data;
 * if (LzmaResource::LoadRcData(nullptr, IDR_TPL_ARCHIVE, data)) {
 *     // 直接读取 data.data() / data.size()
 * }
 *
 * // 示例 3：已经拿到压缩字节（来自文件、内存或网络）时
 * std::vector<uint8_t> out;
 * bool ok = LzmaResource::DecompressAlone(compressed, compressedSize, out);
 *
 * 【行为、限制与注意事项】
 * - hModule 传 nullptr 表示当前进程的主模块（EXE）；也可传某个 DLL 的 HMODULE。
 * - 资源类型固定为 RT_RCDATA，resourceId 为整数形式的资源 ID。
 * - 全部采用“一次性解压到内存”：内存峰值约等于“解压后大小 + 压缩数据大小”，
 *   适合几 MB 到几十 MB 的模板、工具与镜像；特别大的数据请改用分块/流式格式。
 * - 默认限制解压后最大 512 MB，避免资源损坏或误用造成异常内存分配；
 *   可传 maxUnpackSize 调整，传 0 表示不限制。
 * - 仅用于解压编译时嵌入的可信资源，不要直接用于不可信的外部上传文件。
 * - 解压失败时 out 会被清空；写出文件失败时本模块会删除不完整的目标文件。
 * - 兼容性：调用方需要 C++ 异常支持（std::vector 分配失败时本模块会捕获并返回
 *   false）；LZMA SDK 解码器本身是纯 C，可在 MinGW-w64 / MSVC 下编译。
 * - LzmaDecode 简化接口会把输出缓冲区同时当作 LZMA 字典使用，因此必须一次提供
 *   完整大小的输出缓冲区（本模块已按文件头中的原始大小分配）。
 * - LZMA SDK 由 Igor Pavlov 放入公有领域，可商用、可闭源分发；保留源码头部的
 *   版权/公有领域声明即可。
 * - 发布体积优化建议（MinGW-w64 实测）：编译加 -Os -ffunction-sections
 *   -fdata-sections，链接加 -s -Wl,--gc-sections。可以去掉调试信息、符号表和
 *   未使用代码段，通常还能再省 2 MB 以上；不要漏掉 -s，否则 EXE 里会保留大量
 *   调试段。
 * ============================================================================
 */

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace LzmaResource {

// 解压 LZMA_Alone 格式数据（5 字节属性 + 8 字节原始大小 + 压缩流）。
// data/size 为压缩数据；out 返回解压后的完整数据；maxUnpackSize 为最大允许
// 解压字节数，0 表示不限制。
bool DecompressAlone(const uint8_t* data, size_t size, std::vector<uint8_t>& out,
                     uint64_t maxUnpackSize = 512ULL * 1024 * 1024);

// 读取模块中的 RT_RCDATA 压缩资源并解压到 out。
bool LoadRcData(HMODULE hModule, int resourceId, std::vector<uint8_t>& out,
                uint64_t maxUnpackSize = 512ULL * 1024 * 1024);

// 读取模块中的 RT_RCDATA 压缩资源，解压后写出到 destFilePath。
// 父目录需已存在；失败时返回 false 并尽量删除不完整文件。
bool ExtractRcDataToFile(HMODULE hModule, int resourceId, const std::wstring& destFilePath,
                         uint64_t maxUnpackSize = 512ULL * 1024 * 1024);

} // namespace LzmaResource
