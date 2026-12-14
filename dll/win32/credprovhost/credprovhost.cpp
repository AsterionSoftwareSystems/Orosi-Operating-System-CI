/*
 * PROJECT:     LiberNT Credential Provider Host
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Enumerates credential providers and filters, with the fallback mode
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <objbase.h>
#include <credentialprovider.h>
#include <credprovhost.h>
#include <wine/debug.h>
#include <strsafe.h>

#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

WINE_DEFAULT_DEBUG_CHANNEL(credprovhost);

namespace
{

constexpr WCHAR ProvidersKey[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers";
constexpr WCHAR FiltersKey[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Provider Filters";
constexpr WCHAR ExcludePolicyKey[] = L"SOFTWARE\\Policies\\Microsoft\\Windows\\System";
constexpr WCHAR SystemPolicyKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
constexpr WCHAR ExcludedValue[] = L"ExcludedCredentialProviders";
constexpr std::wstring_view ListSeparators = L",; \t";

/* Owning COM interface pointer: one AddRef'd reference, released on scope exit. */
template <typename T>
class ComPtr
{
public:
    ComPtr() = default;
    ComPtr(const ComPtr &) = delete;
    ComPtr &operator=(const ComPtr &) = delete;
    ComPtr(ComPtr &&Other) noexcept : m_Ptr(std::exchange(Other.m_Ptr, nullptr)) {}
    ComPtr &operator=(ComPtr &&Other) noexcept
    {
        if (this != &Other)
        {
            Reset();
            m_Ptr = std::exchange(Other.m_Ptr, nullptr);
        }
        return *this;
    }
    ~ComPtr() { Reset(); }

    void Reset() noexcept
    {
        if (T *Ptr = std::exchange(m_Ptr, nullptr))
            Ptr->Release();
    }
    T *Get() const noexcept { return m_Ptr; }
    T *operator->() const noexcept { return m_Ptr; }
    explicit operator bool() const noexcept { return m_Ptr != nullptr; }
    /* For out-parameters of CoCreateInstance and friends: the slot must be empty. */
    void **Put() noexcept
    {
        Reset();
        return reinterpret_cast<void **>(&m_Ptr);
    }
    T *Detach() noexcept { return std::exchange(m_Ptr, nullptr); }

private:
    T *m_Ptr = nullptr;
};

/* Registry key handle closed on scope exit; opens with KEY_QUERY_VALUE or KEY_ENUMERATE_SUB_KEYS. */
class RegKey
{
public:
    RegKey() = default;
    RegKey(const RegKey &) = delete;
    RegKey &operator=(const RegKey &) = delete;
    ~RegKey()
    {
        if (m_Key)
            RegCloseKey(m_Key);
    }

    bool Open(_In_ HKEY Parent, _In_ PCWSTR Name, _In_ REGSAM Access) noexcept
    {
        return RegOpenKeyExW(Parent, Name, 0, Access, &m_Key) == ERROR_SUCCESS;
    }
    HKEY Get() const noexcept { return m_Key; }

    /* A REG_DWORD value; anything else (missing, wrong type) reads as 0, as before. */
    DWORD QueryDword(_In_ PCWSTR Name) const noexcept
    {
        DWORD Value = 0, Size = sizeof(Value), Type;
        if (RegQueryValueExW(m_Key, Name, nullptr, &Type, reinterpret_cast<PBYTE>(&Value), &Size) != ERROR_SUCCESS ||
            Type != REG_DWORD)
        {
            return 0;
        }
        return Value;
    }

    /* A REG_SZ/REG_EXPAND_SZ value of any length; empty when missing or of another type. */
    std::wstring QueryString(_In_ PCWSTR Name) const
    {
        std::wstring Text;
        DWORD Size = 0, Type;
        LONG Error = RegQueryValueExW(m_Key, Name, nullptr, &Type, nullptr, &Size);
        while (Error == ERROR_SUCCESS || Error == ERROR_MORE_DATA)
        {
            Text.assign(Size / sizeof(WCHAR) + 1, UNICODE_NULL);
            Error = RegQueryValueExW(m_Key, Name, nullptr, &Type, reinterpret_cast<PBYTE>(Text.data()), &Size);
            if (Error == ERROR_SUCCESS)
                break;
        }
        if (Error != ERROR_SUCCESS || (Type != REG_SZ && Type != REG_EXPAND_SZ))
            return std::wstring();
        /* The stored data may or may not carry its terminator: cut at the first one. */
        if (size_t Nul = Text.find(UNICODE_NULL); Nul != std::wstring::npos)
            Text.resize(Nul);
        return Text;
    }

    /* Subkey names that parse as a CLSID, in enumeration order, until the visitor returns false. */
    template <typename Visitor>
    void ForEachClsidSubkey(_In_ Visitor &&Visit) const
    {
        WCHAR Name[64];
        for (DWORD Index = 0;; Index++)
        {
            DWORD Chars = ARRAYSIZE(Name);
            LONG Error = RegEnumKeyExW(m_Key, Index, Name, &Chars, nullptr, nullptr, nullptr, nullptr);
            if (Error == ERROR_NO_MORE_ITEMS)
                break;
            if (Error != ERROR_SUCCESS)
            {
                WARN("skipping subkey %lu: %lu\n", Index, Error);
                continue;
            }
            CLSID Clsid;
            if (FAILED(CLSIDFromString(Name, &Clsid)))
                continue;
            if (!Visit(Name, Clsid))
                break;
        }
    }

private:
    HKEY m_Key = nullptr;
};

struct Candidates
{
    std::vector<CLSID> Clsid;
    std::vector<BOOL> Allow;
};

struct SetDeleter
{
    void operator()(PCPH_PROVIDER_SET Set) const noexcept
    {
        for (ULONG i = 0; i < Set->Count; i++)
            Set->Providers[i].Provider->Release();
        HeapFree(GetProcessHeap(), 0, Set);
    }
};
using SetPtr = std::unique_ptr<CPH_PROVIDER_SET, SetDeleter>;

bool
IsSubkeyDisabled(_In_ HKEY Parent, _In_ PCWSTR Name) noexcept
{
    RegKey Key;
    return Key.Open(Parent, Name, KEY_QUERY_VALUE) && Key.QueryDword(L"Disabled") != 0;
}

bool
IsPolicyExcluded(_In_ REFCLSID Clsid)
{
    RegKey Key;
    if (!Key.Open(HKEY_LOCAL_MACHINE, ExcludePolicyKey, KEY_QUERY_VALUE))
        return false;

    const std::wstring Text = Key.QueryString(ExcludedValue);
    const std::wstring_view List = Text;
    std::wstring Item;
    for (size_t Start = List.find_first_not_of(ListSeparators); Start != std::wstring_view::npos;
         Start = List.find_first_not_of(ListSeparators, Start))
    {
        size_t End = List.find_first_of(ListSeparators, Start);
        if (End == std::wstring_view::npos)
            End = List.size();
        Item.assign(List.substr(Start, End - Start));
        CLSID Excluded;
        if (SUCCEEDED(CLSIDFromString(Item.c_str(), &Excluded)) && IsEqualGUID(Excluded, Clsid))
            return true;
        Start = End;
    }
    return false;
}

bool
IsSmartCardRequired() noexcept
{
    RegKey Key;
    return Key.Open(HKEY_LOCAL_MACHINE, SystemPolicyKey, KEY_QUERY_VALUE) && Key.QueryDword(L"scforceoption") != 0;
}

bool
PolicyDeniesPassword(_In_ CREDENTIAL_PROVIDER_USAGE_SCENARIO Scenario)
{
    if (IsPolicyExcluded(CLSID_PasswordCredentialProvider))
        return true;
    return (Scenario == CPUS_LOGON || Scenario == CPUS_UNLOCK_WORKSTATION) && IsSmartCardRequired();
}

void
AddSkipped(_Inout_ PCPH_PROVIDER_SET Set, _In_ REFCLSID Clsid, _In_ ULONG Reason, _In_ HRESULT Result) noexcept
{
    WARN("skipping provider %s: reason %#lx, %#lx\n", debugstr_guid(&Clsid), Reason, Result);
    if (Set->SkippedCount < CPH_MAX_PROVIDERS)
    {
        CPH_SKIPPED &Entry = Set->Skipped[Set->SkippedCount++];
        Entry.Clsid = Clsid;
        Entry.Reason = Reason;
        Entry.Result = Result;
    }
}

Candidates
ReadCandidates(_Inout_ PCPH_PROVIDER_SET Set)
{
    Candidates Found;
    RegKey Key;
    if (!Key.Open(HKEY_LOCAL_MACHINE, ProvidersKey, KEY_ENUMERATE_SUB_KEYS))
        return Found;
    Key.ForEachClsidSubkey([&](PCWSTR Name, REFCLSID Clsid) {
        if (IsSubkeyDisabled(Key.Get(), Name))
            AddSkipped(Set, Clsid, CPH_SKIP_DISABLED, S_OK);
        else if (IsPolicyExcluded(Clsid))
            AddSkipped(Set, Clsid, CPH_SKIP_EXCLUDED, S_OK);
        else
        {
            Found.Clsid.push_back(Clsid);
            Found.Allow.push_back(TRUE);
        }
        return Found.Clsid.size() < CPH_MAX_PROVIDERS;
    });
    return Found;
}

std::vector<ComPtr<ICredentialProviderFilter>>
LoadFilters()
{
    std::vector<ComPtr<ICredentialProviderFilter>> Filters;
    RegKey Key;
    if (!Key.Open(HKEY_LOCAL_MACHINE, FiltersKey, KEY_ENUMERATE_SUB_KEYS))
        return Filters;
    Key.ForEachClsidSubkey([&](PCWSTR Name, REFCLSID Clsid) {
        if (!IsSubkeyDisabled(Key.Get(), Name))
        {
            ComPtr<ICredentialProviderFilter> Filter;
            HRESULT hr = CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, IID_ICredentialProviderFilter,
                                          Filter.Put());
            if (FAILED(hr))
                WARN("skipping filter %s: %#lx\n", debugstr_guid(&Clsid), hr);
            else
                Filters.push_back(std::move(Filter));
        }
        return Filters.size() < CPH_MAX_PROVIDERS;
    });
    return Filters;
}

void
ApplyFilters(_Inout_ PCPH_PROVIDER_SET Set, _Inout_ Candidates &Found,
             _In_ CREDENTIAL_PROVIDER_USAGE_SCENARIO Scenario, _In_ DWORD ScenarioFlags)
{
    if (Found.Clsid.empty())
        return;
    const DWORD Count = static_cast<DWORD>(Found.Clsid.size());
    for (const auto &Filter : LoadFilters())
    {
        /* Each filter sees private copies: a misbehaving one cannot damage the list. */
        std::vector<CLSID> Clsids = Found.Clsid;
        std::vector<BOOL> Allow = Found.Allow;
        if (SUCCEEDED(Filter->Filter(Scenario, ScenarioFlags, Clsids.data(), Allow.data(), Count)))
        {
            for (DWORD j = 0; j < Count; j++)
                Found.Allow[j] = Found.Allow[j] && Allow[j];
        }
    }
    for (DWORD j = 0; j < Count; j++)
    {
        if (!Found.Allow[j])
            AddSkipped(Set, Found.Clsid[j], CPH_SKIP_FILTERED, S_OK);
    }
}

/* The fallback tier must survive a damaged class registration: load the system
 * PasswordProvider by absolute path and ask its class factory directly (Q5). */
HRESULT
CreatePasswordProviderDirect(_Inout_ ComPtr<ICredentialProvider> &Provider) noexcept
{
    using GETCLASSOBJECT = HRESULT (WINAPI *)(REFCLSID, REFIID, void **);
    static HMODULE Module;      /* kept loaded for the life of the process */
    WCHAR Path[MAX_PATH];

    UINT Length = GetSystemDirectoryW(Path, ARRAYSIZE(Path));
    if (Length == 0 || Length >= ARRAYSIZE(Path) ||
        FAILED(StringCchCatW(Path, ARRAYSIZE(Path), L"\\credprovs.dll")))
        return HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);

    if (Module == nullptr)
        Module = LoadLibraryExW(Path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (Module == nullptr)
        return HRESULT_FROM_WIN32(GetLastError());

    auto GetClassObject = reinterpret_cast<GETCLASSOBJECT>(GetProcAddress(Module, "DllGetClassObject"));
    if (GetClassObject == nullptr)
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);

    ComPtr<IClassFactory> Factory;
    HRESULT hr = GetClassObject(CLSID_PasswordCredentialProvider, IID_IClassFactory, Factory.Put());
    if (FAILED(hr))
        return hr;
    return Factory->CreateInstance(nullptr, IID_ICredentialProvider, Provider.Put());
}

void
Instantiate(_Inout_ PCPH_PROVIDER_SET Set, _In_ REFCLSID Clsid,
            _In_ CREDENTIAL_PROVIDER_USAGE_SCENARIO Scenario, _In_ DWORD ScenarioFlags,
            _In_ bool Direct) noexcept
{
    if (Set->Count >= CPH_MAX_PROVIDERS)
        return;
    ComPtr<ICredentialProvider> Provider;
    HRESULT hr = Direct ? CreatePasswordProviderDirect(Provider)
                        : CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, IID_ICredentialProvider, Provider.Put());
    if (FAILED(hr))
    {
        AddSkipped(Set, Clsid, CPH_SKIP_LOAD_FAILED, hr);
        return;
    }
    hr = Provider->SetUsageScenario(Scenario, ScenarioFlags);
    if (FAILED(hr))
    {
        AddSkipped(Set, Clsid, CPH_SKIP_NO_SCENARIO, hr);
        return;
    }
    CPH_PROVIDER &Entry = Set->Providers[Set->Count++];
    Entry.Clsid = Clsid;
    Entry.Provider = Provider.Detach();
}

SetPtr
EnumerateProviders(_In_ CREDENTIAL_PROVIDER_USAGE_SCENARIO Scenario, _In_ DWORD ScenarioFlags, _In_ DWORD HostFlags)
{
    SetPtr Set(static_cast<PCPH_PROVIDER_SET>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(CPH_PROVIDER_SET))));
    if (!Set)
        return Set;
    Set->PolicyDeniesPassword = PolicyDeniesPassword(Scenario);

    if (HostFlags & CPH_FLAG_FALLBACK)
    {
        /* TODO: honour the ProhibitFallbacks policy once its storage is known (INFO_NEEDED). */
        if (Set->PolicyDeniesPassword)
            AddSkipped(Set.get(), CLSID_PasswordCredentialProvider, CPH_SKIP_EXCLUDED, S_OK);
        else
            Instantiate(Set.get(), CLSID_PasswordCredentialProvider, Scenario, ScenarioFlags, true);
        return Set;
    }

    Candidates Found = ReadCandidates(Set.get());
    ApplyFilters(Set.get(), Found, Scenario, ScenarioFlags);
    for (size_t i = 0; i < Found.Clsid.size(); i++)
    {
        if (!Found.Allow[i])
            continue;
        if (Set->PolicyDeniesPassword && IsEqualGUID(Found.Clsid[i], CLSID_PasswordCredentialProvider))
        {
            AddSkipped(Set.get(), Found.Clsid[i], CPH_SKIP_EXCLUDED, S_OK);
            continue;
        }
        Instantiate(Set.get(), Found.Clsid[i], Scenario, ScenarioFlags, false);
    }
    return Set;
}

} // namespace

/* The exports are the exception boundary: nothing below them may unwind into a C caller. */

HRESULT WINAPI
CredProvHostEnumerateProviders(
    _In_ CREDENTIAL_PROVIDER_USAGE_SCENARIO Scenario,
    _In_ DWORD ScenarioFlags,
    _In_ DWORD HostFlags,
    _Outptr_ PCPH_PROVIDER_SET *Result)
{
    TRACE("(%d, %08lx, %08lx, %p)\n", Scenario, ScenarioFlags, HostFlags, Result);

    if (!Result)
        return E_POINTER;
    *Result = nullptr;
    if (HostFlags & ~CPH_FLAG_FALLBACK)
        return E_INVALIDARG;

    try
    {
        SetPtr Set = EnumerateProviders(Scenario, ScenarioFlags, HostFlags);
        if (!Set)
            return E_OUTOFMEMORY;
        *Result = Set.release();
        return S_OK;
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
    catch (...)
    {
        return E_UNEXPECTED;
    }
}

VOID WINAPI
CredProvHostFreeProviders(
    _In_opt_ _Post_invalid_ PCPH_PROVIDER_SET Set)
{
    if (Set)
        SetDeleter()(Set);
}

HRESULT WINAPI
CredProvHostUpdateRemoteCredential(
    _In_ const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *In,
    _Out_ CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *Out)
{
    if (!In || !Out)
        return E_POINTER;
    ZeroMemory(Out, sizeof(*Out));

    try
    {
        HRESULT hr = S_FALSE;
        for (const auto &Filter : LoadFilters())
        {
            if (hr == S_FALSE && Filter->UpdateRemoteCredential(In, Out) == S_OK)
                hr = S_OK;
        }
        return hr;
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
    catch (...)
    {
        return E_UNEXPECTED;
    }
}
