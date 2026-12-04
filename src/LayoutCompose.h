#pragma once

/**
 * @file
 * @brief Bake story text and styles into placed `CText` runs on layout pages.
 * @details Runs in Setup or on demand, never per frame. A later bake clears what the previous
 * one marked with `CLayoutBake`.
 */

#include <entt/entt.hpp>
#include <string>
#include <vector>

#include "ecs/PropertyReflection.h"

namespace rigkit {

class MEcs;

namespace layout {

struct ComposeOptions {
	std::string packetRoot;			///< Directory containing the .rig (asset path root)
	std::string defaultFontPath;	///< Relative or absolute face for body text
	std::string boldFontPath;		///< Face used when a character style sets bold
	std::string italicFontPath;		///< Face used when a character style sets italic
	std::string boldItalicFontPath; ///< Face used when a character style sets both
	std::string monoFontPath;		///< Face for Code / Verbatim (fenced blocks, inline code)
	std::string hyphenationDic;		///< Liang pattern file (libhyphen .dic). Empty = try
									///< data/hyph/hyph_en_US.dic next to the app.
	bool clearPreviousBake = true;
	bool streamCsvRegistry = false; ///< Second pass - full CSV as extra pages
	int csvRowsPerPage = 40;
};

/**
 * @brief Ensure default visual styles exist for common story style names.
 * @details Creates layout paragraph/character style entities for the house
 * names (Paragraph, Title, Heading, Code, ..., Italic, Bold) and any other story
 * styles the document brought in. Unmapped incoming styles inherit Paragraph.
 * Code / Verbatim use @p opts.monoFontPath when set.
 */
void ensureDefaultStylesheet(MEcs& ecs, const ComposeOptions& opts);

/**
 * @brief Populate runtime style/flow names and paint RGBA caches after loading a `.rig`.
 * @details `rig.meta.named` carries display names on the entity (`MEcs::entityName`),
 * not duplicated inside the layout/story component JSON. Call after deserializing
 * a document (also invoked automatically by `composeDocument`).
 */
void hydrateStyleNames(MEcs& ecs);

/**
 * @brief Bake story flows into placed `CText` (and simple table / image runs) on pages.
 * @details Runs in Setup / on demand - not every frame. Packet-relative
 * `CAssetRef` paths resolve against @p opts.packetRoot.
 * @return Number of text runs placed.
 */
int composeDocument(MEcs& ecs, const ComposeOptions& opts);

class TextMeasure;

/**
 * @brief Stamp master items onto document pages, resolving folio tokens.
 * @details Safe to call without a story compose (CSV pages). Previous stamps
 * marked `CLayoutBake` that came from a master are replaced. @p measure
 * sizes folio alignment when present.
 */
int instantiateMasters(MEcs& ecs, TextMeasure* measure = nullptr);

/** @brief Find or create a Font `CAssetRef` for @p path. */
entt::entity ensureFontAsset(MEcs& ecs, const std::string& path);

/**
 * @brief Prefer a body face already on the document (skip Bold/Italic filenames).
 * @details Used by chrome and blank text frames so PDF strictFonts has a face.
 */
entt::entity documentBodyFont(MEcs& ecs);

/** @brief Mark bake output entities so a later compose can clear them. */
struct CLayoutBake {
	static constexpr bool kNoProperties = true;
	bool baked = true;
	float width = 0.f;					 ///< measured advance in page units (0 = unknown)
	entt::entity storyBlock{entt::null}; ///< source story paragraph / image / table block
	entt::entity frame{entt::null};		 ///< text frame that owned this ink when composed
	int tableColumn = -1;
	int tableRow = -1;
};

/** @brief Page created by overflow - destroyed on the next compose. */
struct CLayoutOverflowPage {
	static constexpr bool kNoProperties = true;
	bool overflow = true;
};

/** @brief Host-owned item on a master (header / folio). */
struct CLayoutMasterItem {
	static constexpr bool kNoProperties = true;
	int role = 0; ///< 0 = running header, 1 = folio
};

/**
 * @brief Links a document-page stamp (or override) to its master child.
 * @details Regenerable stamps carry this plus `CLayoutBake`. InDesign-style
 * Ctrl+Shift override drops bake and sets `overridden` so restamp skips that
 * source on the page.
 */
struct CLayoutMasterSource {
	static constexpr bool kNoProperties = true;
	entt::entity source{entt::null};
	bool overridden = false;
};

/**
 * @brief Live token on master (or stamped) text - fulfillment, not a Contract schema.
 * @details `{{page}}` / `{{pageCount}}` / `{{title}}` / `{{section}}` in `CText` also resolve.
 */
struct CLayoutTextVariable {
	int kind = 0;  ///< 0 = page, 1 = page count, 2 = document title, 3 = section
	int align = 0; ///< 0 left, 1 center, 2 right - shifts stamp x

	std::vector<sProp> GetProperties() {
		static const char* const kKind[] = {"Page", "Page Count", "Title", "Section"};
		static const char* const kAlign[] = {"Left", "Center", "Right"};
		return {{0, "Kind", EPT_ENUM, &kind, kKind, 4}, {1, "Align", EPT_ENUM, &align, kAlign, 3}};
	}
};

} // namespace layout
} // namespace rigkit
