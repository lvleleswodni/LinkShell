#include "win_path.h"
#include <cwctype>
#include <algorithm>

namespace ls {

namespace {

bool IsDriveLetter(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

// 判断是否已是 \\?\ 前缀。
bool HasLongPrefix(const std::wstring& p) {
    return p.size() >= 4 && p[0] == L'\\' && p[1] == L'\\' && p[2] == L'?' && p[3] == L'\\';
}

bool HasUncPrefix(const std::wstring& p) {
    return p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\';
}

} // namespace

std::wstring TrimTrailingSlash(const std::wstring& path) {
    if (path.empty()) return path;
    if (path.size() == 3 && IsDriveLetter(path[0]) && path[1] == L':' && path[2] == L'\\')
        return path; // 盘符根
    std::wstring r = path;
    while (r.size() > 1 && (r.back() == L'\\' || r.back() == L'/')) {
        // 若去掉后只剩盘符根，则保留一个反斜杠。
        if (r.size() == 3 && IsDriveLetter(r[0]) && r[1] == L':') break;
        r.pop_back();
    }
    return r;
}

std::wstring ToLongPath(const std::wstring& path) {
    if (path.empty()) return path;
    if (HasLongPrefix(path)) return path;

    std::wstring p = path;
    std::replace(p.begin(), p.end(), L'/', L'\\');

    if (HasUncPrefix(p)) {
        // \\server\share\... -> \\?\UNC\server\share\...
        return L"\\\\?\\UNC\\" + p.substr(2);
    }
    // 相对路径不添加长路径前缀，避免破坏相对符号链接语义。
    if (!(p.size() >= 2 && IsDriveLetter(p[0]) && p[1] == L':')) return p;
    return L"\\\\?\\" + p;
}

std::wstring ToDisplayPath(const std::wstring& path) {
    if (path.compare(0, 8, L"\\\\?\\UNC\\") == 0) {
        return L"\\\\" + path.substr(8);
    }
    if (HasLongPrefix(path)) {
        return path.substr(4);
    }
    return path;
}

std::wstring GetFileName(const std::wstring& path) {
    std::wstring p = TrimTrailingSlash(path);
    std::replace(p.begin(), p.end(), L'/', L'\\');
    size_t pos = p.find_last_of(L'\\');
    if (pos == std::wstring::npos) return p;
    return p.substr(pos + 1);
}

std::wstring GetParentDir(const std::wstring& path) {
    std::wstring p = TrimTrailingSlash(ToDisplayPath(path));
    std::replace(p.begin(), p.end(), L'/', L'\\');
    if (p.size() == 2 && IsDriveLetter(p[0]) && p[1] == L':') return p + L"\\";
    size_t pos = p.find_last_of(L'\\');
    if (pos == std::wstring::npos) return L"";
    if (pos == 2 && IsDriveLetter(p[0]) && p[1] == L':') return p.substr(0, 3);
    return p.substr(0, pos);
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return name;
    std::wstring d = dir;
    if (d.back() != L'\\' && d.back() != L'/') d += L'\\';
    return d + name;
}

std::wstring GetExtension(const std::wstring& path) {
    std::wstring name = GetFileName(path);
    size_t pos = name.find_last_of(L'.');
    if (pos == std::wstring::npos || pos == 0) return L"";
    std::wstring ext = name.substr(pos);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) {
        return (wchar_t)std::towlower(c);
    });
    return ext;
}

std::wstring StripExtension(const std::wstring& path) {
    std::wstring name = GetFileName(path);
    size_t pos = name.find_last_of(L'.');
    if (pos == std::wstring::npos || pos == 0) return path;
    return path.substr(0, path.size() - (name.size() - pos));
}

bool PathExists(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(ToLongPath(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES;
}

bool IsDirectory(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(ToLongPath(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool IsFile(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(ToLongPath(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool GetVolumeSerial(const std::wstring& path, DWORD* serial) {
    if (!serial) return false;
    if (path.empty()) return false;
    std::wstring root;
    std::wstring disp = ToDisplayPath(path);
    bool hasRoot = disp.size() >= 2 && IsDriveLetter(disp[0]) && disp[1] == L':';
    bool isUnc = disp.compare(0, 2, L"\\\\") == 0;
    if (!hasRoot && !isUnc) {
        disp = ToDisplayPath(MakeAbsolute(path));
        hasRoot = disp.size() >= 2 && IsDriveLetter(disp[0]) && disp[1] == L':';
        isUnc = disp.compare(0, 2, L"\\\\") == 0;
    }
    if (hasRoot) {
        root = disp.substr(0, 3);
    } else if (isUnc) {
        root = disp + L"\\";
    } else {
        return false;
    }
    wchar_t fs[MAX_PATH + 1] = {0};
    DWORD maxLen = 0, flags = 0;
    return GetVolumeInformationW(root.c_str(), nullptr, 0, serial, &maxLen, &flags,
                                 fs, MAX_PATH + 1) != FALSE;
}

std::wstring GetFileSystemName(const std::wstring& path) {
    if (path.empty()) return L"";
    std::wstring disp = ToDisplayPath(path);
    std::wstring root;
    bool hasRoot = disp.size() >= 2 && IsDriveLetter(disp[0]) && disp[1] == L':';
    bool isUnc = disp.compare(0, 2, L"\\\\") == 0;
    if (!hasRoot && !isUnc) {
        disp = ToDisplayPath(MakeAbsolute(path));
        hasRoot = disp.size() >= 2 && IsDriveLetter(disp[0]) && disp[1] == L':';
        isUnc = disp.compare(0, 2, L"\\\\") == 0;
    }
    if (hasRoot) {
        root = disp.substr(0, 3);
    } else if (isUnc) {
        root = disp + L"\\";
    } else {
        return L"";
    }
    wchar_t fs[MAX_PATH + 1] = {0};
    if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr,
                               fs, MAX_PATH + 1))
        return L"";
    return fs;
}

std::wstring ResolveSubst(const std::wstring& path) {
    if (path.size() < 2 || !IsDriveLetter(path[0]) || path[1] != L':') return path;
    wchar_t drive[3] = {path[0], L':', L'\0'};
    wchar_t buf[MAX_PATH * 4] = {0};
    DWORD n = QueryDosDeviceW(drive, buf, MAX_PATH * 4);
    if (n == 0) return path;
    std::wstring target(buf);
    // 仅 subst 虚拟盘符（\??\X:\dir）需要解析，普通卷设备（\Device\...）返回原路径。
    if (target.compare(0, 4, L"\\??\\") != 0) return path;
    target = target.substr(4);
    if (target.empty()) return path;
    std::wstring rest = path.size() > 2 ? path.substr(2) : L"";
    return target + rest;
}

bool IsSameVolume(const std::wstring& a, const std::wstring& b) {
    DWORD sa = 0, sb = 0;
    if (!GetVolumeSerial(ResolveSubst(a), &sa)) return false;
    if (!GetVolumeSerial(ResolveSubst(b), &sb)) return false;
    return sa == sb;
}

std::wstring MakeAbsolute(const std::wstring& path) {
    if (path.empty()) return path;
    wchar_t buf[MAX_PATH * 8] = {0};
    DWORD n = GetFullPathNameW(ToLongPath(path).c_str(), MAX_PATH * 8, buf, nullptr);
    if (n == 0 || n >= MAX_PATH * 8) return ToDisplayPath(path);
    return ToDisplayPath(buf);
}

std::wstring MakeRelativePath(const std::wstring& fromDir, const std::wstring& targetPath) {
    std::wstring from = MakeAbsolute(ToDisplayPath(fromDir));
    std::wstring target = MakeAbsolute(ToDisplayPath(targetPath));

    // 跨卷无法生成相对路径。
    if (!IsSameVolume(from, target)) return target;

    std::replace(from.begin(), from.end(), L'/', L'\\');
    std::replace(target.begin(), target.end(), L'/', L'\\');

    auto split = [](const std::wstring& s) {
        std::vector<std::wstring> parts;
        size_t i = 0;
        while (i < s.size()) {
            size_t j = s.find(L'\\', i);
            if (j == std::wstring::npos) {
                parts.push_back(s.substr(i));
                break;
            }
            parts.push_back(s.substr(i, j - i));
            i = j + 1;
        }
        return parts;
    };

    std::vector<std::wstring> fp = split(from);
    std::vector<std::wstring> tp = split(target);

    size_t common = 0;
    while (common < fp.size() && common < tp.size() &&
           _wcsicmp(fp[common].c_str(), tp[common].c_str()) == 0)
        ++common;

    std::wstring rel;
    for (size_t k = common; k < fp.size(); ++k) rel += L"..\\";
    for (size_t k = common; k < tp.size(); ++k) {
        rel += tp[k];
        if (k + 1 < tp.size()) rel += L"\\";
    }
    if (rel.empty()) rel = L".";
    return rel;
}

std::vector<std::wstring> EnumVolumes() {
    std::vector<std::wstring> vols;
    wchar_t buf[MAX_PATH + 1] = {0};
    HANDLE h = FindFirstVolumeW(buf, MAX_PATH + 1);
    if (h == INVALID_HANDLE_VALUE) return vols;
    do {
        vols.push_back(buf);
    } while (FindNextVolumeW(h, buf, MAX_PATH + 1));
    FindVolumeClose(h);
    return vols;
}

std::wstring GetVolumeMountPoint(const std::wstring& volumeName) {
    // 卷设备名形如 \\?\Volume{GUID}（末尾带反斜杠）
    std::wstring v = volumeName;
    if (v.empty() || v.back() != L'\\') v += L'\\';
    DWORD len = 0;
    if (GetVolumePathNamesForVolumeNameW(v.c_str(), nullptr, 0, &len)) return L"";
    if (GetLastError() != ERROR_MORE_DATA || len == 0) return L"";
    std::vector<wchar_t> buf(len + 1);
    if (!GetVolumePathNamesForVolumeNameW(v.c_str(), buf.data(), len + 1, &len))
        return L"";
    // 返回第一个挂载点。
    std::wstring first = buf.data();
    return first;
}

bool CreateDirectoryRecursive(const std::wstring& path) {
    if (path.empty()) return false;
    std::wstring disp = ToDisplayPath(path);
    if (disp.size() >= 2 && IsDriveLetter(disp[0]) && disp[1] == L':' && disp.size() <= 3)
        return true;
    if (PathExists(path)) return IsDirectory(path);
    std::wstring parent = GetParentDir(disp);
    if (!parent.empty() && !PathExists(parent)) {
        if (!CreateDirectoryRecursive(parent)) return false;
    }
    return CreateDirectoryW(ToLongPath(disp).c_str(), nullptr) != FALSE ||
           PathExists(path);
}

} // namespace ls
