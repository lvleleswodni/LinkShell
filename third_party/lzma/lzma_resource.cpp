#include "lzma_resource.h"
#include "LzmaDec.h"
#include <cstdlib>

/*
 * 本文件是 lzma_resource.h 的实现：
 * 1. 解析 lzma.exe 生成的 LZMA_Alone 13 字节头；
 * 2. 调用 LZMA SDK 的 LzmaDecode 一次性解压到 std::vector；
 * 3. 封装 Win32 RCDATA 资源的读取与文件写出。
 *
 * 详细格式说明、依赖准备、构建片段与注意事项见 lzma_resource.h 顶部注释。
 * 需要特别记住的三点：
 * - 资源必须由 lzma.exe 默认方式生成（带原始大小），不能是 .xz / .7z；
 * - 必须把 LzmaDec.c 一起编译并链接进来；
 * - 只对可信的内嵌资源使用本模块，maxUnpackSize 用于防止异常大分配。
 */

namespace LzmaResource {

namespace {

// LZMA SDK 解码器需要的最小分配器：直接用 malloc/free 即可。
void* LzmaAlloc(ISzAllocPtr, size_t size) {
    return malloc(size);
}

void LzmaFree(ISzAllocPtr, void* address) {
    free(address);
}

const ISzAlloc g_lzmaAlloc = { LzmaAlloc, LzmaFree };

} // namespace

bool DecompressAlone(const uint8_t* data, size_t size, std::vector<uint8_t>& out,
                     uint64_t maxUnpackSize) {
    out.clear();

    // LZMA_Alone 头：5 字节属性 + 8 字节小端原始大小
    const size_t kHeaderSize = LZMA_PROPS_SIZE + 8;
    if (!data || size < kHeaderSize) return false;

    uint64_t unpackSize = 0;
    for (int i = 0; i < 8; ++i) {
        unpackSize |= (uint64_t)data[LZMA_PROPS_SIZE + i] << (8 * i);
    }
    // 0 或全 1（0xFFFFFFFFFFFFFFFF）表示未知大小，本模块要求已知大小
    if (unpackSize == 0 || unpackSize == (uint64_t)-1) return false;
    if (maxUnpackSize > 0 && unpackSize > maxUnpackSize) return false;
    if (unpackSize > (uint64_t)(size_t)-1) return false;

    try {
        out.resize((size_t)unpackSize);
    } catch (...) {
        return false;
    }

    SizeT destLen = (SizeT)unpackSize;
    SizeT srcLen = (SizeT)(size - kHeaderSize);
    ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
    SRes res = LzmaDecode(out.data(), &destLen, data + kHeaderSize, &srcLen,
                          data, LZMA_PROPS_SIZE, LZMA_FINISH_END, &status, &g_lzmaAlloc);
    if (res != SZ_OK || destLen != (SizeT)unpackSize) {
        out.clear();
        return false;
    }
    return true;
}

bool LoadRcData(HMODULE hModule, int resourceId, std::vector<uint8_t>& out,
                uint64_t maxUnpackSize) {
    out.clear();

    // 显式转换：即使调用方未定义 UNICODE 宏，也固定使用宽字符 API 与 RT_RCDATA
    HRSRC hRes = FindResourceW(hModule, MAKEINTRESOURCEW(resourceId), (LPCWSTR)RT_RCDATA);
    if (!hRes) return false;

    DWORD size = SizeofResource(hModule, hRes);
    if (size == 0) return false;

    HGLOBAL hMem = LoadResource(hModule, hRes);
    if (!hMem) return false;

    const uint8_t* data = (const uint8_t*)LockResource(hMem);
    if (!data) return false;

    return DecompressAlone(data, (size_t)size, out, maxUnpackSize);
}

bool ExtractRcDataToFile(HMODULE hModule, int resourceId, const std::wstring& destFilePath,
                         uint64_t maxUnpackSize) {
    std::vector<uint8_t> data;
    if (!LoadRcData(hModule, resourceId, data, maxUnpackSize) || data.empty()) return false;

    HANDLE hFile = CreateFileW(destFilePath.c_str(), GENERIC_WRITE, 0, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    size_t writtenTotal = 0;
    bool ok = true;
    while (writtenTotal < data.size()) {
        DWORD written = 0;
        size_t remaining = data.size() - writtenTotal;
        // WriteFile 的写入长度参数是 DWORD，超过 2 GB 时分块写出
        DWORD chunk = (DWORD)(remaining > 0x7FFFFFFF ? 0x7FFFFFFF : remaining);
        if (!WriteFile(hFile, data.data() + writtenTotal, chunk, &written, NULL) || written == 0) {
            ok = false;
            break;
        }
        writtenTotal += written;
    }

    CloseHandle(hFile);
    if (!ok) {
        // 写出失败时删除半成品，避免调用方把不完整文件当成功结果
        DeleteFileW(destFilePath.c_str());
    }
    return ok;
}

} // namespace LzmaResource
