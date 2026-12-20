/*
 * PROJECT:     Orosi Visual C++ 2015-2022 runtime acceptance test
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An MSVC /MD application that needs msvcp140, vcruntime140(_1) and ucrtbase
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

static int g_fails;

static void check(bool ok, const char *name)
{
    std::cout << (ok ? "ok   " : "FAIL ") << name << "\n";
    if (!ok)
        ++g_fails;
}

static void show_module(const char *name)
{
    char path[MAX_PATH] = "(not loaded)";
    HMODULE mod = GetModuleHandleA(name);
    if (mod)
        GetModuleFileNameA(mod, path, MAX_PATH);
    std::cout << "module " << name << " = " << path << "\n";
}

struct Counter
{
    int *count;
    ~Counter() { ++*count; }
};

int main()
{
    show_module("msvcp140.dll");
    show_module("vcruntime140.dll");
    show_module("vcruntime140_1.dll");
    show_module("ucrtbase.dll");

    /* iostreams */
    std::ostringstream os;
    os << "pi=" << 3.25 << " n=" << 42 << std::hex << " h=" << 255;
    check(os.str() == "pi=3.25 n=42 h=ff", "ostringstream formatting");
    std::istringstream is("17 2.5 word");
    int i = 0; double d = 0; std::string w;
    is >> i >> d >> w;
    check(i == 17 && d == 2.5 && w == "word", "istringstream parsing");
    std::wostringstream wos;
    wos << L"w" << 12;
    check(wos.str() == L"w12", "wostringstream");

    /* exceptions */
    try { throw std::runtime_error("boom"); }
    catch (const std::exception &e) { check(std::string(e.what()) == "boom", "catch std::runtime_error"); }
    try { std::vector<int> v; (void)v.at(3); check(false, "vector::at throws out_of_range"); }
    catch (const std::out_of_range &) { check(true, "vector::at throws out_of_range"); }
    int dtors = 0;
    try { Counter c{&dtors}; throw 7; }
    catch (int x) { check(x == 7 && dtors == 1, "unwind runs destructors, catch int"); }
    std::exception_ptr ep;
    try { throw std::logic_error("lg"); } catch (...) { ep = std::current_exception(); }
    try { std::rethrow_exception(ep); }
    catch (const std::logic_error &e) { check(std::string(e.what()) == "lg", "exception_ptr rethrow"); }
    try { try { throw std::invalid_argument("inner"); } catch (...) { throw; } }
    catch (const std::invalid_argument &e) { check(std::string(e.what()) == "inner", "nested rethrow"); }

    /* threads */
    std::atomic<int> sum{0};
    std::mutex m;
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; t++)
        threads.emplace_back([&] { for (int k = 0; k < 1000; k++) { std::lock_guard<std::mutex> g(m); ++sum; } });
    for (auto &t : threads)
        t.join();
    check(sum == 8000, "8 std::thread + std::mutex");
    std::condition_variable cv;
    bool ready = false;
    std::thread signaller([&] { std::lock_guard<std::mutex> g(m); ready = true; cv.notify_one(); });
    { std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return ready; }); }
    signaller.join();
    check(ready, "std::condition_variable");
    auto fut = std::async(std::launch::async, [] { return 6 * 7; });
    check(fut.get() == 42, "std::async future");
    check(std::thread::hardware_concurrency() >= 1, "hardware_concurrency");

    /* C++17 filesystem */
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path dir = fs::temp_directory_path(ec) / "vcrt140test";
    fs::remove_all(dir, ec);
    check(fs::create_directories(dir), "create_directories");
    { std::ofstream f(dir / "a.txt", std::ios::binary); f << "hello\n"; }
    check(fs::exists(dir / "a.txt") && fs::file_size(dir / "a.txt") == 6, "ofstream + file_size");
    fs::copy_file(dir / "a.txt", dir / "b.txt");
    fs::rename(dir / "b.txt", dir / "c.txt");
    int entries = 0;
    for (auto &e : fs::directory_iterator(dir)) { (void)e; ++entries; }
    check(entries == 2, "copy_file, rename, directory_iterator");
    { std::ifstream f(dir / "c.txt"); std::string s; std::getline(f, s); check(s == "hello", "ifstream getline"); }
    try { (void)fs::file_size(dir / "missing"); check(false, "filesystem_error"); }
    catch (const fs::filesystem_error &e) { check(e.code() == std::errc::no_such_file_or_directory, "filesystem_error carries errc"); }
    check(fs::remove_all(dir, ec) == 3, "remove_all");

    std::cout << (g_fails ? "VCRT140TEST FAIL " : "VCRT140TEST PASS ") << g_fails << std::endl;
    return g_fails;
}
