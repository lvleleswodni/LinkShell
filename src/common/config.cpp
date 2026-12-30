#include "config.h"
#include <shlobj.h>
#include <cwchar>
#include <ctime>

namespace ls {

namespace {

const wchar_t* kRegPath = L"Software\\LinkShell";

HKEY OpenConfigKey(bool create) {
    HKEY h = nullptr;
    if (create)
        RegCreateKeyExW(HKEY_CURRENT_USER, kRegPath, 0, nullptr, 0, KEY_READ | KEY_WRITE,
                        nullptr, &h, nullptr);
    else
        RegOpenKeyExW(HKEY_CURRENT_USER, kRegPath, 0, KEY_READ, &h);
    return h;
}

} // namespace

namespace Config {

std::wstring GetString(const std::wstring& name, const std::wstring& def) {
    HKEY h = OpenConfigKey(false);
    if (!h) return def;
    wchar_t buf[4096] = {0};
    DWORD size = sizeof(buf);
    DWORD type = 0;
    LONG r = RegQueryValueExW(h, name.c_str(), nullptr, &type, (LPBYTE)buf, &size);
    RegCloseKey(h);
    if (r != ERROR_SUCCESS || type != REG_SZ) return def;
    return buf;
}

void SetString(const std::wstring& name, const std::wstring& value) {
    HKEY h = OpenConfigKey(true);
    if (!h) return;
    RegSetValueExW(h, name.c_str(), 0, REG_SZ, (const BYTE*)value.c_str(),
                   (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
}

DWORD GetDword(const std::wstring& name, DWORD def) {
    HKEY h = OpenConfigKey(false);
    if (!h) return def;
    DWORD val = 0, size = sizeof(val), type = 0;
    LONG r = RegQueryValueExW(h, name.c_str(), nullptr, &type, (LPBYTE)&val, &size);
    RegCloseKey(h);
    if (r != ERROR_SUCCESS || type != REG_DWORD) return def;
    return val;
}

void SetDword(const std::wstring& name, DWORD value) {
    HKEY h = OpenConfigKey(true);
    if (!h) return;
    RegSetValueExW(h, name.c_str(), 0, REG_DWORD, (const BYTE*)&value, sizeof(value));
    RegCloseKey(h);
}

bool GetBool(const std::wstring& name, bool def) {
    return GetDword(name, def ? 1 : 0) != 0;
}

void SetBool(const std::wstring& name, bool value) {
    SetDword(name, value ? 1 : 0);
}

std::wstring GetInstallDir() {
    wchar_t common[MAX_PATH] = {0};
    std::wstring def = L"C:\\ProgramData\\LinkShell";
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, 0, common)))
        def = std::wstring(common) + L"\\LinkShell";

    std::wstring dir = GetString(L"InstallDir", L"");
    if (dir.empty()) return def;
    // 旧版本默认安装在当前用户目录，自动迁移到所有用户目录。
    wchar_t local[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local))) {
        std::wstring old = std::wstring(local) + L"\\LinkShell";
        if (_wcsicmp(dir.c_str(), old.c_str()) == 0) return def;
    }
    // 记录的目录已不存在（如旧版测试残留），视为无效并回落默认目录。
    DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        SetString(L"InstallDir", L"");
        return def;
    }
    return dir;
}

} // namespace Config

namespace Log {

bool IsEnabled() {
    return Config::GetBool(L"Logging", false);
}

void SetEnabled(bool on) {
    Config::SetBool(L"Logging", on);
}

void Write(const std::wstring& line) {
    if (!IsEnabled()) return;
    wchar_t tmp[MAX_PATH] = {0};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring file = std::wstring(tmp) + L"LinkShell.log";

    HANDLE h = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t ts[64];
    swprintf(ts, 64, L"[%04u-%02u-%02u %02u:%02u:%02u] ", st.wYear, st.wMonth,
             st.wDay, st.wHour, st.wMinute, st.wSecond);

    std::wstring full = ts + line + L"\r\n";
    DWORD written = 0;
    WriteFile(h, full.c_str(), (DWORD)(full.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(h);
}

} // namespace Log

} // namespace ls
