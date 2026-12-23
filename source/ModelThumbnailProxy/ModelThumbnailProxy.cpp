// Thumbnail handler that forwards the file path to a renderer in another process.
//
// Windows gives isolated thumbnail handlers only a stream, so textures stored next to a
// model cannot be found. A handler that asks for the path is loaded into Explorer itself,
// where a 3D renderer must not run. This DLL is therefore minimal: it takes the path and
// calls ModelShellExtension.dll in a COM surrogate (dllhost.exe).

#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <propsys.h>
#include <new>
#include <string>
#include <initguid.h>

// {5B0D6C0E-3E0B-4B57-9A1D-6C2F0E7B41D1}
DEFINE_GUID(CLSID_ModelThumbnailProxy, 0x5b0d6c0e, 0x3e0b, 0x4b57, 0x9a, 0x1d, 0x6c, 0x2f, 0x0e, 0x7b, 0x41, 0xd1);
// {5B0D6C0E-3E0B-4B57-9A1D-6C2F0E7B41D2}
DEFINE_GUID(CLSID_ModelThumbnailServer, 0x5b0d6c0e, 0x3e0b, 0x4b57, 0x9a, 0x1d, 0x6c, 0x2f, 0x0e, 0x7b, 0x41, 0xd2);

namespace
{
constexpr DWORD kRenderTimeoutMs = 30000;
long g_references = 0;

void CALLBACK CancelRender(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER)
{
    CoCancelCall(static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(context)), 0);
}

// Cancels this thread's outgoing COM calls if the renderer hangs.
class CallTimeout
{
public:
    CallTimeout()
    {
        m_enabled = SUCCEEDED(CoEnableCallCancellation(nullptr));
        if (m_enabled)
        {
            m_timer = CreateThreadpoolTimer(CancelRender, reinterpret_cast<void*>(static_cast<ULONG_PTR>(GetCurrentThreadId())), nullptr);
        }
        if (m_timer)
        {
            ULARGE_INTEGER due;
            due.QuadPart = static_cast<ULONGLONG>(-static_cast<LONGLONG>(kRenderTimeoutMs) * 10000);
            FILETIME dueTime = { due.LowPart, due.HighPart };
            SetThreadpoolTimer(m_timer, &dueTime, 0, 0);
        }
    }
    ~CallTimeout()
    {
        if (m_timer)
        {
            SetThreadpoolTimer(m_timer, nullptr, 0, 0);
            WaitForThreadpoolTimerCallbacks(m_timer, TRUE);
            CloseThreadpoolTimer(m_timer);
        }
        if (m_enabled)
        {
            CoDisableCallCancellation(nullptr);
        }
    }

private:
    PTP_TIMER m_timer = nullptr;
    bool m_enabled = false;
};

class ThumbnailProxy : public IThumbnailProvider, public IInitializeWithItem, public IInitializeWithFile
{
public:
    ThumbnailProxy() { InterlockedIncrement(&g_references); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** object)
    {
        static const QITAB table[] = {
            QITABENT(ThumbnailProxy, IThumbnailProvider),
            QITABENT(ThumbnailProxy, IInitializeWithItem),
            QITABENT(ThumbnailProxy, IInitializeWithFile),
            { 0 },
        };
        return QISearch(this, table, riid, object);
    }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_references); }
    IFACEMETHODIMP_(ULONG) Release()
    {
        const long remaining = InterlockedDecrement(&m_references);
        if (remaining == 0)
        {
            delete this;
        }
        return remaining;
    }

    IFACEMETHODIMP Initialize(IShellItem* item, DWORD mode)
    {
        PWSTR path = nullptr;
        HRESULT hr = item ? item->GetDisplayName(SIGDN_FILESYSPATH, &path) : E_INVALIDARG;
        if (SUCCEEDED(hr))
        {
            hr = Initialize(path, mode);
            CoTaskMemFree(path);
        }
        return hr;
    }
    IFACEMETHODIMP Initialize(LPCWSTR path, DWORD)
    {
        if (!path || !*path)
        {
            return E_INVALIDARG;
        }
        try
        {
            m_path = path;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    IFACEMETHODIMP GetThumbnail(UINT size, HBITMAP* bitmap, WTS_ALPHATYPE* alphaType)
    {
        if (!bitmap || !alphaType)
        {
            return E_POINTER;
        }
        *bitmap = nullptr;
        *alphaType = WTSAT_UNKNOWN;
        if (m_path.empty())
        {
            return E_UNEXPECTED;
        }

        CallTimeout timeout;
        IInitializeWithFile* server = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_ModelThumbnailServer, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&server));
        if (SUCCEEDED(hr))
        {
            hr = server->Initialize(m_path.c_str(), STGM_READ);
            IThumbnailProvider* provider = nullptr;
            if (SUCCEEDED(hr))
            {
                hr = server->QueryInterface(IID_PPV_ARGS(&provider));
            }
            if (SUCCEEDED(hr))
            {
                hr = provider->GetThumbnail(size, bitmap, alphaType);
                provider->Release();
            }
            server->Release();
        }
        return hr;
    }

private:
    ~ThumbnailProxy() { InterlockedDecrement(&g_references); }

    long m_references = 1;
    std::wstring m_path;
};

class ProxyFactory : public IClassFactory
{
public:
    ProxyFactory() { InterlockedIncrement(&g_references); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** object)
    {
        static const QITAB table[] = { QITABENT(ProxyFactory, IClassFactory), { 0 } };
        return QISearch(this, table, riid, object);
    }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_references); }
    IFACEMETHODIMP_(ULONG) Release()
    {
        const long remaining = InterlockedDecrement(&m_references);
        if (remaining == 0)
        {
            delete this;
        }
        return remaining;
    }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** object)
    {
        *object = nullptr;
        if (outer)
        {
            return CLASS_E_NOAGGREGATION;
        }
        ThumbnailProxy* proxy = new (std::nothrow) ThumbnailProxy();
        if (!proxy)
        {
            return E_OUTOFMEMORY;
        }
        const HRESULT hr = proxy->QueryInterface(riid, object);
        proxy->Release();
        return hr;
    }
    IFACEMETHODIMP LockServer(BOOL lock)
    {
        lock ? InterlockedIncrement(&g_references) : InterlockedDecrement(&g_references);
        return S_OK;
    }

private:
    ~ProxyFactory() { InterlockedDecrement(&g_references); }
    long m_references = 1;
};
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** object)
{
    *object = nullptr;
    if (!IsEqualCLSID(clsid, CLSID_ModelThumbnailProxy))
    {
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    ProxyFactory* factory = new (std::nothrow) ProxyFactory();
    if (!factory)
    {
        return E_OUTOFMEMORY;
    }
    const HRESULT hr = factory->QueryInterface(riid, object);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow()
{
    return (g_references == 0) ? S_OK : S_FALSE;
}
