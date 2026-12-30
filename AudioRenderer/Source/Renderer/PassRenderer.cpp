#define NOMINMAX
#include <windows.h>
#include <dshow.h>
#include <new>

static_assert(sizeof(void*) == 8);
constexpr CLSID PassId = {0x0a7ad671,0x4ea4,0x40c7,{0xb4,0x53,0x33,0x83,0x88,0x40,0x5c,0xd5}};
static LONG liveLocks;

#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
#include "Renderer.h"

class PassFactory final : public IClassFactory {
    LONG refs = 1;
    bool page;
public:
    explicit PassFactory(bool isPage):page(isPage) { InterlockedIncrement(&liveLocks); }
    ~PassFactory() { InterlockedDecrement(&liveLocks); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** result) override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (id != IID_IUnknown && id != IID_IClassFactory) return E_NOINTERFACE;
        *result = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG count = InterlockedDecrement(&refs);
        if (!count) delete this;
        return count;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) InterlockedIncrement(&liveLocks);
        else InterlockedDecrement(&liveLocks);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID id, void** result) override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        if(page){
            auto instance=new(std::nothrow) CalibrationPage;
            if(!instance)return E_OUTOFMEMORY;
            HRESULT hr=instance->QueryInterface(id,result);
            instance->Release();
            return hr;
        }
        return Renderer::create(id, result);
    }
};

STDAPI DllGetClassObject(REFCLSID cls, REFIID iid, void** result) {
    if (!result) return E_POINTER;
    *result = nullptr;
    if (cls != PassId && cls != PageId) return CLASS_E_CLASSNOTAVAILABLE;
    auto factory = new (std::nothrow) PassFactory(cls==PageId);
    if (!factory) return E_OUTOFMEMORY;
    HRESULT hr = factory->QueryInterface(iid, result);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    return InterlockedCompareExchange(&liveLocks, 0, 0) ? S_FALSE : S_OK;
}


#include <dsound.h>
#include <string>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {
constexpr wchar_t Name[] = L"MPC Audio Renderer Edition";
struct Apartment {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

HRESULT RegisterCategory(IFilterMapper2* mapper) {
    REGPINTYPES types[] = {{&MEDIATYPE_Audio, &MEDIASUBTYPE_PCM},
                           {&MEDIATYPE_Audio, &MEDIASUBTYPE_IEEE_FLOAT}};
    REGFILTERPINS2 pin{};
    pin.dwFlags = REG_PINFLAG_B_RENDERER;
    pin.cInstances = 1;
    pin.nMediaTypes = ARRAYSIZE(types);
    pin.lpMediaType = types;
    REGFILTER2 info{};
    info.dwVersion = 2;
    info.dwMerit = MERIT_DO_NOT_USE; // Explicit selection only.
    info.cPins2 = 1;
    info.rgPins2 = &pin;
    ComPtr<IMoniker> moniker;
    HRESULT hr = mapper->RegisterFilter(PassId, Name, &moniker,
                                         &CLSID_AudioRendererCategory, nullptr, &info);
    if (FAILED(hr)) return hr;
    ComPtr<IPropertyBag> bag;
    hr = moniker->BindToStorage(nullptr, nullptr, IID_PPV_ARGS(&bag));
    if (FAILED(hr)) return hr;
    // MPC-BE skips the all-zero DSGuid. Use the default playback alias.
    wchar_t id[40]{};
    StringFromGUID2(DSDEVID_DefaultPlayback, id, ARRAYSIZE(id));
    VARIANT value{};
    value.vt = VT_BSTR;
    value.bstrVal = SysAllocString(id);
    if (!value.bstrVal) return E_OUTOFMEMORY;
    hr = bag->Write(L"DSGuid", &value);
    VariantClear(&value);
    return hr;
}

HRESULT ConfigurePage(bool install,const wchar_t* path){
    wchar_t id[40]{};
    StringFromGUID2(PageId,id,ARRAYSIZE(id));
    const std::wstring key=std::wstring(L"SOFTWARE\\Classes\\CLSID\\")+id;
    if(!install){
        auto rc=RegDeleteTreeW(HKEY_LOCAL_MACHINE,key.c_str());
        return rc==ERROR_FILE_NOT_FOUND?S_OK:HRESULT_FROM_WIN32(rc);
    }
    const auto server=key+L"\\InprocServer32";
    auto rc=RegSetKeyValueW(HKEY_LOCAL_MACHINE,server.c_str(),nullptr,REG_SZ,path,
        DWORD((lstrlenW(path)+1)*sizeof(wchar_t)));
    if(!rc)rc=RegSetKeyValueW(HKEY_LOCAL_MACHINE,server.c_str(),L"ThreadingModel",
        REG_SZ,L"Apartment",sizeof(L"Apartment"));
    return HRESULT_FROM_WIN32(rc);
}

HRESULT Configure(bool install) {
    Apartment com;
    if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE) return com.hr;
    ComPtr<IFilterMapper2> mapper;
    HRESULT hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&mapper));
    if (FAILED(hr)) return hr;
    wchar_t id[40]{};
    StringFromGUID2(PassId, id, ARRAYSIZE(id));
    const std::wstring key = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + id;
    if (!install) {
        hr = mapper->UnregisterFilter(&CLSID_AudioRendererCategory, nullptr, PassId);
        if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) return hr;
        hr=ConfigurePage(false,nullptr);
        if(FAILED(hr))return hr;
        auto rc = RegDeleteTreeW(HKEY_LOCAL_MACHINE, key.c_str());
        return rc == ERROR_FILE_NOT_FOUND ? S_OK : HRESULT_FROM_WIN32(rc);
    }
    wchar_t path[32768]{};
    const DWORD count = GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), path, ARRAYSIZE(path));
    if (!count || count >= ARRAYSIZE(path)) return HRESULT_FROM_WIN32(GetLastError());
    HKEY cls{};
    DWORD disposition{};
    auto rc = RegCreateKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, nullptr, 0,
                              KEY_WRITE, nullptr, &cls, &disposition);
    if (rc != ERROR_SUCCESS) return HRESULT_FROM_WIN32(rc);
    rc = RegSetKeyValueW(cls, nullptr, nullptr, REG_SZ, Name, sizeof(Name));
    if (!rc) rc = RegSetKeyValueW(cls, L"InprocServer32", nullptr, REG_SZ, path,
                                  (count + 1) * sizeof(wchar_t));
    if (!rc) rc = RegSetKeyValueW(cls, L"InprocServer32", L"ThreadingModel", REG_SZ,
                                  L"Both", sizeof(L"Both"));
    RegCloseKey(cls);
    hr = rc ? HRESULT_FROM_WIN32(rc) : ConfigurePage(true,path);
    if(SUCCEEDED(hr))hr=RegisterCategory(mapper.Get());
    if (FAILED(hr) && disposition == REG_CREATED_NEW_KEY) {
        mapper->UnregisterFilter(&CLSID_AudioRendererCategory, nullptr, PassId);
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, key.c_str());
    }
    return hr;
}
}

STDAPI DllRegisterServer() { return Configure(true); }
STDAPI DllUnregisterServer() { return Configure(false); }

extern "C" void CALLBACK SpeakerSettingsW(HWND parent,HINSTANCE,LPWSTR,int){
    CalibrationDialog ui;
    ui.load();
    if(!initAudioControls() || DialogBoxParamW(calibrationModule(),MAKEINTRESOURCEW(ID_STANDALONE),parent,
        CalibrationDialog::hostProc,reinterpret_cast<LPARAM>(&ui))==-1)
        MessageBoxW(parent,L"Could not open speaker settings.",Name,MB_ICONERROR);
}
