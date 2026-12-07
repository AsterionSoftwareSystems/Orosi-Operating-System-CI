/*
 * PROJECT:     Orosi SDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows Runtime C++ Template Library client smart pointer
 *              (Microsoft::WRL::ComPtr)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Clean-room implementation written from the publicly documented behaviour of
 * the ComPtr class template. Self-contained: it needs no C++ standard library
 * headers, only compiler intrinsics that Clang and MSVC both provide.
 *
 * Not provided: the weak-reference members (AsWeak, WeakRef) and the
 * operator-> wrapper that hides AddRef/Release (operator-> returns T*).
 */

#pragma once
#ifndef _WRL_CLIENT_H_
#define _WRL_CLIENT_H_

#ifndef __cplusplus
#error wrl/client.h requires C++
#endif

#include <windows.h>
#include <unknwn.h>
#include <objbase.h>

namespace Microsoft {
namespace WRL {

template <typename T> class ComPtr;

namespace Details {

template <bool Condition, typename T = void> struct EnableIf {};
template <typename T> struct EnableIf<true, T> { typedef T type; };

template <typename T, typename U> struct IsSame { static const bool value = false; };
template <typename T> struct IsSame<T, T> { static const bool value = true; };

/* U* converts implicitly to T* */
template <typename From, typename To> struct IsConvertible
{
    static const bool value = __is_convertible_to(From, To);
};

template <typename T>
inline void Swap(T &left, T &right) noexcept
{
    T tmp = left;
    left = right;
    right = tmp;
}

typedef decltype(nullptr) NullPtr;

/*
 * The object returned by ComPtr<T>::operator&. It stands in for the address of
 * the ComPtr: it converts to ComPtr<T>* (so As(&p) works), and to
 * T** / void** after releasing the current interface (so out parameters and
 * IID_PPV_ARGS(&p) work).
 */
template <typename T>
class ComPtrRef
{
public:
    typedef typename T::InterfaceType InterfaceType;

    explicit ComPtrRef(T *ptr) noexcept : ptr_(ptr) {}

    operator T *() const noexcept { return ptr_; }

    operator void **() const noexcept
    {
        return reinterpret_cast<void **>(ptr_->ReleaseAndGetAddressOf());
    }

    operator InterfaceType **() noexcept { return ptr_->ReleaseAndGetAddressOf(); }

    template <typename X = InterfaceType,
              typename EnableIf<!IsSame<X, IUnknown>::value &&
                                __is_base_of(IUnknown, X)>::type * = nullptr>
    operator IUnknown **() const noexcept
    {
        return reinterpret_cast<IUnknown **>(ptr_->ReleaseAndGetAddressOf());
    }

    InterfaceType *operator*() noexcept { return ptr_->Get(); }

    InterfaceType *const *GetAddressOf() const noexcept { return ptr_->GetAddressOf(); }

    InterfaceType **ReleaseAndGetAddressOf() noexcept { return ptr_->ReleaseAndGetAddressOf(); }

private:
    T *ptr_;
};

/* &p on a const ComPtr: no release, no writable out-parameter conversion. */
template <typename T>
class ComPtrRef<const T>
{
public:
    typedef typename T::InterfaceType InterfaceType;

    explicit ComPtrRef(const T *ptr) noexcept : ptr_(ptr) {}

    operator const T *() const noexcept { return ptr_; }

    InterfaceType *operator*() const noexcept { return ptr_->Get(); }

    InterfaceType *const *GetAddressOf() const noexcept { return ptr_->GetAddressOf(); }

private:
    const T *ptr_;
};

} /* namespace Details */

template <typename T>
class ComPtr
{
public:
    typedef T InterfaceType;

protected:
    InterfaceType *ptr_;

    template <typename U> friend class ComPtr;

    void InternalAddRef() const noexcept
    {
        if (ptr_ != nullptr)
            ptr_->AddRef();
    }

    unsigned long InternalRelease() noexcept
    {
        unsigned long ref = 0;
        T *temp = ptr_;
        if (temp != nullptr)
        {
            ptr_ = nullptr;
            ref = temp->Release();
        }
        return ref;
    }

public:
    /* construction */
    ComPtr() noexcept : ptr_(nullptr) {}

    ComPtr(Details::NullPtr) noexcept : ptr_(nullptr) {}

    template <class U>
    ComPtr(U *other, typename Details::EnableIf<Details::IsConvertible<U *, T *>::value>::type * = nullptr) noexcept
        : ptr_(other)
    {
        InternalAddRef();
    }

    ComPtr(const ComPtr &other) noexcept : ptr_(other.ptr_) { InternalAddRef(); }

    template <class U>
    ComPtr(const ComPtr<U> &other,
           typename Details::EnableIf<Details::IsConvertible<U *, T *>::value>::type * = nullptr) noexcept
        : ptr_(other.ptr_)
    {
        InternalAddRef();
    }

    ComPtr(ComPtr &&other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }

    template <class U>
    ComPtr(ComPtr<U> &&other,
           typename Details::EnableIf<Details::IsConvertible<U *, T *>::value>::type * = nullptr) noexcept
        : ptr_(other.ptr_)
    {
        other.ptr_ = nullptr;
    }

    ~ComPtr() noexcept { InternalRelease(); }

    /* assignment */
    ComPtr &operator=(Details::NullPtr) noexcept
    {
        InternalRelease();
        return *this;
    }

    ComPtr &operator=(T *other) noexcept
    {
        if (ptr_ != other)
            ComPtr(other).Swap(*this);
        return *this;
    }

    template <typename U>
    typename Details::EnableIf<Details::IsConvertible<U *, T *>::value, ComPtr &>::type
    operator=(U *other) noexcept
    {
        ComPtr(other).Swap(*this);
        return *this;
    }

    ComPtr &operator=(const ComPtr &other) noexcept
    {
        if (ptr_ != other.ptr_)
            ComPtr(other).Swap(*this);
        return *this;
    }

    template <class U>
    typename Details::EnableIf<Details::IsConvertible<U *, T *>::value, ComPtr &>::type
    operator=(const ComPtr<U> &other) noexcept
    {
        ComPtr(other).Swap(*this);
        return *this;
    }

    ComPtr &operator=(ComPtr &&other) noexcept
    {
        ComPtr(static_cast<ComPtr &&>(other)).Swap(*this);
        return *this;
    }

    template <class U>
    typename Details::EnableIf<Details::IsConvertible<U *, T *>::value, ComPtr &>::type
    operator=(ComPtr<U> &&other) noexcept
    {
        ComPtr(static_cast<ComPtr<U> &&>(other)).Swap(*this);
        return *this;
    }

    /* modifiers */
    void Swap(ComPtr &&other) noexcept { Details::Swap(ptr_, other.ptr_); }

    void Swap(ComPtr &other) noexcept { Details::Swap(ptr_, other.ptr_); }

    /* observers */
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    T *Get() const noexcept { return ptr_; }

    InterfaceType *operator->() const noexcept { return ptr_; }

    Details::ComPtrRef<ComPtr<T>> operator&() noexcept { return Details::ComPtrRef<ComPtr<T>>(this); }

    const Details::ComPtrRef<const ComPtr<T>> operator&() const noexcept
    {
        return Details::ComPtrRef<const ComPtr<T>>(this);
    }

    T *const *GetAddressOf() const noexcept { return &ptr_; }

    T **GetAddressOf() noexcept { return &ptr_; }

    T **ReleaseAndGetAddressOf() noexcept
    {
        InternalRelease();
        return &ptr_;
    }

    T *Detach() noexcept
    {
        T *ptr = ptr_;
        ptr_ = nullptr;
        return ptr;
    }

    /* Takes ownership of an existing reference: no AddRef. */
    void Attach(InterfaceType *other) noexcept
    {
        if (ptr_ != nullptr)
        {
            unsigned long ref = ptr_->Release();
            (void)ref;
        }
        ptr_ = other;
    }

    unsigned long Reset() noexcept { return InternalRelease(); }

    /* CopyTo: hands out an AddRef'd copy */
    HRESULT CopyTo(InterfaceType **ptr) const noexcept
    {
        InternalAddRef();
        *ptr = ptr_;
        return S_OK;
    }

    HRESULT CopyTo(REFIID riid, void **ptr) const noexcept { return ptr_->QueryInterface(riid, ptr); }

    template <typename U>
    HRESULT CopyTo(U **ptr) const noexcept
    {
        return ptr_->QueryInterface(__uuidof(U), reinterpret_cast<void **>(ptr));
    }

    /* As: QueryInterface into another ComPtr */
    template <typename U>
    HRESULT As(Details::ComPtrRef<ComPtr<U>> p) const noexcept
    {
        return As(static_cast<ComPtr<U> *>(p));
    }

    template <typename U>
    HRESULT As(ComPtr<U> *p) const noexcept
    {
        U *result = nullptr;
        HRESULT hr = ptr_->QueryInterface(__uuidof(U), reinterpret_cast<void **>(&result));
        /* Query into a temporary first, so p may alias *this. */
        p->Attach(result);
        return hr;
    }

    HRESULT AsIID(REFIID riid, ComPtr<IUnknown> *p) const noexcept
    {
        IUnknown *result = nullptr;
        HRESULT hr = ptr_->QueryInterface(riid, reinterpret_cast<void **>(&result));
        p->Attach(result);
        return hr;
    }
};

/* comparisons */
template <class T, class U>
bool operator==(const ComPtr<T> &a, const ComPtr<U> &b) noexcept
{
    static_assert(__is_base_of(T, U) || __is_base_of(U, T), "ComPtr types are unrelated");
    return a.Get() == b.Get();
}

template <class T>
bool operator==(const ComPtr<T> &a, Details::NullPtr) noexcept { return a.Get() == nullptr; }

template <class T>
bool operator==(Details::NullPtr, const ComPtr<T> &a) noexcept { return a.Get() == nullptr; }

template <class T, class U>
bool operator!=(const ComPtr<T> &a, const ComPtr<U> &b) noexcept
{
    static_assert(__is_base_of(T, U) || __is_base_of(U, T), "ComPtr types are unrelated");
    return a.Get() != b.Get();
}

template <class T>
bool operator!=(const ComPtr<T> &a, Details::NullPtr) noexcept { return a.Get() != nullptr; }

template <class T>
bool operator!=(Details::NullPtr, const ComPtr<T> &a) noexcept { return a.Get() != nullptr; }

template <class T, class U>
bool operator<(const ComPtr<T> &a, const ComPtr<U> &b) noexcept
{
    static_assert(__is_base_of(T, U) || __is_base_of(U, T), "ComPtr types are unrelated");
    return a.Get() < b.Get();
}

/* ComPtrRef compares by the pointer the ComPtr holds */
template <class T>
bool operator==(const Details::ComPtrRef<ComPtr<T>> &a, const Details::ComPtrRef<ComPtr<T>> &b) noexcept
{
    return *a.GetAddressOf() == *b.GetAddressOf();
}

template <class T>
bool operator==(const Details::ComPtrRef<ComPtr<T>> &a, Details::NullPtr) noexcept
{
    return *a.GetAddressOf() == nullptr;
}

template <class T>
bool operator==(Details::NullPtr, const Details::ComPtrRef<ComPtr<T>> &a) noexcept
{
    return *a.GetAddressOf() == nullptr;
}

template <class T>
bool operator==(const Details::ComPtrRef<ComPtr<T>> &a, void *b) noexcept
{
    return *a.GetAddressOf() == b;
}

template <class T>
bool operator==(void *b, const Details::ComPtrRef<ComPtr<T>> &a) noexcept
{
    return *a.GetAddressOf() == b;
}

template <class T>
bool operator!=(const Details::ComPtrRef<ComPtr<T>> &a, const Details::ComPtrRef<ComPtr<T>> &b) noexcept
{
    return !(a == b);
}

template <class T>
bool operator!=(const Details::ComPtrRef<ComPtr<T>> &a, Details::NullPtr) noexcept
{
    return *a.GetAddressOf() != nullptr;
}

template <class T>
bool operator!=(Details::NullPtr, const Details::ComPtrRef<ComPtr<T>> &a) noexcept
{
    return *a.GetAddressOf() != nullptr;
}

template <class T>
bool operator!=(const Details::ComPtrRef<ComPtr<T>> &a, void *b) noexcept
{
    return *a.GetAddressOf() != b;
}

template <class T>
bool operator!=(void *b, const Details::ComPtrRef<ComPtr<T>> &a) noexcept
{
    return *a.GetAddressOf() != b;
}

} /* namespace WRL */
} /* namespace Microsoft */

/* IID_PPV_ARGS(&comPtr): the IID comes from the ComPtr's interface type. */
template <typename T>
void **IID_PPV_ARGS_Helper(Microsoft::WRL::Details::ComPtrRef<T> pp)
{
    static_assert(__is_base_of(IUnknown, typename T::InterfaceType),
                  "IID_PPV_ARGS needs an interface derived from IUnknown");
    return pp;
}

#ifndef IID_PPV_ARGS
#define IID_PPV_ARGS(ppType) __uuidof(**(ppType)), IID_PPV_ARGS_Helper(ppType)
#endif

#endif /* _WRL_CLIENT_H_ */
