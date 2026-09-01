#include "LayoutOps.h"

#include "CRectangle.h"
#include "CRelationship.h"
#include "CStory.h"
#include "CText.h"
#include "CTransform.h"
#include "LayoutCompose.h"
#include "LayoutLayers.h"
#include "LayoutMeasure.h"
#include "ecs/MEcs.h"
#include "ecs/components/CGuide.h"

#include <algorithm>
#include <cmath>

namespace rigkit {
namespace layout {

const ecs::CLayoutGrid* findLayoutGrid(MEcs& ecs) {
	for (auto e : ecs.view<ecs::CLayoutGrid>()) {
		return &ecs.getComponent<ecs::CLayoutGrid>(e);
	}
	return nullptr;
}

void collectSnapTargets(MEcs& ecs, entt::entity page, std::vector<float>& xs, std::vector<float>& ys) {
	xs.clear();
	ys.clear();
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return;
	}
	const auto& sheet = ecs.getComponent<ecs::CPage>(page);
	xs.push_back(0.f);
	xs.push_back(sheet.width);
	xs.push_back(sheet.marginLeft);
	xs.push_back(sheet.width - sheet.marginRight);
	ys.push_back(0.f);
	ys.push_back(sheet.height);
	ys.push_back(sheet.marginTop);
	ys.push_back(sheet.height - sheet.marginBottom);
	if (const auto* grid = findLayoutGrid(ecs)) {
		const int cols = std::max(1, grid->columns);
		const float inner = std::max(0.f, sheet.width - sheet.marginLeft - sheet.marginRight);
		const float gutter = (sheet.unit == "mm") ? grid->gutter * 25.4f / 72.f : grid->gutter / 72.f;
		const float gutters = gutter * static_cast<float>(cols - 1);
		const float colW = std::max(0.001f, (inner - gutters) / static_cast<float>(cols));
		float x = sheet.marginLeft;
		for (int i = 0; i <= cols; ++i) {
			xs.push_back(x);
			if (i < cols) {
				x += colW;
				if (i + 1 < cols) {
					xs.push_back(x);
					x += gutter;
				}
			}
		}
		if (grid->baselineEnabled && grid->baselineIncrement > 0.f) {
			float inc = grid->baselineIncrement;
			if (sheet.unit == "in") {
				inc /= 72.f;
			} else if (sheet.unit == "mm") {
				inc *= 25.4f / 72.f;
			}
			float start = sheet.marginTop;
			if (sheet.unit == "in") {
				start += grid->baselineStart / 72.f;
			} else if (sheet.unit == "mm") {
				start += grid->baselineStart * 25.4f / 72.f;
			}
			for (float y = start; y < sheet.height - sheet.marginBottom + 1e-4f; y += inc) {
				ys.push_back(y);
			}
		}
	}
	for (auto e : ecs.view<ecs::CGuide, ecs::CRelationship>()) {
		if (ecs.getComponent<ecs::CRelationship>(e).parent != page) {
			continue;
		}
		const auto& g = ecs.getComponent<ecs::CGuide>(e);
		if (g.vertical) {
			xs.push_back(g.position);
		} else {
			ys.push_back(g.position);
		}
	}
}

float snapScalar(float v, const std::vector<float>& targets, float radius) {
	float best = v;
	float bestD = radius;
	for (float t : targets) {
		const float d = std::abs(v - t);
		if (d < bestD) {
			bestD = d;
			best = t;
		}
	}
	return best;
}

entt::entity createTextFrame(MEcs& ecs, entt::entity page, float x, float y, float w, float h,
							 float fontSize, entt::entity documentLayer) {
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return entt::null;
	}
	auto e = ecs.createEntity("text-frame");
	ecs::CRectangle rect;
	rect.x = 0.f;
	rect.y = 0.f;
	rect.width = w;
	rect.height = h;
	ecs.addComponent(e, rect);
	ecs::CText text;
	text.fontSize = fontSize;
	text.rgba = {0.12f, 0.12f, 0.14f, 1.f};
	ecs.addComponent(e, text);
	ecs.addComponent(e, ecs::CTextFrame{});
	ecs::CTransform xf;
	xf.position = {x, y, 0.f};
	ecs.addComponent(e, xf);
	ecs.addComponent(e, ecs::CRelationship{page});
	attachItemToPageLayer(ecs, e, page, documentLayer);
	return e;
}

entt::entity firstStoryFlow(MEcs& ecs) {
	for (auto e : ecs.view<ecs::CStoryFlow>()) {
		return e;
	}
	return entt::null;
}

void ensureFrameOnChain(MEcs& ecs, entt::entity frame) {
	auto flow = firstStoryFlow(ecs);
	if (flow == entt::null || frame == entt::null) {
		return;
	}
	entt::entity chain = entt::null;
	for (auto e : ecs.view<ecs::CLayoutFrameChain>()) {
		if (ecs.getComponent<ecs::CLayoutFrameChain>(e).story == flow) {
			chain = e;
			break;
		}
	}
	if (chain == entt::null) {
		chain = ecs.createEntity("frame-chain");
		ecs::CLayoutFrameChain c;
		c.story = flow;
		ecs.addComponent(chain, c);
	}
	auto& frames = ecs.getComponent<ecs::CLayoutFrameChain>(chain).frames;
	if (std::find(frames.begin(), frames.end(), frame) == frames.end()) {
		frames.push_back(frame);
	}
}

void linkFramesOnChain(MEcs& ecs, entt::entity from, entt::entity to) {
	ensureFrameOnChain(ecs, from);
	ensureFrameOnChain(ecs, to);
}

void beginSectionOnPage(MEcs& ecs, entt::entity page, const std::string& name, int style,
						int startAt, const std::string& prefix, int startSide) {
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return;
	}
	ecs::CLayoutSection sec;
	sec.name = name;
	sec.numberingStyle = style;
	sec.startAt = startAt;
	sec.prefix = prefix;
	sec.startSide = startSide;
	if (ecs.hasComponent<ecs::CLayoutSection>(page)) {
		ecs.getComponent<ecs::CLayoutSection>(page) = sec;
	} else {
		ecs.addComponent(page, sec);
	}
}

void applyMasterToPageRange(MEcs& ecs, entt::entity master, int fromIdx, int toIdx) {
	if (master == entt::null || !ecs.hasComponent<ecs::CLayoutMaster>(master)) {
		return;
	}
	if (fromIdx > toIdx) {
		std::swap(fromIdx, toIdx);
	}
	std::vector<entt::entity> pages;
	for (auto e : ecs.view<ecs::CPage>()) {
		if (!ecs.hasComponent<ecs::CLayoutMaster>(e)) {
			pages.push_back(e);
		}
	}
	std::sort(pages.begin(), pages.end(), [&](entt::entity a, entt::entity b) {
		return ecs.getComponent<ecs::CPage>(a).index < ecs.getComponent<ecs::CPage>(b).index;
	});
	for (int i = fromIdx; i <= toIdx; ++i) {
		if (i < 0 || i >= static_cast<int>(pages.size())) {
			continue;
		}
		const auto page = pages[static_cast<size_t>(i)];
		if (ecs.hasComponent<ecs::CLayoutAppliedMaster>(page)) {
			ecs.getComponent<ecs::CLayoutAppliedMaster>(page).master = master;
		} else {
			ecs.addComponent(page, ecs::CLayoutAppliedMaster{master});
		}
	}
	TextMeasure measure;
	instantiateMasters(ecs, &measure);
}

entt::entity insertStoryTable(MEcs& ecs, int rows, int cols, int headerRows, entt::entity afterBlock,
							  entt::entity page) {
	auto flow = firstStoryFlow(ecs);
	if (flow == entt::null) {
		flow = ecs.createEntity("story");
		ecs.addComponent(flow, ecs::CStoryFlow{});
		if (page != entt::null) {
			ecs.addComponent(flow, ecs::CRelationship{page});
		}
	}
	auto table = ecs.createEntity("table");
	ecs::CStoryTable t;
	t.columnCount = std::max(1, cols);
	t.headerRowCount = std::max(0, headerRows);
	for (int r = 0; r < std::max(1, rows); ++r) {
		for (int c = 0; c < t.columnCount; ++c) {
			auto para = ecs.createEntity("table-cell");
			ecs::CStoryParagraph p;
			p.runs.push_back({(r < t.headerRowCount) ? "Header" : "Cell", entt::null});
			ecs.addComponent(para, p);
			t.cells.push_back({c, r, 1, 1, {para}});
		}
	}
	ecs.addComponent(table, t);
	auto& blocks = ecs.getComponent<ecs::CStoryFlow>(flow).blocks;
	int at = static_cast<int>(blocks.size());
	if (afterBlock != entt::null) {
		for (int i = 0; i < static_cast<int>(blocks.size()); ++i) {
			if (blocks[static_cast<size_t>(i)] == afterBlock) {
				at = i + 1;
				break;
			}
		}
	}
	blocks.insert(blocks.begin() + at, table);
	return table;
}

void applyFacingMargins(ecs::CPage& page, float top, float outside, float bottom, float inside,
						bool verso) {
	page.marginTop = top;
	page.marginBottom = bottom;
	if (verso) {
		page.marginLeft = outside;
		page.marginRight = inside;
	} else {
		page.marginLeft = inside;
		page.marginRight = outside;
	}
}

void readFacingMargins(const ecs::CPage& page, bool verso, float& top, float& outside, float& bottom,
					   float& inside) {
	top = page.marginTop;
	bottom = page.marginBottom;
	if (verso) {
		outside = page.marginLeft;
		inside = page.marginRight;
	} else {
		inside = page.marginLeft;
		outside = page.marginRight;
	}
}

} // namespace layout
} // namespace rigkit
