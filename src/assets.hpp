#pragma once
#include <cstddef>
#include <string>
#include <vector>

namespace wvi {

struct Asset {
    const char* path;
    const char* type;
    const char* data;
    std::size_t size;
};

// Generated from web/ and data/ by cmake/embed.cmake.
const std::vector<Asset>& web_assets();
std::string exercise_catalog();

} // namespace wvi
