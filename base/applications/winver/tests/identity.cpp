#include "system.hpp"
#include <cstdio>
int wmain() {
    using namespace version;
    if (branded(L"") != L"Orosi" || branded(L"reactOS") != L"Orosi" || branded(L"other") != L"other")
        return 1;
    if (!isLeewayLabel(L"123.4.amd64fre.ldw_dev.261108-1200") ||
        isLeewayLabel(L"26100.1.amd64fre.ge_release.240331-1435wrong") ||
        isLeewayLabel(L"123.x.amd64fre.dev.261108-1200"))
        return 2;
    Text display = L"unchanged", stamp;
    if (!decodeImageVersion(L"7.4 (9.7.321.5 20991231-abc1234)", display, stamp) ||
        display != L"9.7.321.5" || stamp != L"20991231-abc1234")
        return 6;
    if (decodeImageVersion(L"10.0.1234", display, stamp) ||
        decodeImageVersion(L"10 (test )", display, stamp) ||
        isLeewayLabel(L"123.1.amd64fre.ge_release.261108-1200"))
        return 7;
    Text kind = L"unchanged", number = L"unchanged";
    splitStage(L"RC 5", kind, number);
    if (kind != L"RC" || number != L"5")
        return 8;
    splitStage(L"Development", kind, number);
    if (kind != L"Development" || !number.empty())
        return 9;
    splitStage(L"", kind, number);
    if (!kind.empty() || !number.empty())
        return 10;
    auto i = read();
    if (i.product.empty() || i.build.empty() || i.ntBuild.empty() || i.copyright.empty())
        return 3;
    using Query = LONG(WINAPI *)(OSVERSIONINFOW *);
    auto q = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    OSVERSIONINFOW os{sizeof(os)};
    if (!q || q(&os) || std::to_wstring(os.dwBuildNumber) != i.ntBuild)
        return 4;
    if (!i.orosi && !i.lbi.empty())
        return 5;
    std::wprintf(L"%ls | %ls | %ls | %ls\n", i.product.c_str(), i.edition.c_str(), i.display.c_str(),
                 i.build.c_str());
    return 0;
}
