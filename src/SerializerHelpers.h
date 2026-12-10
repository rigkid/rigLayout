#pragma once

/**
 * @file
 * @brief Shared helpers for layout and story document codecs (internal).
 * @details Typed pending-ref staging, single-source enum tables, and POD-default
 * write helpers. Included only by LayoutSerializers.cpp and StorySerializers.cpp.
 */

#include <cstddef>
#include <entt/entt.hpp>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "ecs/EntityIdRemap.h"
#include "ProjectJson.h"

namespace rigkit {
namespace layout {
namespace detail {

using project::entityIdString;
using project::ordered_json;

/// One staged entity reference. @c apply is a plain function pointer (no heap).
struct PendingRef {
	entt::entity owner{entt::null};
	std::string id;
	size_t index = 0;
	size_t subIndex = 0;
	void (*apply)(entt::registry&, entt::entity owner, entt::entity target, size_t index,
				  size_t subIndex) = nullptr;
};

/// Refs staged by one load. Lives in the loading registry's context (per registry,
/// never process-wide). Tag distinguishes layout vs story lists on the same ECS.
template <typename Tag> struct PendingRefList {
	std::vector<PendingRef> refs;
};

inline void writeEntity(ordered_json& j, const char* key, entt::entity e) {
	if (e != entt::null) {
		j[key] = entityIdString(e);
	}
}

template <typename T>
void writeIfChanged(ordered_json& j, const char* key, const T& value, const T& def) {
	if (value != def) {
		j[key] = value;
	}
}

inline void writeIfNotEmpty(ordered_json& j, const char* key, const std::string& value) {
	if (!value.empty()) {
		j[key] = value;
	}
}

template <size_t N>
const char* enumName(int value, const char* const (&names)[N], const char* fallback = nullptr) {
	if (value >= 0 && static_cast<size_t>(value) < N && names[value] != nullptr) {
		return names[value];
	}
	return fallback;
}

template <size_t N>
int enumIndex(std::string_view name, const char* const (&names)[N], int fallback = 0) {
	for (size_t i = 0; i < N; ++i) {
		if (names[i] != nullptr && name == names[i]) {
			return static_cast<int>(i);
		}
	}
	return fallback;
}

template <typename Tag>
void pushPending(entt::registry& reg, entt::entity owner, std::string id, size_t index,
				 size_t subIndex,
				 void (*apply)(entt::registry&, entt::entity, entt::entity, size_t, size_t)) {
	if (id.empty() || apply == nullptr) {
		return;
	}
	reg.ctx().emplace<PendingRefList<Tag>>().refs.push_back(
		{owner, std::move(id), index, subIndex, apply});
}

/// Stage a component member pointer: @c Comp::*Member = target.
template <typename Tag, typename Comp, entt::entity Comp::* Member>
void stageRef(entt::registry& reg, entt::entity owner, const ordered_json& j, const char* key) {
	if (!j.contains(key) || !j[key].is_string()) {
		return;
	}
	const std::string id = j[key].get<std::string>();
	pushPending<Tag>(reg, owner, id, 0, 0,
					 [](entt::registry& r, entt::entity o, entt::entity target, size_t, size_t) {
						 if (!r.valid(o) || !r.all_of<Comp>(o)) {
							 return;
						 }
						 r.get<Comp>(o).*Member = target;
					 });
}

/// Stage with a custom apply (paint+rgba, vector slots, etc.).
template <typename Tag>
void stageCustomRef(entt::registry& reg, entt::entity owner, const ordered_json& j, const char* key,
					void (*apply)(entt::registry&, entt::entity, entt::entity, size_t, size_t)) {
	if (!j.contains(key) || !j[key].is_string()) {
		return;
	}
	pushPending<Tag>(reg, owner, j[key].get<std::string>(), 0, 0, apply);
}

/// Stage an indexed / nested ref (frames[i], runs[i].style, cells[ci].blocks[bi]).
template <typename Tag>
void stageIndexedRef(entt::registry& reg, entt::entity owner, const std::string& id, size_t index,
					 size_t subIndex,
					 void (*apply)(entt::registry&, entt::entity, entt::entity, size_t, size_t)) {
	pushPending<Tag>(reg, owner, id, index, subIndex, apply);
}

template <typename Tag>
void resolvePendingRefs(entt::registry& reg,
						const std::unordered_map<std::string, entt::entity>& idMap) {
	auto* staged = reg.ctx().find<PendingRefList<Tag>>();
	if (staged == nullptr) {
		return;
	}
	for (const auto& ref : staged->refs) {
		if (ref.apply == nullptr || !reg.valid(ref.owner)) {
			continue;
		}
		const auto it = idMap.find(ref.id);
		if (it == idMap.end() || it->second == entt::null) {
			continue;
		}
		ref.apply(reg, ref.owner, it->second, ref.index, ref.subIndex);
	}
	reg.ctx().erase<PendingRefList<Tag>>();
}

template <typename Tag> void clearPendingRefs(entt::registry& reg) {
	reg.ctx().erase<PendingRefList<Tag>>();
}

} // namespace detail
} // namespace layout
} // namespace rigkit
