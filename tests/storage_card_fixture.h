#pragma once

// A card for the file library's host tests (storage/card_host.h): a folder in the build tree stands for /sdcard, made
// empty for each case. Plain asserts, as the HAL's other tests.

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "storage/card_host.h"

namespace StorageTest {

namespace fs = std::filesystem;
namespace HostCard = CardenzaHAL::Storage::HostCard;

inline std::string& Base()
{
    static std::string base;
    return base;
}

// A fresh, empty card with the firmware's folder Apps/HostApp made; returns the card's root.
inline std::string FreshCard(const char* name)
{
    HostCard::Reset();
    const fs::path root = fs::path(Base()) / (std::string("storage-card-") + name);
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(root / "Apps" / "HostApp");
    HostCard::SetRoot(root.string());
    return root.string();
}

inline std::string App(const std::string& relative)
{
    return HostCard::Root() + "/Apps/HostApp/" + relative;
}

inline bool Exists(const std::string& path)
{
    std::error_code ignored;
    return fs::exists(path, ignored);
}

inline std::string Contents(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

// Written behind the library's back (a computer, another firmware).
inline void Put(const std::string& path, const std::string& text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
}

inline bool SameFile(const std::string& a, const std::string& b)
{
    std::error_code ignored;
    return fs::equivalent(a, b, ignored);
}

// The names in a folder, sorted, joined with ' ' (what is on the card, the library's own names included).
inline std::string Names(const std::string& folder)
{
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(folder)) names.push_back(entry.path().filename().string());
    std::sort(names.begin(), names.end());
    std::string joined;
    for (const auto& name : names) joined += (joined.empty() ? "" : " ") + name;
    return joined;
}

inline void Begin(int argc, char** argv)
{
    // Absolute, as the card's mount point is.
    Base() = fs::absolute(argc > 1 ? argv[1] : ".").lexically_normal().string();
    while (Base().size() > 1 && Base().back() == '/') Base().pop_back();
}

}  // namespace StorageTest
