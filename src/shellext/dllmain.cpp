#include "shellext.h"
#include <cwchar>

HMODULE g_hModule = nullptr;
long g_cObjCount = 0;

namespace {

long g_cRefDll = 0;

std::wstring ClsidToString(const CLSID& id) {
    wchar_t buf[40];
    StringFromGUID2(id, buf, 40);
    return buf;
}

const wchar_t* kHandlerKeys[] = {
    L"*\\shellex\\ContextMenuHandlers\\LinkShell",
    L"Directory\\shellex\\ContextMenuHandlers\\LinkShell",
    L"Directory\\Background\\shellex\\ContextMenuHandlers\\LinkShell",
    L"Drive\\shellex\\ContextMenuHandlers\\LinkShell"};

// 右键菜单只为所有用户安装，注册到 HKLM\Software\Classes。
bool SetRegistryKey(const std::wstring& key, const std::wstring& value) {
    HKEY h;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                        (L"Software\\Classes\\" + key).c_str(), 0, nullptr, 0,
                        KEY_WRITE | KEY_WOW64_64KEY, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(h, nullptr, 0, REG_SZ, (const BYTE*)value.c_str(),
                            (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}

bool SetRegistryValue(const std::wstring& key, const std::wstring& name,
                      const std::wstring& value) {
    HKEY h;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                        (L"Software\\Classes\\" + key).c_str(), 0, nullptr, 0,
                        KEY_WRITE | KEY_WOW64_64KEY, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(h, name.c_str(), 0, REG_SZ, (const BYTE*)value.c_str(),
                            (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}

void DeleteAllRegistrationKeys(HKEY root) {
    std::wstring clsid = ClsidToString(CLSID_LinkShellExt);
    RegDeleteTreeW(root, (L"Software\\Classes\\CLSID\\" + clsid).c_str());
    for (auto& h : kHandlerKeys)
        RegDeleteTreeW(root, (L"Software\\Classes\\" + std::wstring(h)).c_str());
}

// COM 类工厂。
class CClassFactory : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++m_ref; }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override;
    STDMETHODIMP LockServer(BOOL fLock) override {
        if (fLock) ++g_cRefDll;
        else --g_cRefDll;
        return S_OK;
    }
private:
    ULONG m_ref = 1;
};

} // namespace

// CreateInstance 在 context_menu.cpp 中定义（CreateLinkShellExt）。

STDMETHODIMP CClassFactory::CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) {
    if (pUnkOuter) return CLASS_E_NOAGGREGATION;
    IUnknown* obj = CreateLinkShellExt();
    if (!obj) return E_OUTOFMEMORY;
    HRESULT hr = obj->QueryInterface(riid, ppv);
    obj->Release();
    return hr;
}

// —— DLL 入口与导出 ——

BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) g_hModule = hInst;
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) {
    if (rclsid != CLSID_LinkShellExt) return CLASS_E_CLASSNOTAVAILABLE;
    CClassFactory* factory = new CClassFactory();
    if (!factory) return E_OUTOFMEMORY;
    HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    return (g_cRefDll == 0 && g_cObjCount == 0) ? S_OK : S_FALSE;
}

STDAPI DllRegisterServer() {
    std::wstring clsid = ClsidToString(CLSID_LinkShellExt);
    wchar_t path[MAX_PATH] = {0};
    GetModuleFileNameW(g_hModule, path, MAX_PATH);
    std::wstring dll = path;

    bool ok = true;
    ok &= SetRegistryKey(L"CLSID\\" + clsid, L"LinkShell Shell Extension");
    ok &= SetRegistryKey(L"CLSID\\" + clsid + L"\\InprocServer32", dll);
    ok &= SetRegistryValue(L"CLSID\\" + clsid + L"\\InprocServer32", L"ThreadingModel",
                           L"Apartment");

    for (auto& h : kHandlerKeys)
        ok &= SetRegistryKey(std::wstring(h), clsid);
    if (!ok) return E_FAIL;
    // 清理旧版写入 HKCU 的注册，避免重复菜单。
    DeleteAllRegistrationKeys(HKEY_CURRENT_USER);
    return S_OK;
}

STDAPI DllUnregisterServer() {
    DeleteAllRegistrationKeys(HKEY_LOCAL_MACHINE);
    DeleteAllRegistrationKeys(HKEY_CURRENT_USER);
    return S_OK;
}
