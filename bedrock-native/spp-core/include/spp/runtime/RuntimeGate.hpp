#pragma once
#include <cstdint>
#include <string_view>
namespace spp::runtime {
inline constexpr std::string_view kTargetMinecraftVersion="1.26.62.1";
inline constexpr std::uintptr_t kTargetClientInstanceUpdateRva=0x09b7b338;
bool acceptsRuntime(std::string_view parsedMinecraftVersion,std::uintptr_t updateRva) noexcept;
} // namespace spp::runtime
