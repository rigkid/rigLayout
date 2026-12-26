#include "LayoutOps.h"

#include "ecs/MEcs.h"
#include "CAssetRef.h"
#include "CColor.h"
#include "CDrawStyle.h"
#include "CEllipse.h"
#include "CGuide.h"
#include "CImageFit.h"
#include "CLayer.h"
#include "CLayout.h"
#include "CLine.h"
#include "CPath.h"
#include "CTags.h"
#include "CProject.h"
#include "CRectangle.h"
#include "CRelationship.h"
#include "CStory.h"
#include "CText.h"
#include "CTransform.h"
#include "CTransient.h"
#include "DocumentEnvelope.h"
#include "LayoutCompose.h"
#include "LayoutGrid.h"
#include "LayoutLayers.h"
#include "LayoutMeasure.h"
#include "rig/pages.h"

#include <string>

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace rigkit {
namespace layout {

const ecs::CLayoutGrid* findLayoutGrid(MEcs& ecs) {
	for (auto e : ecs.view<ecs::CLayoutGrid>()) {
		return &ecs.getComponent<ecs::CLayoutGrid>(e);
	}
	return nullptr;
}

void collectSnapTargets(MEcs& ecs, entt::entity page, std::vector<float>& xs,
						std::vector<float>& ys) {
	xs.clear();
	ys.clear();
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return;
	}
	const auto metrics = computePageGrid(ecs, page);
	xs.push_back(metrics.trim.x);
	xs.push_back(metrics.trim.right());
	xs.push_back(metrics.margin.x);
	xs.push_back(metrics.margin.right());
	ys.push_back(metrics.trim.y);
	ys.push_back(metrics.trim.bottom());
	ys.push_back(metrics.margin.y);
	ys.push_back(metrics.margin.bottom());
	if (metrics.bleed.x < metrics.trim.x - 1e-4f) {
		xs.push_back(metrics.bleed.x);
	}
	if (metrics.bleed.right() > metrics.trim.right() + 1e-4f) {
		xs.push_back(metrics.bleed.right());
	}
	if (metrics.bleed.y < metrics.trim.y - 1e-4f) {
		ys.push_back(metrics.bleed.y);
	}
	if (metrics.bleed.bottom() > metrics.trim.bottom() + 1e-4f) {
		ys.push_back(metrics.bleed.bottom());
	}
	for (int i = 0; i <= metrics.cols; ++i) {
		const float x = (i < metrics.cols) ? colX(metrics, i) : metrics.margin.right();
		xs.push_back(x);
		if (i < metrics.cols && metrics.colGutter > 1e-4f && i + 1 < metrics.cols) {
			xs.push_back(colX(metrics, i) + metrics.colWidth);
		}
	}
	if (metrics.rows > 1) {
		for (int i = 0; i <= metrics.rows; ++i) {
			const float y = (i < metrics.rows) ? rowY(metrics, i) : metrics.margin.bottom();
			ys.push_back(y);
			if (i < metrics.rows && metrics.rowGutter > 1e-4f && i + 1 < metrics.rows) {
				ys.push_back(rowY(metrics, i) + metrics.rowHeight);
			}
		}
	}
	if (metrics.baselineEnabled && metrics.baselineStep > 0.f) {
		for (float y = metrics.baselineStart; y < metrics.margin.bottom() + 1e-4f;
			 y += metrics.baselineStep) {
			ys.push_back(y);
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

namespace {

void collectSmartAxisTargets(MEcs& ecs, entt::entity page, entt::entity exclude,
							 std::vector<float>& xs, std::vector<float>& ys) {
	xs.clear();
	ys.clear();
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return;
	}
	const auto metrics = computePageGrid(ecs, page);
	xs.push_back(metrics.trim.centerX());
	ys.push_back(metrics.trim.centerY());
	xs.push_back(metrics.margin.centerX());
	ys.push_back(metrics.margin.centerY());

	for (auto e : pageLayerStack(ecs, page, false)) {
		if (e == exclude || e == page) {
			continue;
		}
		if (!layerVisible(ecs, e) || layerLocked(ecs, e)) {
			continue;
		}
		if (documentLayerHasAnyTag(ecs, e, {"guide", "proof"})) {
			continue;
		}
		if (ecs.hasComponent<ecs::CGuide>(e) || ecs.hasComponent<ecs::CLine>(e)) {
			continue;
		}
		float bx = 0.f, by = 0.f, bw = 0.f, bh = 0.f;
		if (!framePageBounds(ecs, e, bx, by, bw, bh) || bw < 1e-4f || bh < 1e-4f) {
			continue;
		}
		xs.push_back(bx);
		xs.push_back(bx + bw * 0.5f);
		xs.push_back(bx + bw);
		ys.push_back(by);
		ys.push_back(by + bh * 0.5f);
		ys.push_back(by + bh);
	}
}

struct AxisSnap {
	float delta = 0.f;
	float linePos = 0.f;
	bool hit = false;
};

AxisSnap bestAxisSnap(const float candidates[3], const std::vector<float>& targets, float radius) {
	AxisSnap best;
	float bestD = radius;
	for (int i = 0; i < 3; ++i) {
		const float c = candidates[i];
		for (float t : targets) {
			const float d = std::abs(c - t);
			if (d < bestD) {
				bestD = d;
				best.delta = t - c;
				best.linePos = t;
				best.hit = true;
			}
		}
	}
	return best;
}

} // namespace

SmartSnapResult smartSnapRect(MEcs& ecs, entt::entity page, float x, float y, float w, float h,
							  float radius, entt::entity exclude) {
	SmartSnapResult out;
	if (w < 1e-4f || h < 1e-4f || radius <= 0.f) {
		return out;
	}
	std::vector<float> xs, ys;
	collectSmartAxisTargets(ecs, page, exclude, xs, ys);
	const float xcands[3] = {x, x + w * 0.5f, x + w};
	const float ycands[3] = {y, y + h * 0.5f, y + h};
	const AxisSnap sx = bestAxisSnap(xcands, xs, radius);
	const AxisSnap sy = bestAxisSnap(ycands, ys, radius);
	if (sx.hit) {
		out.dx = sx.delta;
		out.lines.push_back({true, sx.linePos});
	}
	if (sy.hit) {
		out.dy = sy.delta;
		out.lines.push_back({false, sy.linePos});
	}
	return out;
}

float smartSnapScalar(MEcs& ecs, entt::entity page, float v, bool vertical, float radius,
					  entt::entity exclude, std::vector<SmartGuideLine>* lines) {
	if (radius <= 0.f) {
		return v;
	}
	std::vector<float> xs, ys;
	collectSmartAxisTargets(ecs, page, exclude, xs, ys);
	const auto& targets = vertical ? xs : ys;
	float best = v;
	float bestD = radius;
	float linePos = v;
	bool hit = false;
	for (float t : targets) {
		const float d = std::abs(v - t);
		if (d < bestD) {
			bestD = d;
			best = t;
			linePos = t;
			hit = true;
		}
	}
	if (hit && lines) {
		lines->push_back({vertical, linePos});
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
	text.font = documentBodyFont(ecs);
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

entt::entity frameChainOf(MEcs& ecs, entt::entity frame) {
	if (frame == entt::null) {
		return entt::null;
	}
	for (auto e : ecs.view<ecs::CLayoutFrameChain>()) {
		const auto& frames = ecs.getComponent<ecs::CLayoutFrameChain>(e).frames;
		if (std::find(frames.begin(), frames.end(), frame) != frames.end()) {
			return e;
		}
	}
	return entt::null;
}

namespace {

entt::entity chainForFrame(MEcs& ecs, entt::entity frame) {
	return frameChainOf(ecs, frame);
}

entt::entity storyForFrame(MEcs& ecs, entt::entity frame) {
	const auto chain = chainForFrame(ecs, frame);
	if (chain != entt::null) {
		return ecs.getComponent<ecs::CLayoutFrameChain>(chain).story;
	}
	return firstStoryFlow(ecs);
}

} // namespace

void ensureFrameOnChain(MEcs& ecs, entt::entity frame) {
	auto flow = storyForFrame(ecs, frame);
	if (flow == entt::null || frame == entt::null) {
		return;
	}
	entt::entity chain = chainForFrame(ecs, frame);
	if (chain == entt::null) {
		for (auto e : ecs.view<ecs::CLayoutFrameChain>()) {
			if (ecs.getComponent<ecs::CLayoutFrameChain>(e).story == flow) {
				chain = e;
				break;
			}
		}
	}
	if (chain == entt::null) {
		chain = ecs.createEntity("frame-chain");
		ecs::CLayoutFrameChain c;
		c.story = flow;
		c.fixed = true;
		ecs.addComponent(chain, c);
	} else {
		ecs.getComponent<ecs::CLayoutFrameChain>(chain).fixed = true;
	}
	auto& frames = ecs.getComponent<ecs::CLayoutFrameChain>(chain).frames;
	if (std::find(frames.begin(), frames.end(), frame) == frames.end()) {
		frames.push_back(frame);
	}
}

void linkFramesOnChain(MEcs& ecs, entt::entity from, entt::entity to) {
	if (from == entt::null || to == entt::null || from == to) {
		return;
	}
	auto flow = storyForFrame(ecs, from);
	if (flow == entt::null) {
		flow = firstStoryFlow(ecs);
	}
	if (flow == entt::null) {
		return;
	}
	entt::entity chain = chainForFrame(ecs, from);
	if (chain == entt::null) {
		for (auto e : ecs.view<ecs::CLayoutFrameChain>()) {
			if (ecs.getComponent<ecs::CLayoutFrameChain>(e).story == flow) {
				chain = e;
				break;
			}
		}
	}
	if (chain == entt::null) {
		chain = ecs.createEntity("frame-chain");
		ecs::CLayoutFrameChain c;
		c.story = flow;
		c.fixed = true;
		ecs.addComponent(chain, c);
	}
	auto& frames = ecs.getComponent<ecs::CLayoutFrameChain>(chain).frames;
	ecs.getComponent<ecs::CLayoutFrameChain>(chain).story = flow;
	ecs.getComponent<ecs::CLayoutFrameChain>(chain).fixed = true;
	// Drop `to` from every chain so it cannot appear twice.
	unlinkFrameFromChains(ecs, to);
	auto it = std::find(frames.begin(), frames.end(), from);
	if (it == frames.end()) {
		frames.push_back(from);
		frames.push_back(to);
		return;
	}
	frames.insert(it + 1, to);
}

bool frameChainOverset(MEcs& ecs, entt::entity frame) {
	if (frame == entt::null || !ecs.hasComponent<ecs::CTextFrame>(frame)) {
		return false;
	}
	return ecs.getComponent<ecs::CTextFrame>(frame).overset;
}

entt::entity prevFrameOnChain(MEcs& ecs, entt::entity frame) {
	const auto chain = frameChainOf(ecs, frame);
	if (chain == entt::null) {
		return entt::null;
	}
	const auto& frames = ecs.getComponent<ecs::CLayoutFrameChain>(chain).frames;
	for (size_t i = 1; i < frames.size(); ++i) {
		if (frames[i] == frame) {
			return frames[i - 1];
		}
	}
	return entt::null;
}

entt::entity nextFrameOnChain(MEcs& ecs, entt::entity frame) {
	const auto chain = frameChainOf(ecs, frame);
	if (chain == entt::null) {
		return entt::null;
	}
	const auto& frames = ecs.getComponent<ecs::CLayoutFrameChain>(chain).frames;
	for (size_t i = 0; i + 1 < frames.size(); ++i) {
		if (frames[i] == frame) {
			return frames[i + 1];
		}
	}
	return entt::null;
}

void insertFrameBeforeOnChain(MEcs& ecs, entt::entity before, entt::entity frame) {
	if (before == entt::null || frame == entt::null || before == frame) {
		return;
	}
	ensureFrameOnChain(ecs, before);
	entt::entity chain = chainForFrame(ecs, before);
	if (chain == entt::null) {
		return;
	}
	unlinkFrameFromChains(ecs, frame);
	auto& frames = ecs.getComponent<ecs::CLayoutFrameChain>(chain).frames;
	ecs.getComponent<ecs::CLayoutFrameChain>(chain).fixed = true;
	auto it = std::find(frames.begin(), frames.end(), before);
	if (it == frames.end()) {
		frames.insert(frames.begin(), frame);
		frames.push_back(before);
		return;
	}
	frames.insert(it, frame);
}

entt::entity breakFrameChainAfter(MEcs& ecs, entt::entity frame) {
	const auto chain = chainForFrame(ecs, frame);
	if (chain == entt::null) {
		return entt::null;
	}
	auto& src = ecs.getComponent<ecs::CLayoutFrameChain>(chain);
	auto it = std::find(src.frames.begin(), src.frames.end(), frame);
	if (it == src.frames.end() || it + 1 == src.frames.end()) {
		return entt::null;
	}
	std::vector<entt::entity> tail(it + 1, src.frames.end());
	src.frames.erase(it + 1, src.frames.end());

	std::unordered_set<entt::entity> tailSet(tail.begin(), tail.end());
	std::unordered_map<entt::entity, entt::entity> firstFrame;
	const auto& headFrames = src.frames;
	for (auto f : headFrames) {
		for (auto ink : collectTextFrameInk(ecs, f)) {
			if (!ecs.hasComponent<CLayoutBake>(ink)) {
				continue;
			}
			const auto block = ecs.getComponent<CLayoutBake>(ink).storyBlock;
			if (block != entt::null && firstFrame.find(block) == firstFrame.end()) {
				firstFrame.emplace(block, f);
			}
		}
	}
	for (auto f : tail) {
		for (auto ink : collectTextFrameInk(ecs, f)) {
			if (!ecs.hasComponent<CLayoutBake>(ink)) {
				continue;
			}
			const auto block = ecs.getComponent<CLayoutBake>(ink).storyBlock;
			if (block != entt::null && firstFrame.find(block) == firstFrame.end()) {
				firstFrame.emplace(block, f);
			}
		}
	}

	entt::entity newStory = entt::null;
	if (src.story != entt::null && ecs.registry().valid(src.story) &&
		ecs.hasComponent<ecs::CStoryFlow>(src.story)) {
		auto& orig = ecs.getComponent<ecs::CStoryFlow>(src.story);
		std::vector<entt::entity> headBlocks;
		std::vector<entt::entity> tailBlocks;
		headBlocks.reserve(orig.blocks.size());
		for (auto block : orig.blocks) {
			auto found = firstFrame.find(block);
			if (found != firstFrame.end() && tailSet.count(found->second) != 0) {
				tailBlocks.push_back(block);
			} else {
				headBlocks.push_back(block);
			}
		}
		orig.blocks = std::move(headBlocks);
		ecs::CStoryFlow next;
		next.name = orig.name;
		next.blocks = std::move(tailBlocks);
		newStory = ecs.createEntity("frame-story");
		ecs.addComponent(newStory, std::move(next));
		const auto tailPage = tail.empty() ? entt::null : pageOf(ecs, tail.front());
		if (tailPage != entt::null) {
			ecs.addComponent(newStory, ecs::CRelationship{tailPage});
		} else if (ecs.hasComponent<ecs::CRelationship>(src.story)) {
			ecs.addComponent(newStory, ecs.getComponent<ecs::CRelationship>(src.story));
		}
		for (auto book : ecs.view<ecs::CStoryBook>()) {
			auto& flows = ecs.getComponent<ecs::CStoryBook>(book).flows;
			auto bit = std::find(flows.begin(), flows.end(), src.story);
			if (bit != flows.end()) {
				flows.insert(bit + 1, newStory);
			}
		}
	}

	ecs::CLayoutFrameChain nextChain;
	nextChain.story = newStory != entt::null ? newStory : src.story;
	nextChain.frames = std::move(tail);
	nextChain.master = src.master;
	nextChain.fixed = true;
	nextChain.overset = false;
	const auto created = ecs.createEntity("frame-chain");
	ecs.addComponent(created, std::move(nextChain));
	src.fixed = true;
	return created;
}

entt::entity placeThreadedFrameOnPage(MEcs& ecs, entt::entity from, entt::entity page,
									  entt::entity documentLayer) {
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return entt::null;
	}
	const auto& sheet = ecs.getComponent<ecs::CPage>(page);
	const float x = sheet.marginLeft;
	const float y = sheet.marginTop;
	const float w = std::max(0.001f, sheet.width - sheet.marginLeft - sheet.marginRight);
	const float h = std::max(0.001f, sheet.height - sheet.marginTop - sheet.marginBottom);
	float fontSize = 11.f;
	if (from != entt::null && ecs.hasComponent<ecs::CText>(from)) {
		fontSize = ecs.getComponent<ecs::CText>(from).fontSize;
	}
	const auto frame = createTextFrame(ecs, page, x, y, w, h, fontSize, documentLayer);
	if (frame == entt::null) {
		return entt::null;
	}
	if (from != entt::null) {
		linkFramesOnChain(ecs, from, frame);
	} else {
		ensureFrameOnChain(ecs, frame);
	}
	return frame;
}

entt::entity autoflowThreadedFrames(MEcs& ecs, entt::entity from, bool addPages,
									const ComposeOptions& opts, entt::entity documentLayer) {
	if (from == entt::null) {
		return entt::null;
	}
	entt::entity last = from;
	for (int guard = 0; guard < 500; ++guard) {
		composeDocument(ecs, opts);
		if (!frameChainOverset(ecs, last)) {
			return last;
		}
		auto pages = documentPagesSorted(ecs);
		const auto lastPage = pageOf(ecs, last);
		int lastIdx = -1;
		for (int i = 0; i < static_cast<int>(pages.size()); ++i) {
			if (pages[static_cast<size_t>(i)] == lastPage) {
				lastIdx = i;
				break;
			}
		}
		entt::entity nextPage = entt::null;
		if (lastIdx >= 0 && lastIdx + 1 < static_cast<int>(pages.size())) {
			nextPage = pages[static_cast<size_t>(lastIdx + 1)];
		} else if (addPages && lastPage != entt::null && ecs.hasComponent<ecs::CPage>(lastPage)) {
			ecs::CPage shell = ecs.getComponent<ecs::CPage>(lastPage);
			entt::entity master = entt::null;
			if (ecs.hasComponent<ecs::CLayoutAppliedMaster>(lastPage)) {
				master = ecs.getComponent<ecs::CLayoutAppliedMaster>(lastPage).master;
			}
			nextPage = insertBlankDocumentPage(ecs, lastIdx + 1, shell, master);
		}
		if (nextPage == entt::null) {
			return last;
		}
		const auto frame = placeThreadedFrameOnPage(ecs, last, nextPage, documentLayer);
		if (frame == entt::null) {
			return last;
		}
		last = frame;
	}
	composeDocument(ecs, opts);
	return last;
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

void clearMasterOverridesOnPage(MEcs& ecs, entt::entity page) {
	std::vector<entt::entity> doomed;
	for (auto e : ecs.view<CLayoutMasterSource, ecs::CRelationship>()) {
		if (!ecs.getComponent<CLayoutMasterSource>(e).overridden) {
			continue;
		}
		if (ecs.getComponent<ecs::CRelationship>(e).parent == page) {
			doomed.push_back(e);
		}
	}
	for (auto e : doomed) {
		if (ecs.registry().valid(e)) {
			ecs.destroyEntity(e);
		}
	}
}

bool overrideMasterStamp(MEcs& ecs, entt::entity stamp) {
	if (!ecs.registry().valid(stamp) || !ecs.hasComponent<CLayoutMasterSource>(stamp)) {
		return false;
	}
	auto& src = ecs.getComponent<CLayoutMasterSource>(stamp);
	if (src.overridden) {
		return true;
	}
	// Drop regenerable tags; keep geometry as authored. Next instantiateMasters
	// skips this source on the page.
	if (ecs.hasComponent<CLayoutBake>(stamp)) {
		ecs.removeComponent<CLayoutBake>(stamp);
	}
	if (ecs.hasComponent<CLayoutMasterItem>(stamp)) {
		ecs.removeComponent<CLayoutMasterItem>(stamp);
	}
	src.overridden = true;
	return true;
}

bool isRegenerableMasterStamp(MEcs& ecs, entt::entity e) {
	return ecs.hasComponent<CLayoutBake>(e) && ecs.hasComponent<CLayoutMasterItem>(e);
}

void applyMasterToPageRange(MEcs& ecs, entt::entity master, int fromIdx, int toIdx) {
	// null master = explicit [None]: no master chrome on the range.
	if (master != entt::null && !ecs.hasComponent<ecs::CLayoutMaster>(master)) {
		return;
	}
	if (fromIdx > toIdx) {
		std::swap(fromIdx, toIdx);
	}
	auto pages = documentPagesSorted(ecs);
	for (int i = fromIdx; i <= toIdx; ++i) {
		if (i < 0 || i >= static_cast<int>(pages.size())) {
			continue;
		}
		const auto page = pages[static_cast<size_t>(i)];
		// Re-applying a master restores stamps (InDesign: drag master onto page).
		clearMasterOverridesOnPage(ecs, page);
		if (ecs.hasComponent<ecs::CLayoutAppliedMaster>(page)) {
			ecs.getComponent<ecs::CLayoutAppliedMaster>(page).master = master;
		} else {
			ecs.addComponent(page, ecs::CLayoutAppliedMaster{master});
		}
	}
	TextMeasure measure;
	instantiateMasters(ecs, &measure);
}

entt::entity insertStoryTable(MEcs& ecs, int rows, int cols, int headerRows,
							  entt::entity afterBlock, entt::entity page) {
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

void readFacingMargins(const ecs::CPage& page, bool verso, float& top, float& outside,
					   float& bottom, float& inside) {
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

void documentFacing(MEcs& ecs, bool& enabled, int& binding) {
	enabled = false;
	binding = 0;
	for (auto e : ecs.view<ecs::CLayoutFacing>()) {
		const auto& f = ecs.getComponent<ecs::CLayoutFacing>(e);
		enabled = f.enabled;
		binding = f.binding;
		return;
	}
}

int documentFacingStartSide(MEcs& ecs) {
	for (auto e : ecs.view<ecs::CLayoutFacing>()) {
		const int side = ecs.getComponent<ecs::CLayoutFacing>(e).startSide;
		return (side == 2) ? 2 : 1;
	}
	return 1;
}

namespace {

bool pageKeepWithNext(MEcs& ecs, entt::entity e) {
	return e != entt::null && ecs.registry().valid(e) && ecs.hasComponent<ecs::CPage>(e) &&
		   ecs.getComponent<ecs::CPage>(e).keepWithNext;
}

} // namespace

std::vector<std::vector<entt::entity>> documentSpreads(MEcs& ecs) {
	std::vector<std::vector<entt::entity>> runs;
	auto pages = documentPagesSorted(ecs);
	const int n = static_cast<int>(pages.size());
	if (n <= 0) {
		return runs;
	}

	bool facingOn = false;
	int binding = 0;
	documentFacing(ecs, facingOn, binding);
	(void)binding;
	if (!facingOn) {
		for (auto e : pages) {
			runs.push_back({e});
		}
		return runs;
	}

	bool allPages = false;
	for (auto e : ecs.view<ecs::CLayoutFacing>()) {
		allPages = ecs.getComponent<ecs::CLayoutFacing>(e).allPagesSpread;
		break;
	}
	if (allPages) {
		runs.push_back(pages);
		return runs;
	}

	const int startSide = documentFacingStartSide(ecs);
	int i = 0;
	while (i < n) {
		int end = i;
		while (end + 1 < n && pageKeepWithNext(ecs, pages[static_cast<size_t>(end)])) {
			++end;
		}
		if (end > i) {
			runs.emplace_back(pages.begin() + i, pages.begin() + end + 1);
			i = end + 1;
			continue;
		}
		if (startSide != 2 && i == 0) {
			runs.push_back({pages[0]});
			i = 1;
			continue;
		}
		std::vector<entt::entity> run;
		run.push_back(pages[static_cast<size_t>(i)]);
		// Do not steal a page that starts a keepWithNext lock with the following leaf.
		if (i + 1 < n && !pageKeepWithNext(ecs, pages[static_cast<size_t>(i + 1)])) {
			run.push_back(pages[static_cast<size_t>(i + 1)]);
			i += 2;
		} else {
			++i;
		}
		runs.push_back(std::move(run));
	}
	return runs;
}

std::vector<entt::entity> spreadPages(MEcs& ecs, entt::entity page) {
	std::vector<entt::entity> out;
	if (page == entt::null || !ecs.registry().valid(page) || !ecs.hasComponent<ecs::CPage>(page)) {
		return out;
	}
	bool facingOn = false;
	int binding = 0;
	documentFacing(ecs, facingOn, binding);
	(void)binding;
	if (!facingOn) {
		out.push_back(page);
		return out;
	}
	for (const auto& run : documentSpreads(ecs)) {
		for (auto e : run) {
			if (e == page) {
				return run;
			}
		}
	}
	out.push_back(page);
	return out;
}

bool pageIsVersoLeaf(MEcs& ecs, entt::entity page) {
	if (page == entt::null || !ecs.registry().valid(page) || !ecs.hasComponent<ecs::CPage>(page)) {
		return false;
	}
	bool facingOn = false;
	int binding = 0;
	documentFacing(ecs, facingOn, binding);
	if (!facingOn) {
		return (documentPageFolio(ecs.getComponent<ecs::CPage>(page)) % 2) == 0;
	}
	const auto spread = spreadPages(ecs, page);
	if (spread.empty()) {
		return (documentPageFolio(ecs.getComponent<ecs::CPage>(page)) % 2) == 0;
	}
	const int startSide = documentFacingStartSide(ecs);
	if (spread.size() == 1) {
		// Singleton: recto-start → right leaf (recto); verso-start → left (verso).
		return startSide == 2;
	}
	int leaf = -1;
	for (int i = 0; i < static_cast<int>(spread.size()); ++i) {
		if (spread[static_cast<size_t>(i)] == page) {
			leaf = i;
			break;
		}
	}
	if (leaf < 0) {
		return (documentPageFolio(ecs.getComponent<ecs::CPage>(page)) % 2) == 0;
	}
	// Left binding: left leaf = verso. Right binding mirrors.
	if (binding == 1) {
		return leaf == static_cast<int>(spread.size()) - 1;
	}
	return leaf == 0;
}

void applySpreadBoardLayout(MEcs& ecs) {
	auto& s = rigkit::project::detail::board(ecs);
	if (!s.ecs) {
		s.ecs = &ecs;
	}
	float y = 0.f;
	const auto runs = documentSpreads(ecs);
	for (const auto& run : runs) {
		float rowH = 0.f;
		float x = 0.f;
		for (auto e : run) {
			if (!ecs.registry().valid(e) || !ecs.hasComponent<ecs::CPage>(e) ||
				!ecs.hasComponent<ecs::CTransform>(e)) {
				continue;
			}
			const auto& page = ecs.getComponent<ecs::CPage>(e);
			auto& xf = ecs.getComponent<ecs::CTransform>(e);
			if (!ecs.hasComponent<ecs::CLayer>(e)) {
				ecs.addComponent<ecs::CLayer>(e, ecs::CLayer{});
			}
			ecs.getComponent<ecs::CLayer>(e).visible = true;
			rowH = std::max(rowH, page.height);
			xf.position.x = x;
			xf.position.y = y;
			x += page.width;
		}
		y += rowH + rigkit::project::detail::kPageGap;
	}
	s.stackY = y;
}

namespace {

void spreadBoardLayoutHook(rigkit::project::detail::Runtime& s) {
	if (s.ecs) {
		applySpreadBoardLayout(*s.ecs);
	}
}

} // namespace

struct SpreadBoardLayoutRegistrar {
	SpreadBoardLayoutRegistrar() {
		rigkit::project::detail::spreadBoardLayoutFn() = &spreadBoardLayoutHook;
	}
};
static SpreadBoardLayoutRegistrar g_spreadBoardLayoutRegistrar;

entt::entity spreadNeighbour(MEcs& ecs, entt::entity page, int delta) {
	if (delta == 0) {
		return page;
	}
	const auto spread = spreadPages(ecs, page);
	for (int i = 0; i < static_cast<int>(spread.size()); ++i) {
		if (spread[static_cast<size_t>(i)] != page) {
			continue;
		}
		const int j = i + delta;
		if (j < 0 || j >= static_cast<int>(spread.size())) {
			return entt::null;
		}
		return spread[static_cast<size_t>(j)];
	}
	return entt::null;
}

float spreadPageOffsetX(MEcs& ecs, const std::vector<entt::entity>& spread, entt::entity page) {
	float x = 0.f;
	for (auto e : spread) {
		if (e == page) {
			return x;
		}
		if (e != entt::null && ecs.registry().valid(e) && ecs.hasComponent<ecs::CPage>(e)) {
			x += ecs.getComponent<ecs::CPage>(e).width;
		}
	}
	return 0.f;
}

bool itemFootprintCrossesPage(MEcs& ecs, entt::entity item, entt::entity parent,
							  entt::entity target, const std::vector<entt::entity>& spread) {
	if (parent == target || item == entt::null || !ecs.hasComponent<ecs::CPage>(target)) {
		return false;
	}
	float ix = 0.f, iy = 0.f, iw = 0.f, ih = 0.f;
	if (!itemFootprint(ecs, item, ix, iy, iw, ih)) {
		return false;
	}
	const auto& sheet = ecs.getComponent<ecs::CPage>(target);
	const float shift =
		spreadPageOffsetX(ecs, spread, target) - spreadPageOffsetX(ecs, spread, parent);
	const float tx0 = ix - shift;
	const float ty0 = iy;
	const float a0 = -sheet.bleedLeft;
	const float a1 = sheet.width + sheet.bleedRight;
	const float b0 = -sheet.bleedTop;
	const float b1 = sheet.height + sheet.bleedBottom;
	return tx0 < a1 && tx0 + iw > a0 && ty0 < b1 && ty0 + ih > b0;
}

std::vector<SpreadPaintItem> spreadPaintsForPage(MEcs& ecs, entt::entity page, bool frontFirst) {
	std::vector<SpreadPaintItem> paints;
	if (page == entt::null || !ecs.registry().valid(page) || !ecs.hasComponent<ecs::CPage>(page)) {
		return paints;
	}
	for (auto e : pageLayerStack(ecs, page, frontFirst)) {
		paints.push_back({e, page, 0.f});
	}
	const auto spread = spreadPages(ecs, page);
	if (spread.size() < 2) {
		return paints;
	}
	for (auto neighbour : spread) {
		if (neighbour == page || neighbour == entt::null) {
			continue;
		}
		const float shift =
			spreadPageOffsetX(ecs, spread, page) - spreadPageOffsetX(ecs, spread, neighbour);
		for (auto e : pageLayerStack(ecs, neighbour, frontFirst)) {
			if (!itemFootprintCrossesPage(ecs, e, neighbour, page, spread)) {
				continue;
			}
			paints.push_back({e, neighbour, shift});
		}
	}
	std::sort(paints.begin(), paints.end(),
			  [&](const SpreadPaintItem& a, const SpreadPaintItem& b) {
				  const int la = documentLayerOrderOf(ecs, a.entity);
				  const int lb = documentLayerOrderOf(ecs, b.entity);
				  if (la != lb) {
					  return frontFirst ? (la > lb) : (la < lb);
				  }
				  const int oa = layerOrder(ecs, a.entity);
				  const int ob = layerOrder(ecs, b.entity);
				  if (oa != ob) {
					  return frontFirst ? (oa > ob) : (oa < ob);
				  }
				  return entt::to_integral(a.entity) < entt::to_integral(b.entity);
			  });
	return paints;
}

std::string pageUnitOf(MEcs& ecs, entt::entity e) {
	entt::entity cur = e;
	for (int i = 0; i < 8 && cur != entt::null && ecs.registry().valid(cur); ++i) {
		if (ecs.hasComponent<ecs::CPage>(cur)) {
			const auto& unit = ecs.getComponent<ecs::CPage>(cur).unit;
			if (!unit.empty()) {
				return unit;
			}
			break;
		}
		if (!ecs.hasComponent<ecs::CRelationship>(cur)) {
			break;
		}
		const auto parent = ecs.getComponent<ecs::CRelationship>(cur).parent;
		if (parent == cur) {
			break;
		}
		cur = parent;
	}
	if (const ecs::CProject* project = project::documentProject(ecs.registry())) {
		if (!project->defaultUnit.empty()) {
			return project->defaultUnit;
		}
	}
	return "in";
}

namespace {

bool acceptsObjectStyle(MEcs& ecs, entt::entity e) {
	return ecs.hasComponent<ecs::CRectangle>(e) || ecs.hasComponent<ecs::CEllipse>(e) ||
		   ecs.hasComponent<ecs::CLine>(e) || ecs.hasComponent<ecs::CPath>(e);
}

float pointsToPage(const std::string& unit, float pt) {
	if (unit == "mm") {
		return pt * (25.4f / 72.f);
	}
	if (unit == "in") {
		return pt / 72.f;
	}
	return pt;
}

float clamp01(float v) {
	return std::clamp(v, 0.f, 1.f);
}

bool colorStillUsed(MEcs& ecs, entt::entity color, entt::entity self) {
	if (color == entt::null) {
		return true;
	}
	for (auto e : ecs.view<ecs::CPaintFill>()) {
		if (ecs.getComponent<ecs::CPaintFill>(e).paint == color) {
			return true;
		}
	}
	for (auto e : ecs.view<ecs::CPaintStroke>()) {
		if (ecs.getComponent<ecs::CPaintStroke>(e).paint == color) {
			return true;
		}
	}
	for (auto e : ecs.view<ecs::CLayoutAppliedObjectStyle>()) {
		if (e == self) {
			continue;
		}
		const auto& applied = ecs.getComponent<ecs::CLayoutAppliedObjectStyle>(e);
		if (applied.fillPaint == color || applied.strokePaint == color) {
			return true;
		}
	}
	return false;
}

void releasePaint(MEcs& ecs, entt::entity object, entt::entity& owned, bool fill) {
	if (fill) {
		if (ecs.hasComponent<ecs::CPaintFill>(object)) {
			ecs.removeComponent<ecs::CPaintFill>(object);
		}
	} else if (ecs.hasComponent<ecs::CPaintStroke>(object)) {
		ecs.removeComponent<ecs::CPaintStroke>(object);
	}
	if (owned != entt::null && ecs.registry().valid(owned) && !colorStillUsed(ecs, owned, object)) {
		ecs.destroyEntity(owned);
	}
	owned = entt::null;
}

entt::entity ensurePaint(MEcs& ecs, entt::entity& slot, const char* name, float r, float g, float b,
						 bool overprintFill, bool overprintStroke) {
	if (slot == entt::null || !ecs.registry().valid(slot) || !ecs.hasComponent<ecs::CColor>(slot)) {
		slot = ecs.createEntity(name);
		ecs.addComponent(slot, ecs::CColor{});
	}
	auto& color = ecs.getComponent<ecs::CColor>(slot);
	color.model = static_cast<int>(ecs::ColorModel::RGB);
	color.rgba = {clamp01(r), clamp01(g), clamp01(b), 1.f};
	color.cmyk = {0.f, 0.f, 0.f, 0.f};
	color.ink.clear();
	color.overprintFill = overprintFill;
	color.overprintStroke = overprintStroke;
	return slot;
}

ecs::CDrawStyle::StrokeCap capOf(int v) {
	if (v == 1) {
		return ecs::CDrawStyle::StrokeCap::Square;
	}
	if (v == 2) {
		return ecs::CDrawStyle::StrokeCap::Round;
	}
	return ecs::CDrawStyle::StrokeCap::Butt;
}

ecs::CDrawStyle::StrokeJoin joinOf(int v) {
	if (v == 1) {
		return ecs::CDrawStyle::StrokeJoin::Bevel;
	}
	if (v == 2) {
		return ecs::CDrawStyle::StrokeJoin::Round;
	}
	return ecs::CDrawStyle::StrokeJoin::Miter;
}

void bakeOneObjectStyle(MEcs& ecs, entt::entity object) {
	if (!ecs.registry().valid(object) ||
		!ecs.hasComponent<ecs::CLayoutAppliedObjectStyle>(object)) {
		return;
	}
	auto& applied = ecs.getComponent<ecs::CLayoutAppliedObjectStyle>(object);
	if (applied.style == entt::null || !ecs.registry().valid(applied.style) ||
		!ecs.hasComponent<ecs::CLayoutObjectStyle>(applied.style)) {
		return;
	}
	const auto& style = ecs.getComponent<ecs::CLayoutObjectStyle>(applied.style);
	const float k = pointsToPage(pageUnitOf(ecs, object), 1.f);

	ecs::CDrawStyle draw;
	if (ecs.hasComponent<ecs::CDrawStyle>(object)) {
		draw = ecs.getComponent<ecs::CDrawStyle>(object);
	}
	draw.hasFill = style.fillOn;
	draw.fillR = clamp01(style.fillR);
	draw.fillG = clamp01(style.fillG);
	draw.fillB = clamp01(style.fillB);
	draw.fillA = 1.f;
	draw.hasStroke = style.strokeOn;
	draw.strokeR = clamp01(style.strokeR);
	draw.strokeG = clamp01(style.strokeG);
	draw.strokeB = clamp01(style.strokeB);
	draw.strokeA = 1.f;
	draw.strokeWidth = std::max(0.f, style.strokePt) * k;
	draw.strokeCap = capOf(style.strokeCap);
	draw.strokeJoin = joinOf(style.strokeJoin);
	draw.dashOffset = style.dashOffsetPt * k;
	draw.dashPattern.clear();
	if (style.dashPt > 0.f) {
		draw.dashPattern.push_back(style.dashPt * k);
		const float gap = style.gapPt > 0.f ? style.gapPt : style.dashPt;
		draw.dashPattern.push_back(gap * k);
	}
	if (ecs.hasComponent<ecs::CDrawStyle>(object)) {
		ecs.getComponent<ecs::CDrawStyle>(object) = draw;
	} else {
		ecs.addComponent(object, draw);
	}

	if (style.fillOn && style.fillOverprint) {
		const auto paint = ensurePaint(ecs, applied.fillPaint, "object-fill", style.fillR,
									   style.fillG, style.fillB, true, false);
		ecs::CPaintFill fill;
		fill.paint = paint;
		if (ecs.hasComponent<ecs::CPaintFill>(object)) {
			ecs.getComponent<ecs::CPaintFill>(object) = fill;
		} else {
			ecs.addComponent(object, fill);
		}
	} else {
		releasePaint(ecs, object, applied.fillPaint, true);
	}

	if (style.strokeOn && style.strokeOverprint) {
		const auto paint = ensurePaint(ecs, applied.strokePaint, "object-stroke", style.strokeR,
									   style.strokeG, style.strokeB, false, true);
		ecs::CPaintStroke stroke;
		stroke.paint = paint;
		stroke.width = draw.strokeWidth;
		if (ecs.hasComponent<ecs::CPaintStroke>(object)) {
			ecs.getComponent<ecs::CPaintStroke>(object) = stroke;
		} else {
			ecs.addComponent(object, stroke);
		}
	} else {
		releasePaint(ecs, object, applied.strokePaint, false);
	}
}

} // namespace

void bakeObjectStyles(MEcs& ecs) {
	std::vector<entt::entity> objects;
	for (auto e : ecs.view<ecs::CLayoutAppliedObjectStyle>()) {
		objects.push_back(e);
	}
	for (auto e : objects) {
		bakeOneObjectStyle(ecs, e);
	}
}

bool assignObjectStyle(MEcs& ecs, entt::entity object, entt::entity style) {
	if (!acceptsObjectStyle(ecs, object) || style == entt::null || !ecs.registry().valid(style) ||
		!ecs.hasComponent<ecs::CLayoutObjectStyle>(style)) {
		return false;
	}
	ecs::CLayoutAppliedObjectStyle applied;
	if (ecs.hasComponent<ecs::CLayoutAppliedObjectStyle>(object)) {
		applied = ecs.getComponent<ecs::CLayoutAppliedObjectStyle>(object);
	}
	applied.style = style;
	if (ecs.hasComponent<ecs::CLayoutAppliedObjectStyle>(object)) {
		ecs.getComponent<ecs::CLayoutAppliedObjectStyle>(object) = applied;
	} else {
		ecs.addComponent(object, applied);
	}
	bakeOneObjectStyle(ecs, object);
	return true;
}

void clearObjectStyle(MEcs& ecs, entt::entity object) {
	if (!ecs.registry().valid(object) ||
		!ecs.hasComponent<ecs::CLayoutAppliedObjectStyle>(object)) {
		return;
	}
	ecs.removeComponent<ecs::CLayoutAppliedObjectStyle>(object);
}

bool pathLocalBounds(const ecs::CPath& path, float& x, float& y, float& w, float& h) {
	float minx = 0.f;
	float miny = 0.f;
	float maxx = 0.f;
	float maxy = 0.f;
	bool any = false;
	auto consider = [&](float px, float py) {
		if (!any) {
			minx = maxx = px;
			miny = maxy = py;
			any = true;
			return;
		}
		minx = std::min(minx, px);
		miny = std::min(miny, py);
		maxx = std::max(maxx, px);
		maxy = std::max(maxy, py);
	};
	for (const auto& cmd : path.commands) {
		using Cmd = ecs::CPath::Cmd;
		if (cmd.type == Cmd::Close) {
			continue;
		}
		consider(cmd.p.x, cmd.p.y);
		if (cmd.type == Cmd::CubicTo || cmd.type == Cmd::QuadTo) {
			consider(cmd.c1.x, cmd.c1.y);
		}
		if (cmd.type == Cmd::CubicTo) {
			consider(cmd.c2.x, cmd.c2.y);
		}
	}
	if (!any) {
		return false;
	}
	x = minx;
	y = miny;
	w = maxx - minx;
	h = maxy - miny;
	return w > 0.f && h > 0.f;
}

bool isImageFrame(MEcs& ecs, entt::entity e) {
	if (e == entt::null || !ecs.registry().valid(e) || !ecs.hasComponent<ecs::CAssetRef>(e)) {
		return false;
	}
	const bool hasGeom =
		ecs.hasComponent<ecs::CRectangle>(e) ||
		(ecs.hasComponent<ecs::CPath>(e) && !ecs.getComponent<ecs::CPath>(e).empty());
	if (!hasGeom) {
		return false;
	}
	const auto& ref = ecs.getComponent<ecs::CAssetRef>(e);
	return ref.kind == ecs::CAssetRef::Kind::Image && !ref.path.empty();
}

bool ensureImageFramePath(MEcs& ecs, entt::entity e) {
	if (e == entt::null || !ecs.registry().valid(e)) {
		return false;
	}
	if (ecs.hasComponent<ecs::CPath>(e) && !ecs.getComponent<ecs::CPath>(e).empty()) {
		return true;
	}
	if (!ecs.hasComponent<ecs::CRectangle>(e)) {
		return false;
	}
	const auto& rect = ecs.getComponent<ecs::CRectangle>(e);
	ecs::CPath path;
	using Cmd = ecs::CPath::Cmd;
	ecs::CPath::Command m;
	m.type = Cmd::MoveTo;
	m.p = {rect.x, rect.y};
	path.commands.push_back(m);
	ecs::CPath::Command a;
	a.type = Cmd::LineTo;
	a.p = {rect.x + rect.width, rect.y};
	path.commands.push_back(a);
	ecs::CPath::Command b;
	b.type = Cmd::LineTo;
	b.p = {rect.x + rect.width, rect.y + rect.height};
	path.commands.push_back(b);
	ecs::CPath::Command c;
	c.type = Cmd::LineTo;
	c.p = {rect.x, rect.y + rect.height};
	path.commands.push_back(c);
	ecs::CPath::Command close;
	close.type = Cmd::Close;
	path.commands.push_back(close);
	if (ecs.hasComponent<ecs::CPath>(e)) {
		ecs.getComponent<ecs::CPath>(e) = path;
	} else {
		ecs.addComponent(e, path);
	}
	ecs.removeComponent<ecs::CRectangle>(e);
	return true;
}

void setImageFit(MEcs& ecs, entt::entity e, ecs::CImageFit::Fit fit) {
	if (!isImageFrame(ecs, e)) {
		return;
	}
	ecs::CImageFit f;
	if (ecs.hasComponent<ecs::CImageFit>(e)) {
		f = ecs.getComponent<ecs::CImageFit>(e);
	}
	f.fit = fit;
	if (ecs.hasComponent<ecs::CImageFit>(e)) {
		ecs.getComponent<ecs::CImageFit>(e) = f;
	} else {
		ecs.addComponent(e, f);
	}
}

void centerImageContent(MEcs& ecs, entt::entity e) {
	if (!isImageFrame(ecs, e)) {
		return;
	}
	ecs::CImageFit f;
	if (ecs.hasComponent<ecs::CImageFit>(e)) {
		f = ecs.getComponent<ecs::CImageFit>(e);
	}
	f.positionX = 0.5f;
	f.positionY = 0.5f;
	f.offsetX = 0.f;
	f.offsetY = 0.f;
	if (ecs.hasComponent<ecs::CImageFit>(e)) {
		ecs.getComponent<ecs::CImageFit>(e) = f;
	} else {
		ecs.addComponent(e, f);
	}
}

void fitFrameToImageContent(MEcs& ecs, entt::entity e, float imagePxW, float imagePxH,
							float pxPerLocal) {
	if (!isImageFrame(ecs, e) || imagePxW <= 0.f || imagePxH <= 0.f) {
		return;
	}
	ecs::CImageFit f;
	if (ecs.hasComponent<ecs::CImageFit>(e)) {
		f = ecs.getComponent<ecs::CImageFit>(e);
	}
	f.fit = ecs::CImageFit::Fit::None;
	f.positionX = 0.5f;
	f.positionY = 0.5f;
	f.offsetX = 0.f;
	f.offsetY = 0.f;
	f.scale = 1.f;
	float boxW = 0.f;
	float boxH = 0.f;
	if (ecs.hasComponent<ecs::CRectangle>(e)) {
		const auto& rect = ecs.getComponent<ecs::CRectangle>(e);
		boxW = rect.width;
		boxH = rect.height;
	} else if (ecs.hasComponent<ecs::CPath>(e)) {
		float bx = 0.f;
		float by = 0.f;
		if (!pathLocalBounds(ecs.getComponent<ecs::CPath>(e), bx, by, boxW, boxH)) {
			return;
		}
	} else {
		return;
	}
	const auto place = ecs::resolveImageContent(boxW, boxH, imagePxW, imagePxH, f, pxPerLocal);
	const float newW = std::max(0.01f, place.width);
	const float newH = std::max(0.01f, place.height);
	if (ecs.hasComponent<ecs::CRectangle>(e)) {
		auto& rect = ecs.getComponent<ecs::CRectangle>(e);
		rect.width = newW;
		rect.height = newH;
	} else if (ecs.hasComponent<ecs::CPath>(e) && boxW > 1e-6f && boxH > 1e-6f) {
		auto& path = ecs.getComponent<ecs::CPath>(e);
		float bx = 0.f;
		float by = 0.f;
		float bw = 0.f;
		float bh = 0.f;
		pathLocalBounds(path, bx, by, bw, bh);
		const float sx = newW / bw;
		const float sy = newH / bh;
		auto scalePt = [&](glm::vec2& p) {
			p.x = bx + (p.x - bx) * sx;
			p.y = by + (p.y - by) * sy;
		};
		for (auto& cmd : path.commands) {
			using Cmd = ecs::CPath::Cmd;
			if (cmd.type == Cmd::Close) {
				continue;
			}
			scalePt(cmd.p);
			if (cmd.type == Cmd::CubicTo || cmd.type == Cmd::QuadTo) {
				scalePt(cmd.c1);
			}
			if (cmd.type == Cmd::CubicTo) {
				scalePt(cmd.c2);
			}
		}
	}
	if (ecs.hasComponent<ecs::CImageFit>(e)) {
		ecs.getComponent<ecs::CImageFit>(e) = f;
	} else {
		ecs.addComponent(e, f);
	}
}

void fillFrameToBleed(MEcs& ecs, entt::entity frame, entt::entity page) {
	if (frame == entt::null || !ecs.registry().valid(frame) || page == entt::null ||
		!ecs.registry().valid(page) || !ecs.hasComponent<ecs::CPage>(page)) {
		return;
	}
	const bool hasRect = ecs.hasComponent<ecs::CRectangle>(frame);
	const bool hasPath = ecs.hasComponent<ecs::CPath>(frame);
	if (!hasRect && !hasPath) {
		return;
	}
	const auto& sheet = ecs.getComponent<ecs::CPage>(page);
	const float w = sheet.width + sheet.bleedLeft + sheet.bleedRight;
	const float h = sheet.height + sheet.bleedTop + sheet.bleedBottom;
	const float ox = -sheet.bleedLeft;
	const float oy = -sheet.bleedTop;
	if (hasRect) {
		auto& rect = ecs.getComponent<ecs::CRectangle>(frame);
		rect.width = w;
		rect.height = h;
		// Same split as createTextFrame: the transform owns the origin, the rectangle starts at 0.
		rect.x = 0.f;
		rect.y = 0.f;
		if (ecs.hasComponent<ecs::CTransform>(frame)) {
			auto& xf = ecs.getComponent<ecs::CTransform>(frame);
			xf.position.x = ox;
			xf.position.y = oy;
			xf.euler.z = 0.f;
		} else {
			rect.x = ox;
			rect.y = oy;
		}
		return;
	}
	ecs::CPath path;
	using Cmd = ecs::CPath::Cmd;
	ecs::CPath::Command m;
	m.type = Cmd::MoveTo;
	m.p = {0.f, 0.f};
	path.commands.push_back(m);
	ecs::CPath::Command a;
	a.type = Cmd::LineTo;
	a.p = {w, 0.f};
	path.commands.push_back(a);
	ecs::CPath::Command b;
	b.type = Cmd::LineTo;
	b.p = {w, h};
	path.commands.push_back(b);
	ecs::CPath::Command c;
	c.type = Cmd::LineTo;
	c.p = {0.f, h};
	path.commands.push_back(c);
	ecs::CPath::Command close;
	close.type = Cmd::Close;
	path.commands.push_back(close);
	ecs.getComponent<ecs::CPath>(frame) = path;
	if (ecs.hasComponent<ecs::CTransform>(frame)) {
		auto& xf = ecs.getComponent<ecs::CTransform>(frame);
		xf.position.x = ox;
		xf.position.y = oy;
		xf.euler.z = 0.f;
	}
}

std::vector<entt::entity> documentPagesSorted(MEcs& ecs) {
	std::vector<entt::entity> pages;
	for (auto e : ecs.view<ecs::CPage>()) {
		if (!ecs.hasComponent<ecs::CLayoutMaster>(e)) {
			pages.push_back(e);
		}
	}
	std::sort(pages.begin(), pages.end(), [&](entt::entity a, entt::entity b) {
		return ecs.getComponent<ecs::CPage>(a).index < ecs.getComponent<ecs::CPage>(b).index;
	});
	return pages;
}

int documentPageFolio(const ecs::CPage& page) {
	try {
		const int n = std::stoi(page.name);
		if (n > 0) {
			return n;
		}
	} catch (...) {
	}
	return page.index + 1;
}

namespace {

bool isBakeOrStamp(MEcs& ecs, entt::entity e) {
	return ecs.hasComponent<CLayoutBake>(e) || ecs.hasComponent<CLayoutMasterItem>(e);
}

void bumpIndicesFrom(MEcs& ecs, int fromIndex, int delta) {
	if (delta == 0) {
		return;
	}
	auto pages = documentPagesSorted(ecs);
	std::vector<std::pair<entt::entity, bool>> prior;
	prior.reserve(pages.size());
	for (auto e : pages) {
		prior.emplace_back(e, pageIsVersoLeaf(ecs, e));
	}
	if (delta > 0) {
		for (int i = static_cast<int>(pages.size()) - 1; i >= fromIndex; --i) {
			if (i < 0) {
				continue;
			}
			auto& page = ecs.getComponent<ecs::CPage>(pages[static_cast<size_t>(i)]);
			const int oldFolio = documentPageFolio(page);
			page.index += delta;
			if (page.name == std::to_string(oldFolio)) {
				page.name = std::to_string(oldFolio + delta);
			}
		}
	} else {
		for (int i = fromIndex; i < static_cast<int>(pages.size()); ++i) {
			auto& page = ecs.getComponent<ecs::CPage>(pages[static_cast<size_t>(i)]);
			const int oldFolio = documentPageFolio(page);
			page.index += delta;
			if (page.name == std::to_string(oldFolio)) {
				page.name = std::to_string(oldFolio + delta);
			}
		}
	}
	for (const auto& [e, oldVerso] : prior) {
		if (!ecs.registry().valid(e) || !ecs.hasComponent<ecs::CPage>(e)) {
			continue;
		}
		if (pageIsVersoLeaf(ecs, e) != oldVerso) {
			auto& page = ecs.getComponent<ecs::CPage>(e);
			std::swap(page.marginLeft, page.marginRight);
		}
	}
}

template <typename T> void copyComp(MEcs& ecs, entt::entity src, entt::entity dst) {
	if (ecs.hasComponent<T>(src)) {
		ecs.addComponent(dst, ecs.getComponent<T>(src));
	}
}

void clonePageItems(MEcs& ecs, entt::entity srcPage, entt::entity dstPage) {
	std::vector<entt::entity> kids;
	for (auto e : ecs.view<ecs::CRelationship>()) {
		if (ecs.getComponent<ecs::CRelationship>(e).parent != srcPage) {
			continue;
		}
		if (isBakeOrStamp(ecs, e)) {
			continue;
		}
		kids.push_back(e);
	}
	for (auto src : kids) {
		auto dst = ecs.createEntity(ecs.entityName(src));
		ecs.addComponent(dst, ecs::CRelationship{dstPage});
		copyComp<ecs::CTransform>(ecs, src, dst);
		copyComp<ecs::CRectangle>(ecs, src, dst);
		copyComp<ecs::CEllipse>(ecs, src, dst);
		copyComp<ecs::CLine>(ecs, src, dst);
		copyComp<ecs::CPath>(ecs, src, dst);
		copyComp<ecs::CDrawStyle>(ecs, src, dst);
		copyComp<ecs::CText>(ecs, src, dst);
		copyComp<ecs::CTextFrame>(ecs, src, dst);
		copyComp<ecs::CGuide>(ecs, src, dst);
		copyComp<ecs::CAssetRef>(ecs, src, dst);
		copyComp<ecs::CImageFit>(ecs, src, dst);
		copyComp<ecs::CLayerRef>(ecs, src, dst);
		copyComp<ecs::CLayer>(ecs, src, dst);
	}
}

} // namespace

entt::entity duplicatePageItem(MEcs& ecs, entt::entity src) {
	if (src == entt::null || !ecs.registry().valid(src) || isBakeOrStamp(ecs, src)) {
		return entt::null;
	}
	if (!ecs.hasComponent<ecs::CRelationship>(src)) {
		return entt::null;
	}
	const auto parent = ecs.getComponent<ecs::CRelationship>(src).parent;
	if (parent == entt::null || !ecs.registry().valid(parent) ||
		!ecs.hasComponent<ecs::CPage>(parent)) {
		return entt::null;
	}
	auto dst = ecs.createEntity(ecs.entityName(src));
	ecs.addComponent(dst, ecs::CRelationship{parent});
	copyComp<ecs::CTransform>(ecs, src, dst);
	copyComp<ecs::CRectangle>(ecs, src, dst);
	copyComp<ecs::CEllipse>(ecs, src, dst);
	copyComp<ecs::CLine>(ecs, src, dst);
	copyComp<ecs::CPath>(ecs, src, dst);
	copyComp<ecs::CDrawStyle>(ecs, src, dst);
	copyComp<ecs::CText>(ecs, src, dst);
	copyComp<ecs::CTextFrame>(ecs, src, dst);
	copyComp<ecs::CGuide>(ecs, src, dst);
	copyComp<ecs::CAssetRef>(ecs, src, dst);
	copyComp<ecs::CImageFit>(ecs, src, dst);
	copyComp<ecs::CLayerRef>(ecs, src, dst);
	copyComp<ecs::CLayer>(ecs, src, dst);
	entt::entity layer = entt::null;
	if (ecs.hasComponent<ecs::CLayerRef>(dst)) {
		layer = ecs.getComponent<ecs::CLayerRef>(dst).layer;
	}
	bringPageItemToFront(ecs, dst, parent, layer);
	return dst;
}

entt::entity duplicateDocumentLayer(MEcs& ecs, entt::entity src) {
	if (!isDocumentLayer(ecs, src)) {
		return entt::null;
	}
	const auto& srcLayer = ecs.getComponent<ecs::CDocumentLayer>(src);
	std::string name = srcLayer.name + " copy";
	int suffix = 2;
	while (findDocumentLayerByName(ecs, name) != entt::null) {
		name = srcLayer.name + " copy " + std::to_string(suffix++);
	}
	for (auto e : ecs.view<ecs::CDocumentLayer>()) {
		auto& layer = ecs.getComponent<ecs::CDocumentLayer>(e);
		if (layer.order > srcLayer.order) {
			++layer.order;
		}
	}
	auto dst = ecs.createEntity(name);
	ecs::CDocumentLayer copy = srcLayer;
	copy.name = name;
	copy.order = srcLayer.order + 1;
	ecs.addComponent(dst, copy);
	if (ecs.hasComponent<ecs::CTags>(src)) {
		ecs.addComponent(dst, ecs.getComponent<ecs::CTags>(src));
	}

	std::vector<entt::entity> items;
	for (auto item : ecs.view<ecs::CLayerRef>()) {
		if (ecs.getComponent<ecs::CLayerRef>(item).layer != src) {
			continue;
		}
		if (isBakeOrStamp(ecs, item) || !ecs.hasComponent<ecs::CRelationship>(item)) {
			continue;
		}
		items.push_back(item);
	}
	for (auto item : items) {
		const auto parent = ecs.getComponent<ecs::CRelationship>(item).parent;
		if (parent == entt::null || !ecs.registry().valid(parent)) {
			continue;
		}
		auto clone = ecs.createEntity(ecs.entityName(item));
		ecs.addComponent(clone, ecs::CRelationship{parent});
		copyComp<ecs::CTransform>(ecs, item, clone);
		copyComp<ecs::CRectangle>(ecs, item, clone);
		copyComp<ecs::CEllipse>(ecs, item, clone);
		copyComp<ecs::CLine>(ecs, item, clone);
		copyComp<ecs::CPath>(ecs, item, clone);
		copyComp<ecs::CDrawStyle>(ecs, item, clone);
		copyComp<ecs::CText>(ecs, item, clone);
		copyComp<ecs::CTextFrame>(ecs, item, clone);
		copyComp<ecs::CGuide>(ecs, item, clone);
		copyComp<ecs::CAssetRef>(ecs, item, clone);
		copyComp<ecs::CImageFit>(ecs, item, clone);
		copyComp<ecs::CLayer>(ecs, item, clone);
		copyComp<ecs::CLayoutTextWrap>(ecs, item, clone);
		copyComp<ecs::CTags>(ecs, item, clone);
		assignDocumentLayer(ecs, clone, dst);
	}
	return dst;
}

entt::entity insertBlankDocumentPage(MEcs& ecs, int atIndex, const ecs::CPage& shell,
									 entt::entity appliedMaster) {
	auto pages = documentPagesSorted(ecs);
	atIndex = std::clamp(atIndex, 0, static_cast<int>(pages.size()));
	bumpIndicesFrom(ecs, atIndex, 1);

	ecs::CPage box = shell;
	box.index = atIndex;
	const int folio = atIndex + 1;
	box.name = std::to_string(folio);

	auto e = ecs.createEntity("page-" + std::to_string(box.index));
	ecs.addComponent(e, box);
	ecs.addComponent(e, ecs::CTransform{});
	if (appliedMaster != entt::null) {
		ecs.addComponent(e, ecs::CLayoutAppliedMaster{appliedMaster});
	}
	return e;
}

void destroyDocumentPage(MEcs& ecs, entt::entity page) {
	if (page == entt::null || !ecs.registry().valid(page) || !ecs.hasComponent<ecs::CPage>(page) ||
		ecs.hasComponent<ecs::CLayoutMaster>(page)) {
		return;
	}
	std::vector<entt::entity> kids;
	for (auto e : ecs.view<ecs::CRelationship>()) {
		if (ecs.getComponent<ecs::CRelationship>(e).parent == page) {
			kids.push_back(e);
		}
	}
	for (auto e : kids) {
		if (ecs.registry().valid(e)) {
			ecs.destroyEntity(e);
		}
	}
	ecs.destroyEntity(page);
}

entt::entity parkAuthoredPageItems(MEcs& ecs, entt::entity page) {
	if (page == entt::null || !ecs.registry().valid(page)) {
		return entt::null;
	}
	std::vector<entt::entity> kids;
	for (auto e : ecs.view<ecs::CRelationship>()) {
		if (ecs.getComponent<ecs::CRelationship>(e).parent != page) {
			continue;
		}
		if (ecs.hasComponent<CLayoutBake>(e) || ecs.hasComponent<CLayoutMasterItem>(e)) {
			continue;
		}
		kids.push_back(e);
	}
	if (kids.empty()) {
		return entt::null;
	}
	auto hold = ecs.createEntity("page-item-park");
	ecs.registry().emplace<ecs::CTransient>(hold);
	for (auto e : kids) {
		ecs.getComponent<ecs::CRelationship>(e).parent = hold;
	}
	return hold;
}

void restoreParkedPageItems(MEcs& ecs, entt::entity hold, entt::entity page) {
	if (hold == entt::null || page == entt::null || !ecs.registry().valid(hold) ||
		!ecs.registry().valid(page)) {
		return;
	}
	std::vector<entt::entity> kids;
	for (auto e : ecs.view<ecs::CRelationship>()) {
		if (ecs.getComponent<ecs::CRelationship>(e).parent == hold) {
			kids.push_back(e);
		}
	}
	for (auto e : kids) {
		ecs.getComponent<ecs::CRelationship>(e).parent = page;
	}
	ecs.destroyEntity(hold);
}

int deleteDocumentPages(MEcs& ecs, const std::vector<int>& indices) {
	auto pages = documentPagesSorted(ecs);
	std::vector<int> ordered = indices;
	std::sort(ordered.begin(), ordered.end());
	ordered.erase(std::unique(ordered.begin(), ordered.end()), ordered.end());
	int removed = 0;
	for (int i = static_cast<int>(ordered.size()) - 1; i >= 0; --i) {
		const int idx = ordered[static_cast<size_t>(i)];
		if (idx < 0 || idx >= static_cast<int>(pages.size())) {
			continue;
		}
		destroyDocumentPage(ecs, pages[static_cast<size_t>(idx)]);
		++removed;
	}
	pages = documentPagesSorted(ecs);
	std::vector<std::pair<entt::entity, bool>> prior;
	prior.reserve(pages.size());
	for (auto e : pages) {
		prior.emplace_back(e, pageIsVersoLeaf(ecs, e));
	}
	for (int i = 0; i < static_cast<int>(pages.size()); ++i) {
		auto& page = ecs.getComponent<ecs::CPage>(pages[static_cast<size_t>(i)]);
		const int oldFolio = documentPageFolio(page);
		page.index = i;
		if (page.name == std::to_string(oldFolio)) {
			page.name = std::to_string(i + 1);
		}
	}
	for (const auto& [e, oldVerso] : prior) {
		if (pageIsVersoLeaf(ecs, e) != oldVerso) {
			auto& page = ecs.getComponent<ecs::CPage>(e);
			std::swap(page.marginLeft, page.marginRight);
		}
	}
	return removed;
}

entt::entity duplicateDocumentPage(MEcs& ecs, int srcIndex, int destIndex) {
	auto pages = documentPagesSorted(ecs);
	if (srcIndex < 0 || srcIndex >= static_cast<int>(pages.size())) {
		return entt::null;
	}
	const auto src = pages[static_cast<size_t>(srcIndex)];
	ecs::CPage shell = ecs.getComponent<ecs::CPage>(src);
	entt::entity master = entt::null;
	if (ecs.hasComponent<ecs::CLayoutAppliedMaster>(src)) {
		master = ecs.getComponent<ecs::CLayoutAppliedMaster>(src).master;
	}
	const auto dst = insertBlankDocumentPage(ecs, destIndex, shell, master);
	if (dst == entt::null) {
		return entt::null;
	}
	if (ecs.hasComponent<ecs::CLayoutSection>(src)) {
		ecs.addComponent(dst, ecs.getComponent<ecs::CLayoutSection>(src));
	}
	clonePageItems(ecs, src, dst);
	return dst;
}

void moveDocumentPage(MEcs& ecs, int fromIndex, int toIndex) {
	auto pages = documentPagesSorted(ecs);
	const int n = static_cast<int>(pages.size());
	if (n <= 1 || fromIndex < 0 || fromIndex >= n) {
		return;
	}
	toIndex = std::clamp(toIndex, 0, n - 1);
	if (fromIndex == toIndex) {
		return;
	}
	auto moving = pages[static_cast<size_t>(fromIndex)];
	std::vector<std::pair<entt::entity, bool>> prior;
	prior.reserve(pages.size());
	for (auto e : pages) {
		prior.emplace_back(e, pageIsVersoLeaf(ecs, e));
	}
	pages.erase(pages.begin() + fromIndex);
	pages.insert(pages.begin() + toIndex, moving);
	for (int i = 0; i < static_cast<int>(pages.size()); ++i) {
		auto& page = ecs.getComponent<ecs::CPage>(pages[static_cast<size_t>(i)]);
		const int oldFolio = documentPageFolio(page);
		page.index = i;
		if (page.name == std::to_string(oldFolio)) {
			page.name = std::to_string(i + 1);
		}
	}
	for (const auto& [e, oldVerso] : prior) {
		if (pageIsVersoLeaf(ecs, e) != oldVerso) {
			auto& page = ecs.getComponent<ecs::CPage>(e);
			std::swap(page.marginLeft, page.marginRight);
		}
	}
}

} // namespace layout
} // namespace rigkit
