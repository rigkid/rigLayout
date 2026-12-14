#pragma once

/**
 * @file
 * @brief Declarative layout condition solver over `CLayoutConditions` (no UI).
 * @details Runs on demand or during compose - never every frame. Writes back
 * transform / rectangle bounds for enabled items.
 */

#include <entt/entt.hpp>
#include <vector>

namespace rigkit {

class MEcs;

namespace layout {

struct SolveOptions {
	int maxIterations = 6;
	float epsilon = 1e-3f;
	/// When true, only apply shrink-to-text-height rules (post-compose pass).
	bool shrinkOnly = false;
	/// When true, skip shrink-to-text-height (pre-compose pass).
	bool skipShrink = false;
};

struct SolveReport {
	int itemsSolved = 0;
	int rulesApplied = 0;
	int iterations = 0;
	float maxDelta = 0.f;
};

/**
 * @brief Solve enabled conditions on @p page.
 * @details Locked layers, bake stamps, and disabled components are skipped.
 */
SolveReport solveLayoutConditions(MEcs& ecs, entt::entity page, const SolveOptions& opts = {});

/**
 * @brief Solve every document page (non-master).
 */
SolveReport solveDocumentConditions(MEcs& ecs, const SolveOptions& opts = {});

/**
 * @brief True when any document item carries enabled shrink-to-text-height rules.
 */
bool documentHasShrinkConditions(MEcs& ecs);

} // namespace layout
} // namespace rigkit
