#pragma once
#include <windows.h>
#include <string>
namespace version {
using Text = std::wstring;
struct Identity {
    Text product, edition, display, build, nt, ntBuild, servicePack, lbi, copyright, owner, organization;
    bool orosi = false;
};
Text branded(Text name);
bool isLeewayLabel(const Text &value);
bool decodeImageVersion(const Text &fileVersion, Text &display, Text &stamp);
Identity read();
Text licensePath(bool orosi);
} // namespace version