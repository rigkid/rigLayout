#pragma once

#include <entt/entt.hpp>
#include <string>
#include <unordered_map>
#include "ComponentSerializerRegistry.h"

namespace rigkit {
namespace story {

/** @brief Register story codecs on a rigProject registry. */
void registerSerializers(project::ComponentSerializerRegistry& registry);

/**
 * @brief Resolve Contract string entity ids stashed during deserialize.
 * @details Call after ContractImport (or any load that used human-readable ids).
 * @p idMap is Contract entity id to live handle.
 */
void resolveContractRefs(entt::registry& reg,
						 const std::unordered_map<std::string, entt::entity>& idMap);

} // namespace story
} // namespace rigkit
