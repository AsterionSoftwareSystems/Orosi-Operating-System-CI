#pragma once
#include "precomp.h"

struct Entry { UINT32 first, last, offset; };
class Table {
    const Entry* rows{};
    size_t size{};
    const char* pool{};
public:
    explicit Table(int id);
    const char* raw(UINT32 cp) const;
    std::wstring lookup(UINT32 cp) const;
    std::vector<std::wstring> values() const;
};
struct Catalog {
    Table names{1}, categories{2}, blocks{3}, aliases{4};
    std::array<Table,5> han{Table(5),Table(6),Table(7),Table(8),Table(9)};
    std::vector<std::wstring> groups(int group) const;
    bool inGroup(UINT32 cp,int group,const std::wstring& sub) const;
    std::wstring name(UINT32 cp) const;
    std::wstring category(UINT32 cp) const;
    void search(std::vector<UINT32>& points,const std::wstring& folded) const;
};
std::wstring glyph(UINT32 cp);
std::wstring code(UINT32 cp);
std::wstring fold(std::wstring s);
bool inCodePage(UINT32 cp, UINT page);
std::vector<UINT32> coverage(IDWriteFontFace* face);
