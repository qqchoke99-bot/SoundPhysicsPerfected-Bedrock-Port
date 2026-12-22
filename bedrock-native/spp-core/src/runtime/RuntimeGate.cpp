#include "spp/runtime/RuntimeGate.hpp"
namespace spp::runtime {
bool acceptsRuntime(std::string_view version,std::uintptr_t updateRva) noexcept {
    return version==kTargetMinecraftVersion && updateRva==kTargetClientInstanceUpdateRva;
}
} // namespace spp::runtime
