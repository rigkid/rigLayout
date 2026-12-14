#include "LayoutGrid.h"

#include "LayoutOps.h"
#include "ecs/MEcs.h"

#include <algorithm>
#include <cmath>

namespace rigkit {
namespace layout {
namespace {

float clampSpan(int index, int span, int count) {
	if (count <= 0) {
		return 0.f;
	}
	const int i = std::clamp(index, 0, count - 1);
	const int s = std::max(1, span);
	return static_cast<float>(std::min(s, count - i));
}

} // namespace

float ptToPageUnit(float pt, const std::string& unit) {
	if (unit == "mm") {
		return pt * 25.4f / 72.f;
	}
	if (unit == "cm") {
		return pt * 2.54f / 72.f;
	}
	if (unit == "m") {
		return pt * 0.0254f / 72.f;
	}
	if (unit == "in") {
		return pt / 72.f;
	}
	// pt, px, and unknown: treat as already page-native (1:1).
	return pt;
}

float pageUnitToPt(float value, const std::string& unit) {
	if (unit == "mm") {
		return value * 72.f / 25.4f;
	}
	if (unit == "cm") {
		return value * 72.f / 2.54f;
	}
	if (unit == "m") {
		return value * 72.f / 0.0254f;
	}
	if (unit == "in") {
		return value * 72.f;
	}
	return value;
}

PageGridMetrics computePageGrid(const ecs::CPage& page, const ecs::CLayoutGrid* grid) {
	PageGridMetrics m;
	m.trim = {0.f, 0.f, page.width, page.height};
	m.margin = {page.marginLeft, page.marginTop,
				std::max(0.f, page.width - page.marginLeft - page.marginRight),
				std::max(0.f, page.height - page.marginTop - page.marginBottom)};
	m.bleed = {-page.bleedLeft, -page.bleedTop,
			   page.width + page.bleedLeft + page.bleedRight,
			   page.height + page.bleedTop + page.bleedBottom};

	m.cols = 1;
	m.rows = 1;
	m.colGutter = 0.f;
	m.rowGutter = 0.f;
	m.colWidth = m.margin.w;
	m.rowHeight = m.margin.h;
	m.baselineEnabled = false;
	m.baselineStart = m.margin.y;
	m.baselineStep = 0.f;

	if (!grid) {
		return m;
	}

	m.cols = std::max(1, grid->columns);
	m.rows = std::max(1, grid->rows);
	m.colGutter = ptToPageUnit(std::max(0.f, grid->gutter), page.unit);
	m.rowGutter = ptToPageUnit(std::max(0.f, grid->rowGutter), page.unit);

	const float colGutters = m.colGutter * static_cast<float>(m.cols - 1);
	m.colWidth = std::max(0.001f, (m.margin.w - colGutters) / static_cast<float>(m.cols));
	const float rowGutters = m.rowGutter * static_cast<float>(m.rows - 1);
	m.rowHeight = std::max(0.001f, (m.margin.h - rowGutters) / static_cast<float>(m.rows));

	m.baselineEnabled = grid->baselineEnabled && grid->baselineIncrement > 0.f;
	if (m.baselineEnabled) {
		m.baselineStep = ptToPageUnit(grid->baselineIncrement, page.unit);
		m.baselineStart = m.margin.y + ptToPageUnit(std::max(0.f, grid->baselineStart), page.unit);
	}
	return m;
}

PageGridMetrics computePageGrid(MEcs& ecs, entt::entity page) {
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return {};
	}
	return computePageGrid(ecs.getComponent<ecs::CPage>(page), findLayoutGrid(ecs));
}

LayoutRect trimBox(const PageGridMetrics& m) {
	return m.trim;
}

LayoutRect marginBox(const PageGridMetrics& m) {
	return m.margin;
}

LayoutRect bleedBox(const PageGridMetrics& m) {
	return m.bleed;
}

float colX(const PageGridMetrics& m, int col) {
	const int c = std::clamp(col, 0, std::max(0, m.cols - 1));
	return m.margin.x + static_cast<float>(c) * (m.colWidth + m.colGutter);
}

float colWidth(const PageGridMetrics& m, int span) {
	const float s = clampSpan(0, span, m.cols);
	if (s <= 0.f) {
		return 0.f;
	}
	return s * m.colWidth + (s - 1.f) * m.colGutter;
}

float rowY(const PageGridMetrics& m, int row) {
	const int r = std::clamp(row, 0, std::max(0, m.rows - 1));
	return m.margin.y + static_cast<float>(r) * (m.rowHeight + m.rowGutter);
}

float rowHeight(const PageGridMetrics& m, int span) {
	const float s = clampSpan(0, span, m.rows);
	if (s <= 0.f) {
		return 0.f;
	}
	return s * m.rowHeight + (s - 1.f) * m.rowGutter;
}

LayoutRect colRect(const PageGridMetrics& m, int col, int span) {
	const int c = std::clamp(col, 0, std::max(0, m.cols - 1));
	const float s = clampSpan(c, span, m.cols);
	return {colX(m, c), m.margin.y, s * m.colWidth + (s - 1.f) * m.colGutter, m.margin.h};
}

LayoutRect rowRect(const PageGridMetrics& m, int row, int span) {
	const int r = std::clamp(row, 0, std::max(0, m.rows - 1));
	const float s = clampSpan(r, span, m.rows);
	return {m.margin.x, rowY(m, r), m.margin.w, s * m.rowHeight + (s - 1.f) * m.rowGutter};
}

LayoutRect cellRect(const PageGridMetrics& m, int col, int row, int colSpan, int rowSpan) {
	const int c = std::clamp(col, 0, std::max(0, m.cols - 1));
	const int r = std::clamp(row, 0, std::max(0, m.rows - 1));
	const float cs = clampSpan(c, colSpan, m.cols);
	const float rs = clampSpan(r, rowSpan, m.rows);
	return {colX(m, c), rowY(m, r), cs * m.colWidth + (cs - 1.f) * m.colGutter,
			rs * m.rowHeight + (rs - 1.f) * m.rowGutter};
}

float baselineY(const PageGridMetrics& m, int lineIndex) {
	if (!m.baselineEnabled || m.baselineStep <= 0.f) {
		return m.margin.y;
	}
	const int i = std::max(0, lineIndex);
	return m.baselineStart + static_cast<float>(i) * m.baselineStep;
}

float snapToBaseline(const PageGridMetrics& m, float y) {
	if (!m.baselineEnabled || m.baselineStep <= 0.f) {
		return y;
	}
	if (y <= m.baselineStart) {
		return m.baselineStart;
	}
	const float t = (y - m.baselineStart) / m.baselineStep;
	const float snapped = m.baselineStart + std::floor(t + 1e-4f) * m.baselineStep;
	// Prefer the next baseline at or below y; if y sits past the last useful
	// line, still return the computed slot (callers clamp to the page).
	return snapped;
}

} // namespace layout
} // namespace rigkit
