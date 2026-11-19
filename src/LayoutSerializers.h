#pragma once

/**
 * @file
 * @brief Read and write the layout components in a `.rig` document, and re-link their refs.
 * @details Register with the project registry before a load. Refs that name their target by
 * document id are staged on the loading registry (not in a process-wide list) and patched by
 * `resolveContractRefs`, which the registry runs once every entity exists - hosts need not call
 * it after `importContractFile` or `ProjectSerializer::load`.
 */

#include <entt/entt.hpp>
#include <string>
#include <unordered_map>

#include "ComponentSerializerRegistry.h"

namespace rigkit {
namespace layout {

void registerSerializers(project::ComponentSerializerRegistry& registry);

void resolveContractRefs(entt::registry& reg,
						 const std::unordered_map<std::string, entt::entity>& idMap);

} // namespace layout
} // namespace rigkit
