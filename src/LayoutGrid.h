#pragma once

/**
 * @file
 * @brief Modular page-grid math over `CLayoutGrid` + `CPage` (no UI).
 * @details Converts point gutters/baselines into page units once, then exposes
 * column / row / cell / baseline helpers for snap, conditions, and scripting.
 */

#include "CLayout.h"
#include "CPage.h"

#include <entt/entt.hpp>
#include <string>

namespace rigkit {

class MEcs;

namespace layout {

/** @brief Axis-aligned box in page units. */
struct LayoutRect {
	float x = 0.f;
	float y = 0.f;
	float w = 0.f;
	float h = 0.f;

	float left() const { return x; }
	float right() const { return x + w; }
	float top() const { return y; }
	float bottom() const { return y + h; }
	float centerX() const { return x + w * 0.5f; }
	float centerY() const { return y + h * 0.5f; }
};

/**
 * @brief Resolved modular grid for one page, all lengths in page units.
 */
struct PageGridMetrics {
	LayoutRect trim;
	LayoutRect margin;
	LayoutRect bleed;
	int cols = 1;
	int rows = 1;
	float colWidth = 0.f;
	float rowHeight = 0.f;
	float colGutter = 0.f;
	float rowGutter = 0.f;
	bool baselineEnabled = true;
	float baselineStart = 0.f; ///< page Y of first baseline
	float baselineStep = 0.f;  ///< page-unit increment (0 when disabled)
};

/** @brief Convert a length in points to @p unit (`mm`, `cm`, `in`, `pt`, `px`, `m`). */
float ptToPageUnit(float pt, const std::string& unit);

/** @brief Convert a page-unit length back to points. */
float pageUnitToPt(float value, const std::string& unit);

/**
 * @brief Build grid metrics from a page and optional document grid.
 * @details @p grid may be null (column/row count 1, no gutters, no baseline).
 */
PageGridMetrics computePageGrid(const ecs::CPage& page, const ecs::CLayoutGrid* grid);

/** @brief Lookup the document `CLayoutGrid` and compute metrics for @p page. */
PageGridMetrics computePageGrid(MEcs& ecs, entt::entity page);

LayoutRect trimBox(const PageGridMetrics& m);
LayoutRect marginBox(const PageGridMetrics& m);
LayoutRect bleedBox(const PageGridMetrics& m);

/** @brief Column rect (0-based @p col, @p span columns). Clamped to the grid. */
LayoutRect colRect(const PageGridMetrics& m, int col, int span = 1);

/** @brief Row rect (0-based @p row, @p span rows). Clamped to the grid. */
LayoutRect rowRect(const PageGridMetrics& m, int row, int span = 1);

/** @brief Modular cell covering [col, col+colSpan) x [row, row+rowSpan). */
LayoutRect cellRect(const PageGridMetrics& m, int col, int row, int colSpan = 1,
					int rowSpan = 1);

float colX(const PageGridMetrics& m, int col);
float colWidth(const PageGridMetrics& m, int span = 1);
float rowY(const PageGridMetrics& m, int row);
float rowHeight(const PageGridMetrics& m, int span = 1);

/** @brief Y of baseline line @p lineIndex (0 = first). Returns margin top when disabled. */
float baselineY(const PageGridMetrics& m, int lineIndex);

/** @brief Snap @p y down (or onto) the nearest baseline at or below. */
float snapToBaseline(const PageGridMetrics& m, float y);

} // namespace layout
} // namespace rigkit
