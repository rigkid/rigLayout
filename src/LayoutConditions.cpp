#include "LayoutConditions.h"

#include "CGuide.h"
#include "CLayout.h"
#include "CPage.h"
#include "CRectangle.h"
#include "CRelationship.h"
#include "CText.h"
#include "CTransform.h"
#include "LayoutCompose.h"
#include "LayoutGrid.h"
#include "LayoutLayers.h"
#include "LayoutOps.h"
#include "ecs/MEcs.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace rigkit {
namespace layout {
namespace {

enum Kind : int {
	kLeftToLeft = 0,
	kRightToRight = 1,
	kTopToTop = 2,
	kBottomToBottom = 3,
	kCenterX = 4,
	kCenterY = 5,
	kFitWidth = 6,
	kFitHeight = 7,
	kFitBox = 8,
	kFitGridCell = 9,
	kShrinkToTextHeight = 10,
	kFloatTop = 11,
	kFloatLeft = 12,
	kBelowRef = 13,
	kRightOfRef = 14,
	kSnapTopToBaseline = 15,
};

enum Target : int {
	kMargin = 0,
	kTrim = 1,
	kBleed = 2,
	kGridCell = 3,
	kSibling = 4,
};

bool overlaps1D(float a0, float a1, float b0, float b1) {
	return a0 < b1 - 1e-4f && b0 < a1 - 1e-4f;
}

bool applyFrameBounds(MEcs& ecs, entt::entity e, float x, float y, float w, float h) {
	if (!ecs.hasComponent<ecs::CRectangle>(e)) {
		return false;
	}
	w = std::max(1e-4f, w);
	h = std::max(1e-4f, h);
	float ox = 0.f;
	float oy = 0.f;
	float ow = 0.f;
	float oh = 0.f;
	framePageBounds(ecs, e, ox, oy, ow, oh);
	auto& rect = ecs.getComponent<ecs::CRectangle>(e);
	rect.width = w;
	rect.height = h;
	if (ecs.hasComponent<ecs::CTransform>(e)) {
		rect.x = 0.f;
		rect.y = 0.f;
		auto& xf = ecs.getComponent<ecs::CTransform>(e);
		xf.position.x = x;
		xf.position.y = y;
	} else {
		rect.x = x;
		rect.y = y;
	}
	const float dx = x - ox;
	const float dy = y - oy;
	if (std::fabs(dx) > 1e-5f || std::fabs(dy) > 1e-5f) {
		translateTextFrameInk(ecs, collectTextFrameInk(ecs, e), dx, dy);
	}
	return true;
}

LayoutRect targetRect(MEcs& ecs, entt::entity item, const ecs::SLayoutCondition& rule,
					  const PageGridMetrics& metrics) {
	switch (rule.target) {
	case kTrim:
		return metrics.trim;
	case kBleed:
		return metrics.bleed;
	case kGridCell:
		return cellRect(metrics, rule.col, rule.row, std::max(1, rule.colSpan),
						std::max(1, rule.rowSpan));
	case kSibling: {
		float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
		if (rule.ref != entt::null && rule.ref != item &&
			framePageBounds(ecs, rule.ref, x, y, w, h)) {
			return {x, y, w, h};
		}
		return metrics.margin;
	}
	case kMargin:
	default:
		return metrics.margin;
	}
}

float textContentHeight(MEcs& ecs, entt::entity e) {
	const auto ink = collectTextFrameInk(ecs, e);
	if (!ink.empty()) {
		float minY = 0.f;
		float maxY = 0.f;
		bool any = false;
		for (auto bake : ink) {
			float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
			if (!framePageBounds(ecs, bake, x, y, w, h)) {
				continue;
			}
			if (!any) {
				minY = y;
				maxY = y + h;
				any = true;
			} else {
				minY = std::min(minY, y);
				maxY = std::max(maxY, y + h);
			}
		}
		if (any) {
			float pad = 0.f;
			if (ecs.hasComponent<ecs::CTextFrame>(e)) {
				const auto& tf = ecs.getComponent<ecs::CTextFrame>(e);
				pad = tf.insetTop + tf.insetBottom;
			}
			return std::max(1.f, maxY - minY + pad);
		}
	}
	if (ecs.hasComponent<ecs::CText>(e)) {
		const auto& text = ecs.getComponent<ecs::CText>(e);
		float pad = 0.f;
		if (ecs.hasComponent<ecs::CTextFrame>(e)) {
			const auto& tf = ecs.getComponent<ecs::CTextFrame>(e);
			pad = tf.insetTop + tf.insetBottom;
		}
		std::string unit = "pt";
		const auto page = pageOf(ecs, e);
		if (page != entt::null && ecs.hasComponent<ecs::CPage>(page)) {
			unit = ecs.getComponent<ecs::CPage>(page).unit;
		}
		// CText.fontSize is points; convert so inch/mm pages shrink correctly.
		const float sizePage = ptToPageUnit(text.fontSize, unit);
		return std::max(ptToPageUnit(1.f, unit), sizePage + pad);
	}
	return 0.f;
}

bool isShrinkRule(int kind) {
	return kind == kShrinkToTextHeight;
}

bool shouldApplyRule(const ecs::SLayoutCondition& rule, const SolveOptions& opts) {
	if (opts.shrinkOnly) {
		return isShrinkRule(rule.kind);
	}
	if (opts.skipShrink && isShrinkRule(rule.kind)) {
		return false;
	}
	return true;
}

float applyOneRule(MEcs& ecs, entt::entity e, float& x, float& y, float& w, float& h,
				   const ecs::CLayoutConditions& cond, const ecs::SLayoutCondition& rule,
				   const PageGridMetrics& metrics,
				   const std::vector<LayoutRect>& placed) {
	const LayoutRect target = targetRect(ecs, e, rule, metrics);
	const float beforeX = x;
	const float beforeY = y;
	const float beforeW = w;
	const float beforeH = h;

	switch (rule.kind) {
	case kLeftToLeft:
		x = target.x + rule.offset;
		break;
	case kRightToRight:
		x = target.right() - w + rule.offset;
		break;
	case kTopToTop:
		y = target.y + rule.offset;
		break;
	case kBottomToBottom:
		y = target.bottom() - h + rule.offset;
		break;
	case kCenterX:
		x = target.centerX() - w * 0.5f + rule.offset;
		break;
	case kCenterY:
		y = target.centerY() - h * 0.5f + rule.offset;
		break;
	case kFitWidth:
		x = target.x + rule.offset;
		w = std::max(rule.minValue, target.w - rule.offset);
		break;
	case kFitHeight:
		y = target.y + rule.offset;
		h = std::max(rule.minValue, target.h - rule.offset);
		break;
	case kFitBox:
	case kFitGridCell: {
		const LayoutRect box =
			(rule.kind == kFitGridCell)
				? cellRect(metrics, rule.col, rule.row, std::max(1, rule.colSpan),
						   std::max(1, rule.rowSpan))
				: target;
		x = box.x + rule.offset;
		y = box.y + rule.offset;
		w = std::max(rule.minValue, box.w - 2.f * rule.offset);
		h = std::max(rule.minValue, box.h - 2.f * rule.offset);
		break;
	}
	case kShrinkToTextHeight: {
		const float contentH = textContentHeight(ecs, e);
		if (contentH > 0.f) {
			h = std::max(rule.minValue, contentH + rule.offset);
		}
		break;
	}
	case kFloatTop: {
		float top = target.y + rule.offset;
		for (const auto& p : placed) {
			if (!overlaps1D(x, x + w, p.x - cond.padLeft, p.x + p.w + cond.padRight)) {
				continue;
			}
			top = std::max(top, p.bottom() + cond.padBottom + rule.offset);
		}
		y = top;
		break;
	}
	case kFloatLeft: {
		float left = target.x + rule.offset;
		for (const auto& p : placed) {
			if (!overlaps1D(y, y + h, p.y - cond.padTop, p.y + p.h + cond.padBottom)) {
				continue;
			}
			left = std::max(left, p.right() + cond.padRight + rule.offset);
		}
		x = left;
		break;
	}
	case kBelowRef: {
		float rx = 0.f, ry = 0.f, rw = 0.f, rh = 0.f;
		if (rule.ref != entt::null && framePageBounds(ecs, rule.ref, rx, ry, rw, rh)) {
			y = ry + rh + cond.padTop + rule.offset;
		}
		break;
	}
	case kRightOfRef: {
		float rx = 0.f, ry = 0.f, rw = 0.f, rh = 0.f;
		if (rule.ref != entt::null && framePageBounds(ecs, rule.ref, rx, ry, rw, rh)) {
			x = rx + rw + cond.padLeft + rule.offset;
		}
		break;
	}
	case kSnapTopToBaseline:
		y = snapToBaseline(metrics, y + rule.offset);
		break;
	default:
		break;
	}

	return std::max({std::fabs(x - beforeX), std::fabs(y - beforeY), std::fabs(w - beforeW),
					 std::fabs(h - beforeH)});
}

} // namespace

bool documentHasShrinkConditions(MEcs& ecs) {
	for (auto e : ecs.view<ecs::CLayoutConditions>()) {
		const auto& c = ecs.getComponent<ecs::CLayoutConditions>(e);
		if (!c.enabled) {
			continue;
		}
		for (const auto& r : c.rules) {
			if (isShrinkRule(r.kind)) {
				return true;
			}
		}
	}
	return false;
}

SolveReport solveLayoutConditions(MEcs& ecs, entt::entity page, const SolveOptions& opts) {
	SolveReport report;
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return report;
	}
	const auto metrics = computePageGrid(ecs, page);
	const auto stack = pageLayerStack(ecs, page, false); // back → front

	std::vector<entt::entity> candidates;
	candidates.reserve(stack.size());
	for (auto e : stack) {
		if (!ecs.hasComponent<ecs::CLayoutConditions>(e)) {
			continue;
		}
		const auto& c = ecs.getComponent<ecs::CLayoutConditions>(e);
		if (!c.enabled || c.rules.empty()) {
			continue;
		}
		if (layerLocked(ecs, e) || ecs.hasComponent<CLayoutBake>(e) ||
			ecs.hasComponent<CLayoutMasterItem>(e) || ecs.hasComponent<ecs::CGuide>(e)) {
			continue;
		}
		if (!ecs.hasComponent<ecs::CRectangle>(e)) {
			continue;
		}
		bool any = false;
		for (const auto& r : c.rules) {
			if (shouldApplyRule(r, opts)) {
				any = true;
				break;
			}
		}
		if (any) {
			candidates.push_back(e);
		}
	}
	if (candidates.empty()) {
		return report;
	}

	const int maxIter = std::max(1, opts.maxIterations);
	for (int iter = 0; iter < maxIter; ++iter) {
		float iterDelta = 0.f;
		std::vector<LayoutRect> placed;
		placed.reserve(candidates.size());
		for (auto e : candidates) {
			const auto& c = ecs.getComponent<ecs::CLayoutConditions>(e);
			float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
			if (!framePageBounds(ecs, e, x, y, w, h)) {
				continue;
			}
			float itemDelta = 0.f;
			int rules = 0;
			for (const auto& rule : c.rules) {
				if (!shouldApplyRule(rule, opts)) {
					continue;
				}
				itemDelta = std::max(itemDelta, applyOneRule(ecs, e, x, y, w, h, c, rule,
															 metrics, placed));
				++rules;
			}
			if (rules > 0) {
				applyFrameBounds(ecs, e, x, y, w, h);
				report.rulesApplied += rules;
				++report.itemsSolved;
			}
			placed.push_back({x, y, w, h});
			iterDelta = std::max(iterDelta, itemDelta);
		}
		report.iterations = iter + 1;
		report.maxDelta = iterDelta;
		if (iterDelta < opts.epsilon) {
			break;
		}
	}
	// itemsSolved counts per-iteration; normalize to unique candidates touched.
	report.itemsSolved = static_cast<int>(candidates.size());
	return report;
}

SolveReport solveDocumentConditions(MEcs& ecs, const SolveOptions& opts) {
	SolveReport total;
	for (auto page : documentPagesSorted(ecs)) {
		const auto part = solveLayoutConditions(ecs, page, opts);
		total.itemsSolved += part.itemsSolved;
		total.rulesApplied += part.rulesApplied;
		total.iterations = std::max(total.iterations, part.iterations);
		total.maxDelta = std::max(total.maxDelta, part.maxDelta);
	}
	return total;
}

} // namespace layout
} // namespace rigkit
