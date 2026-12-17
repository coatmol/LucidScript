#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace lucid
{

    std::string sha256_hex(const void *data, std::size_t length);
    std::string sha256_source_hash(const std::string &text);

} // namespace lucid
