/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     std::to_string, std::to_wstring and the string conversions through the module's CRT
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

// Compiled into cppstl_apitest (libc++ on msvcrt through msvcrt_stdio_common) and cppstl17_apitest.
#include <climits>
#include <string>
#include <apitest.h>

START_TEST(to_string)
{
    ok(std::to_string(LLONG_MIN) == "-9223372036854775808", "to_string(LLONG_MIN): %s\n", std::to_string(LLONG_MIN).c_str());
    ok(std::to_string(ULLONG_MAX) == "18446744073709551615", "to_string(ULLONG_MAX): %s\n", std::to_string(ULLONG_MAX).c_str());
    ok(std::to_string(-42) == "-42", "to_string(-42): %s\n", std::to_string(-42).c_str());
    ok(std::to_string(1.5) == "1.500000", "to_string(1.5): %s\n", std::to_string(1.5).c_str());
    ok(std::to_string(-0.25) == "-0.250000", "to_string(-0.25): %s\n", std::to_string(-0.25).c_str());
    // %f of 1e300 is 301 digits, the point and six decimals: libc++ sizes the buffer from the
    // length the format needs, which is the standard snprintf rule.
    ok(std::to_string(1e300).size() == 308 && std::to_string(1e300).compare(0, 2, "10") == 0,
       "to_string(1e300): %u characters\n", (unsigned)std::to_string(1e300).size());

    ok(std::to_wstring(LLONG_MIN) == L"-9223372036854775808", "to_wstring(LLONG_MIN): %ls\n", std::to_wstring(LLONG_MIN).c_str());
    ok(std::to_wstring(ULLONG_MAX) == L"18446744073709551615", "to_wstring(ULLONG_MAX): %ls\n", std::to_wstring(ULLONG_MAX).c_str());
    ok(std::to_wstring(1.5) == L"1.500000", "to_wstring(1.5): %ls\n", std::to_wstring(1.5).c_str());
    ok(std::to_wstring(1e300).size() == 308, "to_wstring(1e300): %u characters\n", (unsigned)std::to_wstring(1e300).size());

    ok(std::stoll("-9223372036854775808") == LLONG_MIN, "stoll\n");
    ok(std::stoull("18446744073709551615") == ULLONG_MAX, "stoull\n");
    ok(std::stod("2.5") == 2.5, "stod\n");
    ok(std::stof("0.5") == 0.5f, "stof\n");
    ok(std::stod(L"-1e3") == -1000.0, "stod wide\n");
}
