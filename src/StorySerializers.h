#pragma once

#include <entt/entt.hpp>
#include <string>
#include <unordered_map>
#include "ecs/ComponentSerializerRegistry.h"

namespace rigkit {
namespace story {

/** @brief Register story codecs on `ecs->serializers()`. */
void registerSerializers(project::ComponentSerializerRegistry& registry);

/// Drop any staged story entity refs left on @p reg (call at load start).
void clearPendingRefs(entt::registry& reg);

/**
 * @brief Resolve Contract string entity ids stashed during deserialize.
 * @details Staged on the loading registry, not in a process-wide list. The project registry
 * runs this once every entity exists (ContractImport and ProjectSerializer::load both do), so
 * hosts call it only for a load that bypasses them. @p idMap is Contract entity id to live handle.
 */
void resolveContractRefs(entt::registry& reg,
						 const std::unordered_map<std::string, entt::entity>& idMap);

} // namespace story
} // namespace rigkit
