#pragma once

/**
 * @file
 * @brief Cover measurement model: resolve panels from printer-style numbers, build a sheet.
 * @details Type the numbers you have. Plus/minus says whether a value already contains its
 * neighbour (printer templates are messy). Build supports a single flat sheet (POD upload)
 * or one page per panel as an N-leaf spread (Back|Spine|Front) for spine edits and masters.
 *
 * Resolve order matches CoverBuilder `resolveSizes` (SharedTools.jsxinc): wrap → fold →
 * hinge → quarter-bind. Panel order matches `createBlueprint`. RigKit adds validation JS
 * did not (wrap/fold/binding overflow). InclBleed with wrap < bleed errors here; JS left
 * bleed unchanged.
 */

#include <entt/entt.hpp>
#include <string>
#include <vector>

namespace rigkit {

class MEcs;
namespace ecs {
struct CBookBinding;
}

namespace layout {

enum class CoverUnit { Mm = 0, Inch = 1, Pt = 2 };

/** @brief Hinge/score: 0 = already inside page width, 1 = extra width. */
enum class HingeMode { Inside = 0, Extra = 1 };

/**
 * @brief Wrap vs bleed.
 * 0 = wrap is taken from bleed, 1 = wrap adds to bleed,
 * 2 = wrap measurement already includes bleed.
 */
enum class WrapMode { FromBleed = 0, AddToBleed = 1, InclBleed = 2 };

/**
 * @brief Fold vs flap / page width.
 * 0 = fold is a mark on the flap, 1 = fold adds to flap,
 * 2 = fold comes out of page width and onto the flap.
 */
enum class FoldMode { OnFlap = 0, AddToFlap = 1, FromWidth = 2 };

/**
 * @brief Flaps, or quarter-binding exclusive/inclusive of page width.
 */
enum class BindMode { Flaps = 0, BindingExcl = 1, BindingIncl = 2 };

/**
 * @brief How buildCover lays out the resolved panels.
 * @details Flat = one wide page (POD). Spread = one page per panel, facing
 * allPagesSpread (default for spine wraps).
 */
enum class CoverBuildMode { Flat = 0, Spread = 1 };

struct CoverSpec {
	std::string name = "Cover";
	CoverUnit unit = CoverUnit::Mm;
	float width = 129.f;
	float height = 198.f;
	float spine = 12.f;
	float bleed = 3.f;
	float hinge = 0.f;
	HingeMode hingeMode = HingeMode::Inside;
	float wrap = 0.f;
	WrapMode wrapMode = WrapMode::AddToBleed;
	float flapOrBind = 0.f;
	BindMode bindMode = BindMode::Flaps;
	/// Extra flaps when @c bindMode is BindingExcl / BindingIncl (CoverBuilder keeps both).
	float flap = 0.f;
	float fold = 0.f;
	FoldMode foldMode = FoldMode::AddToFlap;
	float safety = 10.f;
	CoverBuildMode buildMode = CoverBuildMode::Spread;
};

struct CoverPanel {
	std::string label;
	float x = 0.f;
	float width = 0.f;
};

struct CoverResolved {
	bool ok = false;
	std::string error;
	CoverUnit unit = CoverUnit::Mm;
	float pageWidth = 0.f;
	float pageHeight = 0.f;
	float spine = 0.f;
	float bleed = 0.f;
	float hinge = 0.f;
	float flap = 0.f;
	float binding = 0.f;
	float fold = 0.f;
	float wrap = 0.f;
	float safety = 0.f;
	float sheetWidth = 0.f;
	float sheetHeight = 0.f;
	std::vector<CoverPanel> panels;
};

struct CoverBuildResult {
	bool ok = false;
	std::string error;
	int panels = 0;
	int pages = 0;
	float sheetWidth = 0.f;
	float sheetHeight = 0.f;
	std::string unit;
	std::string title;
	CoverBuildMode mode = CoverBuildMode::Flat;
};

/**
 * @brief Spine width from page count + binding (plan §7.1 / `rig.book.binding`).
 * @details `spine = pageCount/2 × paperCaliper` (+ `2×boardThickness` when form is
 * case). Uses `spineOverride` when set. Result is expressed in @p outUnit.
 */
float computedSpine(unsigned pageCount, const ecs::CBookBinding& binding, CoverUnit outUnit);

/**
 * @brief Copy hinge/wrap/flap/fold from binding and set @p spec.spine via computedSpine.
 * @details Does not change trim width/height/bleed. Clears override only when calling
 * with useOverride=false semantics: if binding.hasSpineOverride, that value wins.
 */
void applyBindingToCoverSpec(CoverSpec& spec, unsigned pageCount,
							 const ecs::CBookBinding& binding);

/** @brief Resolve panel widths from the typed measurements (no ECS access). */
CoverResolved resolveCover(CoverSpec spec);
/**
 * @brief Write cover geometry into @p ecs (flat sheet or multi-page spread).
 * @details Spread mode creates panel-role masters and sets facing allPagesSpread.
 */
CoverBuildResult buildCover(MEcs& ecs, const CoverSpec& spec, const std::string& fontPath);
const char* coverUnitName(CoverUnit unit);
float convertCoverMeasure(float value, CoverUnit from, CoverUnit to);
void applyCoverPreset(CoverSpec& spec, int preset);
/** @brief Re-express every measurement of @p spec in @p to. */
void convertCoverSpec(CoverSpec& spec, CoverUnit to);

/**
 * @brief Table-driven resolveCover goldens (CoverBuilder + Relay presets).
 * @return false and a message in @p fail when a case mismatches.
 */
bool coverResolveGoldens(std::string& fail);

/** @brief CLayoutMaster.side for a cover panel label; -1 if not a cover role. */
int coverMasterSideForLabel(const std::string& label);

/**
 * @brief Change the spine of a cover this session built.
 * @return Empty on success, otherwise a reason.
 * @details Spread covers resize the Spine page. A flat sheet shifts art to the
 * right of the spine and redraws the guide layer.
 */
std::string correctCoverSpine(MEcs& ecs, float newSpine, const std::string& fontPath);

/**
 * @brief Write trim, spine, bleed, and sheet size into the bottom slug.
 * @param finish Optional finish line (matte, gloss). Empty omits it.
 * @param profile Optional colour-profile name. Empty omits it.
 */
std::string placeCoverSlug(MEcs& ecs, const std::string& finish, const std::string& profile,
						   const std::string& fontPath);

/**
 * @brief Draw an ISBN-13 (or ISBN-10) EAN barcode on the Back panel.
 * @param preferPage Used when the document has no Back panel.
 */
std::string placeIsbnBarcode(MEcs& ecs, const std::string& isbn, const std::string& fontPath,
							 entt::entity preferPage);

/**
 * @brief Four-page endpaper document: stuckdown, endpaper spread, stuckdown.
 * @details The middle pages carry an empty bleed frame ready for placed art.
 */
CoverBuildResult buildEndpapers(MEcs& ecs, float width, float height, float bleed, CoverUnit unit,
								const std::string& fontPath);

} // namespace layout
} // namespace rigkit
