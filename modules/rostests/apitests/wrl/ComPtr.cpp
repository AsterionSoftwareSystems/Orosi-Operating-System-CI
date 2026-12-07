/*
 * PROJECT:     Orosi API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tests for Microsoft::WRL::ComPtr (wrl/client.h)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <windows.h>
#include <objidl.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

/* A reference-counted object implementing IPersistStream (and so IPersist). */
class CountedStream : public IPersistStream
{
public:
    LONG refs;
    LONG *destroyed;

    explicit CountedStream(LONG *destroyedFlag) : refs(1), destroyed(destroyedFlag) {}
    virtual ~CountedStream() { if (destroyed) ++*destroyed; }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IPersist) ||
            IsEqualIID(riid, IID_IPersistStream))
        {
            *ppv = static_cast<IPersistStream *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs); }
    STDMETHODIMP_(ULONG) Release() override
    {
        ULONG r = InterlockedDecrement(&refs);
        if (!r)
            delete this;
        return r;
    }
    STDMETHODIMP GetClassID(CLSID *clsid) override { *clsid = CLSID_NULL; return S_OK; }
    STDMETHODIMP IsDirty() override { return S_FALSE; }
    STDMETHODIMP Load(IStream *) override { return S_OK; }
    STDMETHODIMP Save(IStream *, BOOL) override { return S_OK; }
    STDMETHODIMP GetSizeMax(ULARGE_INTEGER *size) override { size->QuadPart = 0; return S_OK; }
};

/* An API with a typed out parameter, like the ones consumers pass &p to. */
static HRESULT GetPersistStream(CountedStream *source, IPersistStream **out)
{
    source->AddRef();
    *out = source;
    return S_OK;
}

/* An API with a void** out parameter, like CoCreateInstance. */
static HRESULT QueryVoid(IUnknown *source, REFIID riid, void **out)
{
    return source->QueryInterface(riid, out);
}

static void Test_Basics(void)
{
    LONG gone = 0;
    CountedStream *obj = new CountedStream(&gone);

    {
        ComPtr<IPersistStream> empty;
        ok(!empty, "default ComPtr is not empty\n");
        ok(empty.Get() == nullptr, "Get() = %p\n", empty.Get());
        ComPtr<IPersistStream> fromNull(nullptr);
        ok(fromNull == nullptr && nullptr == fromNull, "nullptr ComPtr compares non-null\n");

        ComPtr<IPersistStream> a(obj); /* AddRef */
        ok_long(obj->refs, 2);
        ok(a.Get() == obj, "Get() = %p, expected %p\n", a.Get(), obj);
        ok(!!a, "ComPtr is empty\n");
        ok(a != nullptr && nullptr != a, "ComPtr compares null\n");
        ok(a->IsDirty() == S_FALSE, "operator-> did not reach the object\n");

        ComPtr<IPersistStream> b(a); /* copy */
        ok_long(obj->refs, 3);
        ok(a == b, "copies differ\n");

        ComPtr<IPersist> base(a); /* converting copy */
        ok_long(obj->refs, 4);
        ok(base == a && a == base, "converted copy differs\n");

        ComPtr<IPersistStream> moved(static_cast<ComPtr<IPersistStream> &&>(b));
        ok_long(obj->refs, 4);
        ok(!b && moved.Get() == obj, "move did not transfer\n");

        ComPtr<IPersist> movedBase(static_cast<ComPtr<IPersistStream> &&>(moved));
        ok_long(obj->refs, 4);
        ok(!moved && movedBase.Get() == obj, "converting move did not transfer\n");

        /* assignment */
        ComPtr<IPersistStream> c;
        c = a;
        ok_long(obj->refs, 5);
        c = a; /* self-identical assignment keeps the count */
        ok_long(obj->refs, 5);
        c = nullptr;
        ok_long(obj->refs, 4);
        c = static_cast<IPersistStream *>(obj);
        ok_long(obj->refs, 5);
        ComPtr<IPersist> d;
        d = obj; /* converting raw assignment */
        ok_long(obj->refs, 6);
        d = a; /* converting ComPtr assignment, same object */
        ok_long(obj->refs, 6);
        d = static_cast<ComPtr<IPersistStream> &&>(c); /* converting move */
        ok_long(obj->refs, 5);
        ok(!c, "moved-from ComPtr is not empty\n");
        ComPtr<IPersistStream> e;
        e = static_cast<ComPtr<IPersistStream> &&>(a);
        ok_long(obj->refs, 5);
        ok(!a && e.Get() == obj, "move assignment did not transfer\n");

        /* Swap, both forms */
        ComPtr<IPersistStream> f;
        f.Swap(e);
        ok(!e && f.Get() == obj, "Swap(&) failed\n");
        f.Swap(static_cast<ComPtr<IPersistStream> &&>(e));
        ok(!f && e.Get() == obj, "Swap(&&) failed\n");

        /* ordering is by pointer */
        ComPtr<IPersistStream> none;
        ok(none < e, "operator< ordered null after an object\n");
        ok(!(e < e), "operator< is not strict\n");
    }
    ok_long(obj->refs, 1);
    obj->Release(); /* the reference new returned */
    ok_long(gone, 1);
}

static void Test_Ownership(void)
{
    LONG gone = 0;
    CountedStream *obj = new CountedStream(&gone); /* refs = 1, owned below */

    ComPtr<IPersistStream> p;
    p.Attach(obj); /* no AddRef */
    ok_long(obj->refs, 1);

    IPersistStream *raw = p.Detach(); /* no Release */
    ok(raw == obj && !p, "Detach failed\n");
    ok_long(obj->refs, 1);

    p.Attach(raw);
    ComPtr<IPersistStream> q(p);
    ok_long(obj->refs, 2);
    unsigned long left = q.Reset();
    ok_long((LONG)left, 1);
    ok(!q, "Reset left a pointer\n");
    ok(q.Reset() == 0, "Reset of an empty ComPtr returned non-zero\n");

    /* Attach over a held pointer releases the old one */
    LONG gone2 = 0;
    CountedStream *other = new CountedStream(&gone2);
    q.Attach(other);
    q.Attach(nullptr);
    ok_long(gone2, 1);

    /* GetAddressOf does not release; ReleaseAndGetAddressOf does */
    ok(*p.GetAddressOf() == obj, "GetAddressOf points elsewhere\n");
    const ComPtr<IPersistStream> &cp = p;
    ok(*cp.GetAddressOf() == obj, "const GetAddressOf points elsewhere\n");
    ok_long(obj->refs, 1);
    IPersistStream **slot = p.ReleaseAndGetAddressOf();
    ok(slot != nullptr && *slot == nullptr, "ReleaseAndGetAddressOf did not clear\n");
    ok_long(gone, 1);
}

static void Test_AddressOf(void)
{
    LONG gone = 0;
    CountedStream *obj = new CountedStream(&gone);
    ComPtr<CountedStream> owner;
    owner.Attach(obj);

    {
        /* &p as a typed out parameter */
        ComPtr<IPersistStream> p;
        ok(GetPersistStream(obj, &p) == S_OK, "typed out param failed\n");
        ok(p.Get() == obj, "typed out param not stored\n");
        ok_long(obj->refs, 2);
        /* reusing &p releases the old pointer first */
        ok(GetPersistStream(obj, &p) == S_OK, "second typed out param failed\n");
        ok_long(obj->refs, 2);

        /* &p as void** */
        ComPtr<IPersist> q;
        ok(QueryVoid(obj, IID_IPersist, &q) == S_OK, "void** out param failed\n");
        ok_long(obj->refs, 3);

        /* IID_PPV_ARGS(&p) */
        ComPtr<IPersistStream> r;
        ok(obj->QueryInterface(IID_PPV_ARGS(&r)) == S_OK, "IID_PPV_ARGS(&p) failed\n");
        ok(r.Get() == obj, "IID_PPV_ARGS did not store\n");
        ok_long(obj->refs, 4);

        /* IID_PPV_ARGS on a raw pointer still works */
        IPersist *rawp = nullptr;
        ok(obj->QueryInterface(IID_PPV_ARGS(&rawp)) == S_OK, "IID_PPV_ARGS(raw) failed\n");
        rawp->Release();

        /* ComPtrRef helpers and comparisons */
        ok((&r) != nullptr, "ComPtrRef compares null\n");
        ok(*(&r) == obj, "ComPtrRef operator* wrong\n");
        ok(*(&r).GetAddressOf() == obj, "ComPtrRef GetAddressOf wrong\n");
        ComPtr<IPersistStream> *self = &r;
        ok(self->Get() == obj, "ComPtrRef -> ComPtr* conversion wrong\n");
        ComPtr<IPersistStream> none;
        ok((&none) == nullptr && nullptr == (&none), "empty ComPtrRef compares non-null\n");
        ok((&r) == (void *)obj && (&none) != (void *)obj, "ComPtrRef void* compare wrong\n");
        ok((&r) == (&p), "ComPtrRef equal compare wrong\n");
        ok((&r) != (&none), "ComPtrRef unequal compare wrong\n");
        const ComPtr<IPersistStream> &cr = r;
        ok(*(&cr) == obj, "const ComPtrRef operator* wrong\n");
        const ComPtr<IPersistStream> *cself = &cr;
        ok(cself == &r && cself->Get() == obj, "const ComPtrRef conversion wrong\n");

        /* ComPtrRef to IUnknown** */
        IUnknown **asUnknown = &r;
        ok(asUnknown != nullptr && *asUnknown == nullptr, "IUnknown** conversion did not release\n");
        ok_long(obj->refs, 3);
    }
    ok_long(obj->refs, 1);
    owner.Reset();
    ok_long(gone, 1);
}

static void Test_QueryAndCopy(void)
{
    LONG gone = 0;
    ComPtr<IPersistStream> p;
    p.Attach(new CountedStream(&gone));
    CountedStream *obj = static_cast<CountedStream *>(p.Get());

    {
        /* As with a ComPtr<U>* */
        ComPtr<IPersist> base;
        ok(p.As(&base) == S_OK, "As(&ref) failed\n");
        ok(base.Get() == static_cast<IPersist *>(obj), "As did not store\n");
        ok_long(obj->refs, 2);
        ComPtr<IPersist> base2;
        ComPtr<IPersist> *pb2 = &base2;
        ok(p.As(pb2) == S_OK, "As(ComPtr*) failed\n");
        ok_long(obj->refs, 3);

        /* As into itself must not drop the object */
        ok(p.As(&p) == S_OK, "As into self failed\n");
        ok(p.Get() == obj, "As into self lost the object\n");
        ok_long(obj->refs, 3);

        /* As for an interface the object lacks */
        ComPtr<IStream> stream;
        ok(p.As(&stream) == E_NOINTERFACE, "As(missing) did not fail\n");
        ok(!stream, "As(missing) left a pointer\n");

        /* AsIID */
        ComPtr<IUnknown> unk;
        ok(p.AsIID(IID_IPersistStream, &unk) == S_OK, "AsIID failed\n");
        ok(unk.Get() == static_cast<IUnknown *>(obj), "AsIID did not store\n");
        ok_long(obj->refs, 4);
        ok(p.AsIID(IID_IStream, &unk) == E_NOINTERFACE, "AsIID(missing) did not fail\n");
        ok(!unk, "AsIID(missing) left a pointer\n");
        ok_long(obj->refs, 3);

        /* CopyTo(T**) */
        IPersistStream *copy = nullptr;
        ok(p.CopyTo(&copy) == S_OK && copy == obj, "CopyTo(T**) failed\n");
        ok_long(obj->refs, 4);
        copy->Release();
        ComPtr<IPersistStream> none;
        copy = obj;
        ok(none.CopyTo(&copy) == S_OK && copy == nullptr, "CopyTo from empty failed\n");

        /* CopyTo(REFIID, void**) */
        void *v = nullptr;
        ok(p.CopyTo(IID_IPersist, &v) == S_OK && v != nullptr, "CopyTo(riid) failed\n");
        ok_long(obj->refs, 4);
        static_cast<IUnknown *>(v)->Release();
        ok(p.CopyTo(IID_IStream, &v) == E_NOINTERFACE, "CopyTo(riid, missing) did not fail\n");

        /* CopyTo(U**) */
        IPersist *ip = nullptr;
        ok(p.CopyTo(&ip) == S_OK && ip != nullptr, "CopyTo(U**) failed\n");
        ok_long(obj->refs, 4);
        ip->Release();
    }
    ok_long(obj->refs, 1);
    p = nullptr;
    ok_long(gone, 1);
}

START_TEST(ComPtr)
{
    Test_Basics();
    Test_Ownership();
    Test_AddressOf();
    Test_QueryAndCopy();
}
