/*
 * PROJECT:     Orosi API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tests for Microsoft::WRL::RuntimeClass / Make (wrl/implements.h)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <windows.h>
#include <objidl.h>
#include <mmc.h>
#include <wrl/implements.h>

using namespace Microsoft::WRL;

static LONG g_destroyed;

/* ClassicCom object: a chained interface plus a plain one. */
class Stream final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IPersistStream, IPersist>,
                                         IClassFactory>
{
public:
    int value;

    Stream() : value(0) {}
    explicit Stream(int v) : value(v) {}
    ~Stream() { ++g_destroyed; }

    LONG Refs() { AddRef(); return (LONG)Release(); }

    STDMETHODIMP GetClassID(CLSID *clsid) override { *clsid = CLSID_NULL; return S_OK; }
    STDMETHODIMP IsDirty() override { return S_FALSE; }
    STDMETHODIMP Load(IStream *) override { return S_OK; }
    STDMETHODIMP Save(IStream *, BOOL) override { return S_OK; }
    STDMETHODIMP GetSizeMax(ULARGE_INTEGER *size) override { size->QuadPart = value; return S_OK; }
    STDMETHODIMP CreateInstance(IUnknown *, REFIID riid, void **ppv) override { return QueryInterface(riid, ppv); }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
};

/* Interfaces grouped with Implements, and an initializer for MakeAndInitialize. */
class Grouped : public RuntimeClass<RuntimeClassFlags<ClassicCom>, Implements<IPersistStream, IClassFactory>,
                                    IOleWindow>
{
public:
    HWND window;

    Grouped() : window(nullptr) {}
    ~Grouped() { ++g_destroyed; }

    HRESULT RuntimeClassInitialize(HWND w, HRESULT result)
    {
        window = w;
        return result;
    }

    STDMETHODIMP GetClassID(CLSID *clsid) override { *clsid = CLSID_NULL; return S_OK; }
    STDMETHODIMP IsDirty() override { return S_OK; }
    STDMETHODIMP Load(IStream *) override { return S_OK; }
    STDMETHODIMP Save(IStream *, BOOL) override { return S_OK; }
    STDMETHODIMP GetSizeMax(ULARGE_INTEGER *) override { return E_NOTIMPL; }
    STDMETHODIMP CreateInstance(IUnknown *, REFIID, void **) override { return E_NOTIMPL; }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
    STDMETHODIMP GetWindow(HWND *w) override { *w = window; return S_OK; }
    STDMETHODIMP ContextSensitiveHelp(BOOL) override { return S_OK; }
};

/* The snap-in shape the Management Renaissance host test uses. */
class SnapIn final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IComponentData, IComponent>
{
public:
    int dataInit, viewInit, dataDestroyed, viewDestroyed;

    SnapIn() : dataInit(0), viewInit(0), dataDestroyed(0), viewDestroyed(0) {}
    ~SnapIn() { ++g_destroyed; }
    LONG Refs() { AddRef(); return (LONG)Release(); }

    STDMETHODIMP Initialize(IUnknown *) override { ++dataInit; return S_OK; }
    STDMETHODIMP Initialize(IConsole *) override { ++viewInit; return S_OK; }
    STDMETHODIMP CreateComponent(IComponent **p) override { return QueryInterface(IID_PPV_ARGS(p)); }
    STDMETHODIMP QueryDataObject(MMC_COOKIE, DATA_OBJECT_TYPES, IDataObject **out) override { *out = nullptr; return E_NOTIMPL; }
    STDMETHODIMP GetResultViewType(MMC_COOKIE, LPOLESTR *type, long *opts) override { *type = nullptr; *opts = 0; return S_FALSE; }
    STDMETHODIMP GetDisplayInfo(SCOPEDATAITEM *) override { return S_OK; }
    STDMETHODIMP GetDisplayInfo(RESULTDATAITEM *) override { return S_OK; }
    STDMETHODIMP CompareObjects(IDataObject *, IDataObject *) override { return E_NOTIMPL; }
    STDMETHODIMP Notify(IDataObject *, MMC_NOTIFY_TYPE, LPARAM, LPARAM) override { return S_OK; }
    STDMETHODIMP Destroy(MMC_COOKIE) override { ++viewDestroyed; return S_OK; }
    STDMETHODIMP Destroy() override { ++dataDestroyed; return S_OK; }
};

/* Default flags: a WinRt class. */
class Inspectable : public RuntimeClass<IInspectable>
{
public:
    ~Inspectable() { ++g_destroyed; }
};

/* A classic interface listed first: IInspectable must still come from the IInspectable vtable. */
class Mixed : public RuntimeClass<RuntimeClassFlags<WinRtClassicComMix>, IPersist, IInspectable>
{
public:
    STDMETHODIMP GetClassID(CLSID *clsid) override { *clsid = CLSID_NULL; return S_OK; }
};

static void Test_Make(void)
{
    g_destroyed = 0;
    {
        ComPtr<Stream> s = Make<Stream>(7);
        ok(s != nullptr, "Make returned empty\n");
        ok(s->value == 7, "constructor argument not forwarded: %d\n", s->value);
        ok(s->Refs() == 1, "refs after Make = %ld\n", s->Refs());

        ComPtr<IPersistStream> ps;
        ok(s.As(&ps) == S_OK, "QI IPersistStream failed\n");
        ComPtr<IPersist> p;
        ok(s.As(&p) == S_OK, "QI IPersist (chained base) failed\n");
        ok(p.Get() == static_cast<IPersist *>(ps.Get()), "IPersist is not the IPersistStream vtable\n");
        ComPtr<IClassFactory> cf;
        ok(s.As(&cf) == S_OK, "QI IClassFactory failed\n");
        ok(s->Refs() == 4, "refs = %ld, expected 4\n", s->Refs());

        /* IUnknown identity is the same from every interface */
        ComPtr<IUnknown> u1, u2;
        ok(ps.As(&u1) == S_OK && cf.As(&u2) == S_OK, "QI IUnknown failed\n");
        ok(u1 == u2, "IUnknown identity differs: %p %p\n", u1.Get(), u2.Get());

        ComPtr<IOleWindow> none;
        ok(s.As(&none) == E_NOINTERFACE, "QI IOleWindow did not fail\n");
        ok(none == nullptr, "failed QI left a pointer\n");
        ok(s->QueryInterface(IID_IUnknown, nullptr) == E_POINTER, "QI(NULL) != E_POINTER\n");

        ComPtr<IInspectable> insp;
        ok(s.As(&insp) == E_NOINTERFACE, "ClassicCom class answers IInspectable\n");

        ULARGE_INTEGER size;
        ok(ps->GetSizeMax(&size) == S_OK && size.QuadPart == 7, "call through interface failed\n");
        ok(g_destroyed == 0, "destroyed early\n");
    }
    ok(g_destroyed == 1, "not destroyed after the last Release (%ld)\n", g_destroyed);

    {
        ComPtr<Stream> s = Make<Stream>();
        ok(s && s->value == 0, "default Make failed\n");
    }
    ok(g_destroyed == 2, "default object not destroyed\n");
}

static void Test_Implements(void)
{
    g_destroyed = 0;
    HWND fake = (HWND)(ULONG_PTR)0x1234;

    ComPtr<IOleWindow> w;
    HRESULT hr = MakeAndInitialize<Grouped>(&w, fake, S_OK);
    ok(hr == S_OK, "MakeAndInitialize hr = 0x%lx\n", hr);
    if (w)
    {
        HWND got = nullptr;
        ok(w->GetWindow(&got) == S_OK && got == fake, "initializer argument lost: %p\n", got);
        ComPtr<IPersistStream> ps;
        ComPtr<IClassFactory> cf;
        ok(w.As(&ps) == S_OK, "QI into Implements<> IPersistStream failed\n");
        ok(w.As(&cf) == S_OK, "QI into Implements<> IClassFactory failed\n");
        ComPtr<IPersist> p;
        ok(w.As(&p) == E_NOINTERFACE, "IPersist answered without ChainInterfaces\n");
    }
    w.Reset();
    ok(g_destroyed == 1, "Grouped not destroyed (%ld)\n", g_destroyed);

    IOleWindow *raw = (IOleWindow *)(ULONG_PTR)1;
    hr = MakeAndInitialize<Grouped>(&raw, fake, E_ABORT);
    ok(hr == E_ABORT, "failing initializer hr = 0x%lx\n", hr);
    ok(raw == nullptr, "out pointer not cleared on failure\n");
    ok(g_destroyed == 2, "object kept after failed initializer (%ld)\n", g_destroyed);
}

static void Test_SnapIn(void)
{
    g_destroyed = 0;
    {
        ComPtr<SnapIn> s = Make<SnapIn>();
        IComponentData *data = s.Get();
        ok(data->Initialize((IUnknown *)nullptr) == S_OK && s->dataInit == 1, "IComponentData::Initialize\n");

        ComPtr<IComponent> view;
        ok(data->CreateComponent(&view) == S_OK && view, "CreateComponent failed\n");
        ok(view->Initialize((IConsole *)nullptr) == S_OK && s->viewInit == 1, "IComponent::Initialize\n");
        ok(view->Destroy(0) == S_OK && s->viewDestroyed == 1, "IComponent::Destroy\n");
        ok(data->Destroy() == S_OK && s->dataDestroyed == 1, "IComponentData::Destroy\n");
        ok(view->Notify(nullptr, MMCN_SHOW, 0, 0) == S_OK && data->Notify(nullptr, MMCN_SHOW, 0, 0) == S_OK,
           "shared Notify\n");

        ComPtr<IUnknown> u1, u2;
        ok(view.As(&u1) == S_OK && s.As(&u2) == S_OK && u1 == u2, "identity differs between interfaces\n");
        ok(s->Refs() == 4, "refs = %ld\n", s->Refs());
    }
    ok(g_destroyed == 1, "snap-in not destroyed (%ld)\n", g_destroyed);
}

static void Test_WinRt(void)
{
    g_destroyed = 0;
    {
        ComPtr<Inspectable> obj = Make<Inspectable>();
        ComPtr<IInspectable> insp;
        ok(obj.As(&insp) == S_OK, "WinRt class does not answer IInspectable\n");
        TrustLevel level = FullTrust;
        ok(insp->GetTrustLevel(&level) == S_OK && level == BaseTrust, "trust level %d\n", level);
        ULONG count = 99;
        IID *iids = nullptr;
        ok(insp->GetIids(&count, &iids) == S_OK, "GetIids failed\n");
        CoTaskMemFree(iids);
        HSTRING name = (HSTRING)1;
        ok(insp->GetRuntimeClassName(&name) == E_NOTIMPL && name == nullptr, "GetRuntimeClassName\n");
    }
    ok(g_destroyed == 1, "WinRt object not destroyed (%ld)\n", g_destroyed);

    {
        ComPtr<Mixed> mixed = Make<Mixed>();
        ComPtr<IInspectable> insp;
        ok(mixed.As(&insp) == S_OK, "mixed class does not answer IInspectable\n");
        ok(insp.Get() == static_cast<IInspectable *>(mixed.Get()), "IInspectable is not the IInspectable vtable\n");
        TrustLevel level = FullTrust;
        ok(insp && insp->GetTrustLevel(&level) == S_OK && level == BaseTrust, "mixed trust level %d\n", level);
    }
}

START_TEST(Implements)
{
    Test_Make();
    Test_Implements();
    Test_SnapIn();
    Test_WinRt();
}
