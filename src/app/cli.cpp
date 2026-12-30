#include "cli.h"
#include "resource.h"
#include "ui.h"
#include "../common/win_path.h"
#include "../common/link_core.h"
#include "../common/tree_ops.h"
#include "../common/config.h"
#include "../common/privilege.h"
#include "../../third_party/lzma/lzma_resource.h"
#include <cstdio>
#include <cwchar>
#include <vector>
#include <string>

namespace {

HANDLE g_out = INVALID_HANDLE_VALUE;
bool g_isConsole = false;

bool InitConsole() {
    // 标准输出句柄有效（重定向/管道）。
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE) {
        DWORD type = GetFileType(h);
        if (type != FILE_TYPE_UNKNOWN) {
            g_out = h;
            g_isConsole = (type == FILE_TYPE_CHAR);
            return true;
        }
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        g_out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (g_out && g_out != INVALID_HANDLE_VALUE) {
            g_isConsole = (GetFileType(g_out) == FILE_TYPE_CHAR);
            return true;
        }
    }
    g_out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr,
                        OPEN_EXISTING, 0, nullptr);
    g_isConsole = true;
    return g_out != INVALID_HANDLE_VALUE;
}

} // namespace

void CliPrint(const std::wstring& s) {
    if (g_out == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    if (g_isConsole) {
        WriteConsoleW(g_out, s.c_str(), (DWORD)s.size(), &written, nullptr);
    } else {
        // 写 UTF-8。
        int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0,
                                      nullptr, nullptr);
        if (len > 0) {
            std::vector<char> buf(len);
            WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), buf.data(), len,
                                nullptr, nullptr);
            WriteFile(g_out, buf.data(), (DWORD)len, &written, nullptr);
        }
    }
}

void CliPrintLine(const std::wstring& s) {
    CliPrint(s + L"\r\n");
}

namespace {

void PrintHelp() {
    CliPrintLine(L"LinkShell - 硬链接 / 目录联接 / 符号链接 / 卷挂载点");
    CliPrintLine(L"");
    CliPrintLine(L"用法: LinkShell.exe [命令] [参数]");
    CliPrintLine(L"  无参数启动图形界面。");
    CliPrintLine(L"");
    CliPrintLine(L"基础链接:");
    CliPrintLine(L"  --hardlink <源> <目标>");
    CliPrintLine(L"  --junction <源目录> <目标目录>");
    CliPrintLine(L"  --symlink <源> <目标> [--abs]");
    CliPrintLine(L"  --mount <卷名> <目标目录>");
    CliPrintLine(L"  --replace <新目标> <已有链接>");
    CliPrintLine(L"  --copy-link <源链接> <目标>");
    CliPrintLine(L"");
    CliPrintLine(L"目录树操作:");
    CliPrintLine(L"  --clone <源...> <目标目录> [--sym] [--crop|--unroll|--splice] [--backup]");
    CliPrintLine(L"  --copy <源...> <目标目录> [--crop|--unroll|--splice] [--backup] [--ads]");
    CliPrintLine(L"  --mirror <源...> <目标目录> [--crop|--unroll|--splice] [--backup]");
    CliPrintLine(L"");
    CliPrintLine(L"检查:");
    CliPrintLine(L"  --enum <文件>        枚举硬链接兄弟");
    CliPrintLine(L"  --info <路径>        显示链接属性");
    CliPrintLine(L"  --probefs <盘符>     探测文件系统");
    CliPrintLine(L"");
    CliPrintLine(L"外壳集成:");
    CliPrintLine(L"  --install-menu       使用默认配置静默添加右键菜单");
    CliPrintLine(L"  --uninstall-menu     使用默认配置静默删除右键菜单");
    CliPrintLine(L"");
    CliPrintLine(L"其他:");
    CliPrintLine(L"  --selftest           运行自检");
    CliPrintLine(L"  --version            显示版本");
    CliPrintLine(L"  --help               显示帮助");
}

// —— 自检框架 ——
struct TestCtx {
    std::wstring dir;
    int passed = 0;
    int failed = 0;

    void Check(bool ok, const std::wstring& name) {
        if (ok) {
            ++passed;
            CliPrintLine(L"[通过] " + name);
        } else {
            ++failed;
            CliPrintLine(L"[失败] " + name);
        }
    }
};

std::wstring T(TestCtx& c, const std::wstring& name) {
    return ls::JoinPath(c.dir, name);
}

bool WriteTestFile(const std::wstring& path, const std::string& content) {
    HANDLE h = CreateFileW(ls::ToLongPath(path).c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    ::WriteFile(h, content.c_str(), (DWORD)content.size(), &w, nullptr);
    CloseHandle(h);
    return true;
}

bool ReadTestFile(const std::wstring& path, std::string& content) {
    HANDLE h = CreateFileW(ls::ToLongPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD r = 0;
    content.clear();
    while (::ReadFile(h, buf, sizeof(buf), &r, nullptr) && r > 0)
        content.append(buf, r);
    CloseHandle(h);
    return true;
}

int RunSelftest() {
    CliPrintLine(L"LinkShell 自检开始");
    TestCtx c;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    c.dir = std::wstring(tmp) + L"LinkShell_selftest_" +
            std::to_wstring(GetCurrentProcessId());
    ls::CreateDirectoryRecursive(c.dir);

    // 1. 硬链接
    {
        std::wstring src = T(c, L"hard_a.txt");
        std::wstring link = T(c, L"hard_b.txt");
        WriteTestFile(src, "hello hardlink");
        auto r = ls::CreateHardlink(src, link, {});
        c.Check(r.ok, L"创建硬链接");
        DWORD ref = ls::GetHardlinkRefCount(src);
        c.Check(ref == 2, L"硬链接引用计数 == 2");
        std::vector<std::wstring> sibs;
        ls::EnumHardlinks(src, sibs);
        c.Check(sibs.size() >= 2, L"枚举硬链接兄弟");
    }

    // 2. 目录联接
    {
        std::wstring src = T(c, L"junc_target");
        std::wstring link = T(c, L"junc_link");
        ls::CreateDirectoryRecursive(src);
        WriteTestFile(ls::JoinPath(src, L"f.txt"), "x");
        auto r = ls::CreateJunction(src, link, {});
        c.Check(r.ok, L"创建目录联接");
        c.Check(ls::ProbeLinkType(link) == ls::LinkType::Junction, L"识别联接类型");
        ls::ReparseInfo info;
        ls::GetReparseInfo(link, info);
        bool targetOk = _wcsnicmp(info.target.c_str(), c.dir.c_str(), c.dir.size()) == 0;
        c.Check(targetOk, L"联接目标解析");
    }

    // 3. 符号链接（文件，相对）
    {
        std::wstring src = T(c, L"sym_src.txt");
        std::wstring link = T(c, L"sym_link.txt");
        WriteTestFile(src, "sym");
        auto r = ls::CreateSymlink(src, link, true, {});
        c.Check(r.ok, L"创建文件符号链接");
        ls::ReparseInfo info;
        if (ls::GetReparseInfo(link, info).ok)
            c.Check(info.type == ls::LinkType::SymlinkFile && info.relative,
                    L"符号链接相对目标");
        else
            c.Check(false, L"符号链接相对目标");
    }

    // 4. 符号链接（目录）
    {
        std::wstring src = T(c, L"sym_dir_src");
        std::wstring link = T(c, L"sym_dir_link");
        ls::CreateDirectoryRecursive(src);
        auto r = ls::CreateSymlink(src, link, true, {});
        c.Check(r.ok, L"创建目录符号链接");
    }

    // 5. Smart Copy（含内部联接重定向）
    {
        std::wstring src = T(c, L"sc_src");
        std::wstring inner = ls::JoinPath(src, L"inner");
        std::wstring junc = ls::JoinPath(src, L"junc");
        ls::CreateDirectoryRecursive(inner);
        WriteTestFile(ls::JoinPath(inner, L"data.txt"), "inner data");
        WriteTestFile(ls::JoinPath(src, L"top.txt"), "top");
        ls::CreateJunction(inner, junc, {});
        std::wstring dest = T(c, L"sc_dest");
        ls::TreeOptions opt;
        opt.outerPolicy = ls::OuterPolicy::Unroll;
        auto r = ls::SmartCopy({src}, dest, opt);
        c.Check(r.ok, L"Smart Copy");
        c.Check(ls::PathExists(ls::JoinPath(ls::JoinPath(dest, L"sc_src"), L"junc")),
                L"Smart Copy 内部联接重建");
    }

    // 6. 硬链接克隆
    {
        std::wstring src = T(c, L"clone_src");
        ls::CreateDirectoryRecursive(src);
        WriteTestFile(ls::JoinPath(src, L"a.txt"), "clone a");
        WriteTestFile(ls::JoinPath(src, L"b.txt"), "clone b");
        std::wstring dest = T(c, L"clone_dest");
        ls::TreeOptions opt;
        opt.cloneMode = ls::CloneMode::Hardlink;
        auto r = ls::CloneTree({src}, dest, opt);
        c.Check(r.ok, L"硬链接克隆");
        if (r.ok)
            c.Check(ls::GetHardlinkRefCount(ls::JoinPath(ls::JoinPath(dest, L"clone_src"),
                                                          L"a.txt")) >= 2,
                    L"克隆文件为硬链接");
    }

    // 7. Smart Mirror
    {
        std::wstring src = T(c, L"mirror_src");
        std::wstring dest = T(c, L"mirror_dest");
        ls::CreateDirectoryRecursive(src);
        WriteTestFile(ls::JoinPath(src, L"keep.txt"), "keep");
        ls::TreeOptions opt;
        auto r = ls::SmartMirror({src}, dest, opt);
        c.Check(r.ok, L"Smart Mirror");
        // 删除源中文件后再次镜像，目标应删除该文件。
        ls::DeleteLink(ls::JoinPath(src, L"keep.txt"));
        DeleteFileW(ls::ToLongPath(ls::JoinPath(src, L"keep.txt")).c_str());
        r = ls::SmartMirror({src}, dest, opt);
        c.Check(!ls::PathExists(ls::JoinPath(ls::JoinPath(dest, L"mirror_src"), L"keep.txt")),
                L"Smart Mirror 删除多余项");
    }

    // 8. 内嵌 Shell 扩展资源检测（若已构建）。
    {
        std::vector<uint8_t> dll;
        bool ok = LzmaResource::LoadRcData(nullptr, IDR_SHELL_EXT_DLL_LZMA, dll);
        if (ok && dll.size() > 2) {
            // PE 文件以 "MZ" 开头。
            bool mz = dll[0] == 'M' && dll[1] == 'Z';
            c.Check(mz, L"内嵌 Shell 扩展解压校验 (MZ)");
        } else {
            CliPrintLine(L"[跳过] 内嵌 Shell 扩展资源不存在（未构建 DLL）");
        }
    }

    CliPrintLine(L"");
    CliPrintLine(L"自检结果: 通过 " + std::to_wstring(c.passed) + L" 项, 失败 " +
                 std::to_wstring(c.failed) + L" 项");

    // 清理。
    struct Cleaner {
        std::wstring dir;
        void Walk(const std::wstring& p) {
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW(ls::ToLongPath(ls::JoinPath(p, L"*")).c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) return;
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                    continue;
                std::wstring q = ls::JoinPath(p, fd.cFileName);
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                    RemoveDirectoryW(ls::ToLongPath(q).c_str());
                    DeleteFileW(ls::ToLongPath(q).c_str());
                } else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    Walk(q);
                    RemoveDirectoryW(ls::ToLongPath(q).c_str());
                } else {
                    SetFileAttributesW(ls::ToLongPath(q).c_str(), FILE_ATTRIBUTE_NORMAL);
                    DeleteFileW(ls::ToLongPath(q).c_str());
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    } cleaner;
    cleaner.dir = c.dir;
    cleaner.Walk(c.dir);
    RemoveDirectoryW(ls::ToLongPath(c.dir).c_str());

    return c.failed == 0 ? 0 : 1;
}

// 打印链接信息。
int RunInfo(const std::wstring& path) {
    ls::ReparseInfo info;
    ls::OpResult r = ls::GetReparseInfo(path, info);
    if (!r.ok) {
        CliPrintLine(L"错误: " + r.error);
        return 1;
    }
    const wchar_t* typeNames[] = {L"普通文件/目录", L"硬链接", L"目录联接",
                                  L"文件符号链接", L"目录符号链接", L"卷挂载点"};
    CliPrintLine(L"路径: " + path);
    CliPrintLine(L"类型: " + std::wstring(typeNames[(int)info.type]));
    CliPrintLine(L"文件系统: " + ls::GetFileSystemName(path));
    if (info.type != ls::LinkType::None) {
        std::wstring relPrefix = info.relative ? L"(相对) " : L"";
        CliPrintLine(L"目标: " + relPrefix + info.target);
    }
    if (info.type == ls::LinkType::Hardlink || info.refCount > 1)
        CliPrintLine(L"引用计数: " + std::to_wstring(info.refCount));
    if (info.type == ls::LinkType::Hardlink) {
        std::vector<std::wstring> sibs;
        if (ls::EnumHardlinks(path, sibs).ok) {
            CliPrintLine(L"硬链接兄弟:");
            for (auto& s : sibs) CliPrintLine(L"  " + s);
        }
    }
    return 0;
}

// 供 Shell 扩展提权调用的静默批量创建：不创建控制台、不输出任何界面。
int RunSilentCreate(int argc, wchar_t** argv) {
    if (argc < 5) return 1;
    std::wstring type = argv[2];
    std::wstring destDir = argv[3];
    ls::LinkOptions opt;
    bool ok = true;
    for (int i = 4; i < argc; ++i) {
        std::wstring src = argv[i];
        std::wstring dst = ls::JoinPath(destDir, ls::GetFileName(src));
        ls::OpResult r;
        if (type == L"hardlink")
            r = ls::CreateHardlink(src, dst, opt);
        else if (type == L"junction")
            r = ls::CreateJunction(src, dst, opt);
        else if (type == L"symlink")
            r = ls::CreateSymlink(src, dst, true, opt);
        else
            return 1;
        if (!r.ok) ok = false;
    }
    return ok ? 0 : 1;
}

} // namespace

int RunCli(int argc, wchar_t** argv) {
    if (argc > 1 && wcscmp(argv[1], L"--silent-create") == 0)
        return RunSilentCreate(argc, argv);
    InitConsole();
    if (argc <= 1) {
        // 无参数：交给 GUI。
        return -1;
    }

    std::wstring cmd = argv[1];
    std::vector<std::wstring> args(argv + 2, argv + argc);

    if (cmd == L"--help" || cmd == L"-h" || cmd == L"/?") {
        PrintHelp();
        return 0;
    }
    if (cmd == L"--version" || cmd == L"-v") {
        CliPrintLine(L"LinkShell 1.0.0");
        return 0;
    }
    if (cmd == L"--selftest") {
        return RunSelftest();
    }
    if (cmd == L"--install-menu" || cmd == L"--uninstall-menu") {
        if (!args.empty()) {
            CliPrintLine(L"错误: " + cmd + L" 不接受参数。");
            return 1;
        }
        bool install = (cmd == L"--install-menu");
        std::wstring err = install ? InstallShellExtSilent(std::wstring())
                                   : UninstallShellExtSilent(std::wstring());
        if (!err.empty()) {
            CliPrintLine(L"错误: " + err);
            return 1;
        }
        CliPrintLine(install ? L"已添加右键菜单。" : L"已删除右键菜单。");
        return 0;
    }

    if (args.empty() && cmd != L"--enum" && cmd != L"--info") {
        CliPrintLine(L"错误: 缺少参数。使用 --help 查看用法。");
        return 1;
    }

    auto err = [](const ls::OpResult& r) {
        CliPrintLine(L"错误: " + r.error);
        return 1;
    };
    auto hasUnknownOpt = [&](bool allowAbs) {
        for (auto& a : args) {
            if (a.compare(0, 2, L"--") == 0 && !(allowAbs && a == L"--abs")) {
                CliPrintLine(L"错误: 未知选项: " + a);
                return true;
            }
        }
        return false;
    };
    if (cmd == L"--hardlink" || cmd == L"--junction" || cmd == L"--mount" ||
        cmd == L"--replace" || cmd == L"--copy-link" || cmd == L"--enum" ||
        cmd == L"--info" || cmd == L"--probefs") {
        if (hasUnknownOpt(false)) return 1;
    }
    if (cmd == L"--symlink" && hasUnknownOpt(true)) return 1;

    if (cmd == L"--hardlink") {
        if (args.size() < 2) { CliPrintLine(L"用法: --hardlink <源> <目标>"); return 1; }
        ls::OpResult r = ls::CreateHardlink(args[0], args[1], {});
        return r.ok ? 0 : err(r);
    }
    if (cmd == L"--junction") {
        if (args.size() < 2) { CliPrintLine(L"用法: --junction <源目录> <目标目录>"); return 1; }
        ls::OpResult r = ls::CreateJunction(args[0], args[1], {});
        return r.ok ? 0 : err(r);
    }
    if (cmd == L"--symlink") {
        if (args.size() < 2) { CliPrintLine(L"用法: --symlink <源> <目标> [--abs]"); return 1; }
        bool rel = true;
        for (auto& a : args) if (a == L"--abs") rel = false;
        ls::OpResult r = ls::CreateSymlink(args[0], args[1], rel, {});
        return r.ok ? 0 : err(r);
    }
    if (cmd == L"--mount") {
        if (args.size() < 2) { CliPrintLine(L"用法: --mount <卷名> <目标目录>"); return 1; }
        ls::OpResult r = ls::CreateMountPoint(args[0], args[1], {});
        return r.ok ? 0 : err(r);
    }
    if (cmd == L"--replace") {
        if (args.size() < 2) { CliPrintLine(L"用法: --replace <新目标> <已有链接>"); return 1; }
        ls::OpResult r = ls::ReplaceLinkTarget(args[1], args[0]);
        return r.ok ? 0 : err(r);
    }
    if (cmd == L"--copy-link") {
        if (args.size() < 2) { CliPrintLine(L"用法: --copy-link <源链接> <目标>"); return 1; }
        ls::OpResult r = ls::CopyReparsePoint(args[0], args[1], {});
        return r.ok ? 0 : err(r);
    }
    if (cmd == L"--enum") {
        if (args.empty()) { CliPrintLine(L"用法: --enum <文件>"); return 1; }
        std::vector<std::wstring> sibs;
        ls::OpResult r = ls::EnumHardlinks(args[0], sibs);
        if (!r.ok) return err(r);
        for (auto& s : sibs) CliPrintLine(s);
        return 0;
    }
    if (cmd == L"--info") {
        if (args.empty()) { CliPrintLine(L"用法: --info <路径>"); return 1; }
        return RunInfo(args[0]);
    }
    if (cmd == L"--probefs") {
        if (args.empty()) { CliPrintLine(L"用法: --probefs <盘符>"); return 1; }
        CliPrintLine(ls::GetFileSystemName(args[0]));
        return 0;
    }

    // 目录树操作：--clone/--copy/--mirror
    if (cmd == L"--clone" || cmd == L"--copy" || cmd == L"--mirror") {
        if (args.empty()) {
            CliPrintLine(L"错误: 缺少参数。使用 --help 查看用法。");
            return 1;
        }
        ls::TreeOptions opt;
        opt.outerPolicy = ls::OuterPolicy::Unroll;
        bool useSym = false;
        std::vector<std::wstring> positional;
        for (size_t i = 0; i < args.size(); ++i) {
            const std::wstring& a = args[i];
            if (a == L"--sym") useSym = true;
            else if (a == L"--crop") opt.outerPolicy = ls::OuterPolicy::Crop;
            else if (a == L"--unroll") opt.outerPolicy = ls::OuterPolicy::Unroll;
            else if (a == L"--splice") opt.outerPolicy = ls::OuterPolicy::Splice;
            else if (a == L"--backup") opt.backupMode = true;
            else if (a == L"--ads") opt.copyAds = true;
            else if (a.compare(0, 2, L"--") == 0) {
                CliPrintLine(L"错误: 未知选项: " + a);
                return 1;
            } else positional.push_back(a);
        }
        // 最后一个位置参数为目标目录，其余为源；选项可出现在任意位置。
        if (positional.size() < 2) {
            CliPrintLine(L"错误: 需要至少一个源和一个目标目录。");
            return 1;
        }
        std::wstring dest = positional.back();
        std::vector<std::wstring> sources(positional.begin(), positional.end() - 1);

        ls::OpResult r;
        if (cmd == L"--clone") {
            opt.cloneMode = useSym ? ls::CloneMode::Symlink : ls::CloneMode::Hardlink;
            r = ls::CloneTree(sources, dest, opt);
        } else if (cmd == L"--copy") {
            r = ls::SmartCopy(sources, dest, opt);
        } else {
            r = ls::SmartMirror(sources, dest, opt);
        }
        return r.ok ? 0 : err(r);
    }

    CliPrintLine(L"未知命令: " + cmd + L"。使用 --help 查看用法。");
    return 1;
}
