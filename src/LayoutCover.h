#pragma once

/**
 * @file
 * @brief Cover measurement model: resolve panels from printer-style numbers, build a flat sheet.
 * @details Type the numbers you have. Plus/minus says whether a value already contains its
 * neighbour (printer templates are messy). Build writes one flat page with panel guides.
 */

#include <string>
#include <vector>

namespace rigkit {

class MEcs;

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
	float fold = 0.f;
	FoldMode foldMode = FoldMode::AddToFlap;
	float safety = 10.f;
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
	float sheetWidth = 0.f;
	float sheetHeight = 0.f;
	std::string unit;
	std::string title;
};

/** @brief Resolve panel widths from the typed measurements (no ECS access). */
CoverResolved resolveCover(CoverSpec spec);
/** @brief Write one flat cover sheet with panel guides into @p ecs. */
CoverBuildResult buildCover(MEcs& ecs, const CoverSpec& spec, const std::string& fontPath);
const char* coverUnitName(CoverUnit unit);
float convertCoverMeasure(float value, CoverUnit from, CoverUnit to);
void applyCoverPreset(CoverSpec& spec, int preset);
/** @brief Re-express every measurement of @p spec in @p to. */
void convertCoverSpec(CoverSpec& spec, CoverUnit to);

} // namespace layout
} // namespace rigkit
