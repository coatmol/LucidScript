#pragma once

#include "module.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lucid
{

    enum class LoadStatus
    {
        Ok,
        BadModule,
        UnsupportedFormat
    };

    struct ModuleLoadResult
    {
        LoadStatus status = LoadStatus::BadModule;
        std::string message;
        Module module;
    };

    std::vector<std::uint8_t> write_module(const Module &module);
    ModuleLoadResult load_module(const std::uint8_t *data, std::size_t length,
                                 const ModuleLimits &limits = ModuleLimits{});
    bool verify_module(const Module &module, const ModuleLimits &limits, std::string &error);

} // namespace lucid
