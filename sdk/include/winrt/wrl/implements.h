/*
 * PROJECT:     Orosi SDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows Runtime C++ Template Library object implementation
 *              (Microsoft::WRL::RuntimeClass, Implements, Make)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Clean-room implementation written from the publicly documented behaviour of
 * RuntimeClass, RuntimeClassFlags, Implements, ChainInterfaces, Make and
 * MakeAndInitialize. Self-contained: no C++ standard library headers.
 *
 * Provided: IUnknown (and, for WinRt classes, IInspectable) implementation
 * with a thread-safe reference count that starts at 1; QueryInterface over
 * the listed interfaces, ChainInterfaces bases and nested Implements lists;
 * Make / MakeAndInitialize; the InspectableClass macro.
 *
 * Not provided: weak references (IWeakReferenceSource) and FtmBase
 * aggregation (the InhibitWeakReference / InhibitFtmBase flags are accepted
 * and have no further effect), CloakedIid, MixIn, module object counting.
 *
 * Objects are allocated by a class-scope operator new that returns nullptr on
 * failure (it never throws), so Make returns an empty ComPtr and
 * MakeAndInitialize returns E_OUTOFMEMORY when memory runs out.
 */

#pragma once
#ifndef _WRL_IMPLEMENTS_H_
#define _WRL_IMPLEMENTS_H_

#ifndef __cplusplus
#error wrl/implements.h requires C++
#endif

#include <windows.h>
#include <unknwn.h>
#include <objbase.h>
#include <inspectable.h>
#include <winstring.h>
#include <wrl/client.h>

namespace Microsoft {
namespace WRL {

enum RuntimeClassType
{
    WinRt = 0x0001,
    ClassicCom = 0x0002,
    WinRtClassicComMix = WinRt | ClassicCom,
    InhibitWeakReference = 0x0004,
    Delegate = ClassicCom,
    InhibitFtmBase = 0x0008,
    InhibitRoOriginateError = 0x0010
};

template <unsigned int flags>
struct RuntimeClassFlags
{
    static const unsigned int value = flags;
};

template <typename I0, typename... Is> struct ChainInterfaces;
template <typename... Is> struct Implements;

namespace Details {

template <typename T> struct RemoveReference { typedef T type; };
template <typename T> struct RemoveReference<T &> { typedef T type; };
template <typename T> struct RemoveReference<T &&> { typedef T type; };

template <typename T>
inline T &&Forward(typename RemoveReference<T>::type &arg) noexcept
{
    return static_cast<T &&>(arg);
}

template <typename T>
inline T &&Forward(typename RemoveReference<T>::type &&arg) noexcept
{
    return static_cast<T &&>(arg);
}

/*
 * How one entry of an interface list behaves: the class it contributes as a
 * base, the IIDs it answers in QueryInterface, and how many IIDs GetIids
 * reports for it.
 */
template <typename I>
struct InterfaceTraits
{
    typedef I Base;
    static const unsigned long IidCount = 1;

    template <typename C>
    static bool CanCastTo(C *object, REFIID riid, void **ppv) noexcept
    {
        if (!IsEqualGUID(riid, __uuidof(I)))
            return false;
        *ppv = static_cast<I *>(object);
        return true;
    }

    template <typename C>
    static IUnknown *CastToUnknown(C *object) noexcept
    {
        return static_cast<I *>(object);
    }

    static void FillIids(IID *&out) noexcept { *out++ = __uuidof(I); }
};

/* Walks a list of entries (interfaces, ChainInterfaces, Implements). */
template <typename... Is> struct InterfaceList;

template <>
struct InterfaceList<>
{
    static const unsigned long IidCount = 0;

    template <typename C>
    static bool CanCastTo(C *, REFIID, void **) noexcept { return false; }

    static void FillIids(IID *&) noexcept {}
};

template <typename I0, typename... Is>
struct InterfaceList<I0, Is...>
{
    static const unsigned long IidCount = InterfaceTraits<I0>::IidCount + InterfaceList<Is...>::IidCount;

    template <typename C>
    static bool CanCastTo(C *object, REFIID riid, void **ppv) noexcept
    {
        return InterfaceTraits<I0>::CanCastTo(object, riid, ppv) ||
               InterfaceList<Is...>::CanCastTo(object, riid, ppv);
    }

    template <typename C>
    static IUnknown *CastToUnknown(C *object) noexcept
    {
        return InterfaceTraits<I0>::CastToUnknown(object);
    }

    static void FillIids(IID *&out) noexcept
    {
        InterfaceTraits<I0>::FillIids(out);
        InterfaceList<Is...>::FillIids(out);
    }
};

/* The bases of a ChainInterfaces after its first (most derived) interface. */
template <typename I0, typename... Is> struct ChainBases;

template <typename I0>
struct ChainBases<I0>
{
    static const unsigned long IidCount = 0;

    template <typename C>
    static bool CanCastTo(C *, REFIID, void **) noexcept { return false; }

    static void FillIids(IID *&) noexcept {}
};

template <typename I0, typename I1, typename... Is>
struct ChainBases<I0, I1, Is...>
{
    static_assert(__is_base_of(I1, I0), "ChainInterfaces: every later interface must be a base of the first");

    static const unsigned long IidCount = 1 + ChainBases<I0, Is...>::IidCount;

    template <typename C>
    static bool CanCastTo(C *object, REFIID riid, void **ppv) noexcept
    {
        if (IsEqualGUID(riid, __uuidof(I1)))
        {
            *ppv = static_cast<I1 *>(static_cast<I0 *>(object));
            return true;
        }
        return ChainBases<I0, Is...>::CanCastTo(object, riid, ppv);
    }

    static void FillIids(IID *&out) noexcept
    {
        *out++ = __uuidof(I1);
        ChainBases<I0, Is...>::FillIids(out);
    }
};

template <typename I0, typename... Is>
struct InterfaceTraits<ChainInterfaces<I0, Is...>>
{
    typedef ChainInterfaces<I0, Is...> Base;
    static const unsigned long IidCount = 1 + ChainBases<I0, Is...>::IidCount;

    template <typename C>
    static bool CanCastTo(C *object, REFIID riid, void **ppv) noexcept
    {
        if (IsEqualGUID(riid, __uuidof(I0)))
        {
            *ppv = static_cast<I0 *>(object);
            return true;
        }
        return ChainBases<I0, Is...>::CanCastTo(object, riid, ppv);
    }

    template <typename C>
    static IUnknown *CastToUnknown(C *object) noexcept
    {
        return static_cast<I0 *>(object);
    }

    static void FillIids(IID *&out) noexcept
    {
        *out++ = __uuidof(I0);
        ChainBases<I0, Is...>::FillIids(out);
    }
};

/* A flags argument inside an Implements list contributes nothing. */
template <unsigned int flags>
struct InterfaceTraits<RuntimeClassFlags<flags>>
{
    struct Base {};
    static const unsigned long IidCount = 0;

    template <typename C>
    static bool CanCastTo(C *, REFIID, void **) noexcept { return false; }

    static void FillIids(IID *&) noexcept {}
};

template <typename... Is>
struct InterfaceTraits<Implements<Is...>>
{
    typedef Implements<Is...> Base;
    static const unsigned long IidCount = InterfaceList<Is...>::IidCount;

    template <typename C>
    static bool CanCastTo(C *object, REFIID riid, void **ppv) noexcept
    {
        return InterfaceList<Is...>::CanCastTo(static_cast<Implements<Is...> *>(object), riid, ppv);
    }

    template <typename C>
    static IUnknown *CastToUnknown(C *object) noexcept
    {
        return InterfaceList<Is...>::CastToUnknown(static_cast<Implements<Is...> *>(object));
    }

    static void FillIids(IID *&out) noexcept { InterfaceList<Is...>::FillIids(out); }
};

/* IInspectable comes from the first listed interface that derives from it, never from a classic one. */
template <bool B> struct BoolTag {};

template <typename I>
struct InspectableOf
{
    static const bool has = __is_base_of(IInspectable, I);

    template <typename C>
    static IInspectable *CastIf(C *object, BoolTag<true>) noexcept { return static_cast<I *>(object); }
    template <typename C>
    static IInspectable *CastIf(C *, BoolTag<false>) noexcept { return nullptr; }
    template <typename C>
    static IInspectable *Cast(C *object) noexcept { return CastIf(object, BoolTag<has>()); }
};

template <typename... Is> struct InspectableList;

template <>
struct InspectableList<>
{
    static const bool has = false;

    template <typename C>
    static IInspectable *Cast(C *) noexcept { return nullptr; }
};

template <typename I0, typename... Is>
struct InspectableList<I0, Is...>
{
    static const bool has = InspectableOf<I0>::has || InspectableList<Is...>::has;

    template <typename C>
    static IInspectable *Cast(C *object) noexcept
    {
        IInspectable *found = InspectableOf<I0>::Cast(object);
        return found ? found : InspectableList<Is...>::Cast(object);
    }
};

template <typename I0, typename... Is>
struct InspectableOf<ChainInterfaces<I0, Is...>> : InspectableOf<I0>
{
};

template <unsigned int flags>
struct InspectableOf<RuntimeClassFlags<flags>>
{
    static const bool has = false;

    template <typename C>
    static IInspectable *Cast(C *) noexcept { return nullptr; }
};

template <typename... Is>
struct InspectableOf<Implements<Is...>>
{
    static const bool has = InspectableList<Is...>::has;

    template <typename C>
    static IInspectable *Cast(C *object) noexcept
    {
        return InspectableList<Is...>::Cast(static_cast<Implements<Is...> *>(object));
    }
};

/* Allocation used by Make: nullptr on failure, never throws. */
class MakeAllocator
{
public:
    static void *operator new(size_t size) noexcept { return HeapAlloc(GetProcessHeap(), 0, size); }
    static void operator delete(void *ptr) noexcept
    {
        if (ptr)
            HeapFree(GetProcessHeap(), 0, ptr);
    }
    static void *operator new(size_t, void *where) noexcept { return where; }
    static void operator delete(void *, void *) noexcept {}
};

/* IUnknown over an interface list; Inspectable selects the IInspectable members. */
template <unsigned int flags, bool Inspectable, typename... Is>
class RuntimeClassImpl : public InterfaceTraits<Is>::Base..., public MakeAllocator
{
    static_assert(sizeof...(Is) > 0, "RuntimeClass needs at least one interface");

    typedef InterfaceList<Is...> List;

protected:
    volatile LONG refCount_;

    RuntimeClassImpl() noexcept : refCount_(1) {}

public:
    virtual ~RuntimeClassImpl() noexcept {}

    STDMETHOD(QueryInterface)(REFIID riid, void **ppv)
    {
        if (ppv == nullptr)
            return E_POINTER;
        *ppv = nullptr;
        if (IsEqualGUID(riid, __uuidof(IUnknown)))
            *ppv = List::CastToUnknown(this);
        else if (!List::CanCastTo(this, riid, ppv))
            return E_NOINTERFACE;
        static_cast<IUnknown *>(*ppv)->AddRef();
        return S_OK;
    }

    STDMETHOD_(ULONG, AddRef)() { return InterlockedIncrement(&refCount_); }

    STDMETHOD_(ULONG, Release)()
    {
        ULONG ref = InterlockedDecrement(&refCount_);
        if (ref == 0)
            delete this;
        return ref;
    }

protected:
    /* For GetIids: the IIDs this class answers besides IUnknown/IInspectable. */
    static HRESULT AllocIids(ULONG *count, IID **iids) noexcept
    {
        if (count == nullptr || iids == nullptr)
            return E_POINTER;
        *count = 0;
        *iids = nullptr;
        IID *buffer = static_cast<IID *>(CoTaskMemAlloc(sizeof(IID) * List::IidCount));
        if (buffer == nullptr)
            return E_OUTOFMEMORY;
        IID *out = buffer;
        List::FillIids(out);
        *count = List::IidCount;
        *iids = buffer;
        return S_OK;
    }
};

template <unsigned int flags, typename... Is>
class RuntimeClassImpl<flags, true, Is...> : public RuntimeClassImpl<flags, false, Is...>
{
public:
    STDMETHOD(QueryInterface)(REFIID riid, void **ppv)
    {
        if (ppv != nullptr && IsEqualGUID(riid, __uuidof(IInspectable)))
        {
            IInspectable *inspectable = InspectableList<Is...>::Cast(this);
            *ppv = inspectable;
            if (inspectable == nullptr)
                return E_NOINTERFACE;
            inspectable->AddRef();
            return S_OK;
        }
        return RuntimeClassImpl<flags, false, Is...>::QueryInterface(riid, ppv);
    }

    STDMETHOD_(ULONG, AddRef)() { return RuntimeClassImpl<flags, false, Is...>::AddRef(); }

    STDMETHOD_(ULONG, Release)() { return RuntimeClassImpl<flags, false, Is...>::Release(); }

    STDMETHOD(GetIids)(ULONG *count, IID **iids)
    {
        return RuntimeClassImpl<flags, false, Is...>::AllocIids(count, iids);
    }

    /* Overridden by InspectableClass. */
    STDMETHOD(GetRuntimeClassName)(HSTRING *className)
    {
        if (className == nullptr)
            return E_POINTER;
        *className = nullptr;
        return E_NOTIMPL;
    }

    STDMETHOD(GetTrustLevel)(TrustLevel *trustLevel)
    {
        if (trustLevel == nullptr)
            return E_POINTER;
        *trustLevel = BaseTrust;
        return S_OK;
    }
};

} /* namespace Details */

/*
 * ChainInterfaces<Derived, Base1, ...>: the class derives from Derived only
 * and also answers QueryInterface for each listed base of Derived.
 */
template <typename I0, typename... Is>
struct ChainInterfaces : I0
{
};

/*
 * Implements<I...>: groups interfaces (and ChainInterfaces) so a list can be
 * nested inside a RuntimeClass. IUnknown is implemented by the RuntimeClass.
 */
template <typename... Is>
struct Implements : Details::InterfaceTraits<Is>::Base...
{
};

/*
 * RuntimeClass<I...>                         - a WinRt class (IInspectable)
 * RuntimeClass<RuntimeClassFlags<F>, I...>   - F selects WinRt / ClassicCom
 */
template <typename... Is>
class RuntimeClass : public Details::RuntimeClassImpl<WinRt, true, Is...>
{
};

template <unsigned int flags, typename... Is>
class RuntimeClass<RuntimeClassFlags<flags>, Is...>
    : public Details::RuntimeClassImpl<flags, (flags & WinRt) != 0, Is...>
{
};

/* Creates T (reference count 1) and returns it in a ComPtr; empty on failure. */
template <typename T, typename... Args>
ComPtr<T> Make(Args &&...args)
{
    ComPtr<T> object;
    object.Attach(new T(Details::Forward<Args>(args)...));
    return object;
}

/*
 * Creates T, calls T::RuntimeClassInitialize(args...) and on success returns
 * the requested interface. On failure the object is released.
 */
template <typename T, typename I, typename... Args>
HRESULT MakeAndInitialize(I **result, Args &&...args)
{
    static_assert(__is_base_of(I, T), "MakeAndInitialize: T must implement I");
    if (result == nullptr)
        return E_POINTER;
    *result = nullptr;
    ComPtr<T> object;
    object.Attach(new T());
    if (!object)
        return E_OUTOFMEMORY;
    HRESULT hr = object->RuntimeClassInitialize(Details::Forward<Args>(args)...);
    if (FAILED(hr))
        return hr;
    *result = object.Detach();
    return S_OK;
}

template <typename T, typename I, typename... Args>
HRESULT MakeAndInitialize(Details::ComPtrRef<ComPtr<I>> result, Args &&...args)
{
    return MakeAndInitialize<T, I>(result.ReleaseAndGetAddressOf(), Details::Forward<Args>(args)...);
}

} /* namespace WRL */
} /* namespace Microsoft */

/*
 * InspectableClass(name, trust): placed in a WinRt class body, supplies its
 * runtime class name and trust level.
 */
#define InspectableClass(runtimeClassName, trustLevel)                               \
public:                                                                              \
    STDMETHOD(GetRuntimeClassName)(HSTRING *className) override                      \
    {                                                                                \
        if (className == nullptr)                                                    \
            return E_POINTER;                                                        \
        const wchar_t *name_ = runtimeClassName;                                     \
        return WindowsCreateString(name_, static_cast<UINT32>(lstrlenW(name_)), className); \
    }                                                                                \
    STDMETHOD(GetTrustLevel)(TrustLevel *trustLevelOut) override                     \
    {                                                                                \
        if (trustLevelOut == nullptr)                                                \
            return E_POINTER;                                                        \
        *trustLevelOut = trustLevel;                                                 \
        return S_OK;                                                                 \
    }                                                                                \
private:

#endif /* _WRL_IMPLEMENTS_H_ */
