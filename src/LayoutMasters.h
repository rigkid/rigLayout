#pragma once

/**
 * @file
 * @brief Stamp house chrome (running head, folio, trim outline) onto the A-Left / A-Right masters.
 * @details Writes only existing PODs: `CLayoutMaster`, `CLayoutMasterItem`,
 * `CLayoutTextVariable`, `CText`, `CRectangle`, `CDrawStyle`, `CLayer` tags.
 */

#include <string>

#include "CLayout.h"

namespace rigkit {

class MEcs;

namespace layout {

/**
 * @brief Page box, margins and chrome switches `syncMasterChrome` falls back on.
 * @details The document's own `CPage` boxes and `CLayoutChrome` win when present; the spec only
 * stands in for a document that has none yet. Margins are in the spec's unit, facing-page style:
 * `marginOutside` is the verso left / recto right edge.
 */
struct MasterChromeSpec {
	bool mm = false; ///< Unit of the fallback box: millimetres, else inches.
	float width = 5.5f;
	float height = 8.5f;
	float marginTop = 0.55f;
	float marginOutside = 0.50f;
	float marginBottom = 0.60f;
	float marginInside = 0.70f;
	float bleed = 0.125f;
	ecs::CLayoutChrome chrome;
};

/**
 * @brief Create or refresh the A-Left / A-Right masters and their house chrome, then stamp.
 * @details Document-authored chrome frames on a master suppress the synthesised folio and head.
 * Ends with `instantiateMasters` so pages carry the stamps.
 */
void syncMasterChrome(MEcs& ecs, const MasterChromeSpec& spec);

} // namespace layout
} // namespace rigkit
