#include "LayoutWrapObstacles.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "ecs/MEcs.h"
#include "CEllipse.h"
#include "CLayout.h"
#include "CPage.h"
#include "CPath.h"
#include "CRectangle.h"
#include "CRelationship.h"
#include "CTransform.h"
#include "LayoutLayers.h"
#include "LayoutOps.h"
#include "PathFlatten.h"

namespace rigkit {
namespace layout {
namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();

void mergeIntervals(std::vector<WrapInterval>& v) {
	if (v.size() < 2) {
		return;
	}
	std::sort(v.begin(), v.end(),
			  [](const WrapInterval& a, const WrapInterval& b) { return a.x0 < b.x0; });
	std::vector<WrapInterval> out;
	out.push_back(v.front());
	for (size_t i = 1; i < v.size(); ++i) {
		if (v[i].x0 <= out.back().x1) {
			out.back().x1 = std::max(out.back().x1, v[i].x1);
		} else {
			out.push_back(v[i]);
		}
	}
	v = std::move(out);
}

/// Even-odd cross-section of a polygon at one height.
std::vector<WrapInterval> crossAt(const std::vector<glm::vec2>& poly, float y) {
	std::vector<float> xs;
	const size_t n = poly.size();
	for (size_t i = 0; i < n; ++i) {
		const glm::vec2 p = poly[i];
		const glm::vec2 q = poly[(i + 1) % n];
		if (p.y == q.y) {
			continue;
		}
		const float lo = std::min(p.y, q.y);
		const float hi = std::max(p.y, q.y);
		if (y < lo || y >= hi) {
			continue;
		}
		xs.push_back(p.x + (q.x - p.x) * (y - p.y) / (q.y - p.y));
	}
	std::sort(xs.begin(), xs.end());
	std::vector<WrapInterval> out;
	for (size_t i = 0; i + 1 < xs.size(); i += 2) {
		out.push_back({xs[i], xs[i + 1]});
	}
	return out;
}

std::vector<WrapInterval> intersect(const std::vector<WrapInterval>& a,
									const std::vector<WrapInterval>& b) {
	std::vector<WrapInterval> out;
	for (const auto& i : a) {
		for (const auto& j : b) {
			const float lo = std::max(i.x0, j.x0);
			const float hi = std::min(i.x1, j.x1);
			if (hi > lo) {
				out.push_back({lo, hi});
			}
		}
	}
	return out;
}

/// +1 when the spine lies to the right of @p page in its spread, -1 left, 0 none.
int spineDirection(MEcs& ecs, entt::entity page) {
	const auto spread = spreadPages(ecs, page);
	if (spread.size() < 2) {
		return 0;
	}
	float total = 0.f;
	for (auto p : spread) {
		if (p != entt::null && ecs.hasComponent<ecs::CPage>(p)) {
			total += ecs.getComponent<ecs::CPage>(p).width;
		}
	}
	const float off = spreadPageOffsetX(ecs, spread, page);
	const float w = ecs.getComponent<ecs::CPage>(page).width;
	return (off + w * 0.5f) < total * 0.5f ? 1 : -1;
}

WrapObstacles::Beside besideFor(int sides, int spine) {
	using B = WrapObstacles::Beside;
	switch (sides) {
	case ecs::CLayoutTextWrap::SideLeft:
		return B::Left;
	case ecs::CLayoutTextWrap::SideRight:
		return B::Right;
	case ecs::CLayoutTextWrap::SideLargest:
		return B::Largest;
	case ecs::CLayoutTextWrap::SideJump:
		return B::Jump;
	case ecs::CLayoutTextWrap::SideNextColumn:
		return B::NextColumn;
	case ecs::CLayoutTextWrap::SideTowardSpine:
		return spine > 0 ? B::Right : (spine < 0 ? B::Left : B::Both);
	case ecs::CLayoutTextWrap::SideAwayFromSpine:
		return spine > 0 ? B::Left : (spine < 0 ? B::Right : B::Both);
	default:
		return B::Both;
	}
}

/// Outlines of @p e in its parent page's local units. Same conventions as `framePageBounds`.
std::vector<std::vector<glm::vec2>> outlinesOf(MEcs& ecs, entt::entity e, int shape) {
	std::vector<std::vector<glm::vec2>> out;
	float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
	if (!framePageBounds(ecs, e, x, y, w, h)) {
		return out;
	}
	const bool contour = shape != ecs::CLayoutTextWrap::ShapeBox;
	if (contour && ecs.hasComponent<ecs::CEllipse>(e) && !ecs.hasComponent<ecs::CRectangle>(e)) {
		const float cx = x + w * 0.5f;
		const float cy = y + h * 0.5f;
		std::vector<glm::vec2> poly;
		constexpr int kSeg = 64;
		for (int i = 0; i < kSeg; ++i) {
			const float t = 6.2831853f * static_cast<float>(i) / static_cast<float>(kSeg);
			poly.push_back({cx + std::cos(t) * w * 0.5f, cy + std::sin(t) * h * 0.5f});
		}
		out.push_back(std::move(poly));
		return out;
	}
	if (contour && ecs.hasComponent<ecs::CPath>(e) && !ecs.hasComponent<ecs::CRectangle>(e)) {
		float ox = 0.f, oy = 0.f, ang = 0.f;
		if (ecs.hasComponent<ecs::CTransform>(e)) {
			const auto& xf = ecs.getComponent<ecs::CTransform>(e);
			ox = xf.position.x;
			oy = xf.position.y;
			ang = xf.euler.z;
		}
		const float ca = std::cos(ang);
		const float sa = std::sin(ang);
		for (auto& contourPts :
			 path::flattenPathContours(ecs.getComponent<ecs::CPath>(e), 0.05f)) {
			if (contourPts.size() < 3) {
				continue;
			}
			for (auto& p : contourPts) {
				p = {ox + p.x * ca - p.y * sa, oy + p.x * sa + p.y * ca};
			}
			out.push_back(std::move(contourPts));
		}
		if (!out.empty()) {
			return out;
		}
	}
	out.push_back({{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}});
	return out;
}

} // namespace

void WrapObstacles::add(Obstacle o) {
	if (o.outline.size() < 3) {
		return;
	}
	o.minY = o.maxY = o.outline.front().y;
	for (const auto& p : o.outline) {
		o.minY = std::min(o.minY, p.y);
		o.maxY = std::max(o.maxY, p.y);
	}
	m_items.push_back(std::move(o));
}

WrapObstacles WrapObstacles::forFrame(MEcs& ecs, entt::entity frame, const glm::mat4& toPage) {
	WrapObstacles result;
	if (frame == entt::null || !ecs.registry().valid(frame)) {
		return result;
	}
	if (ecs.hasComponent<ecs::CTextFrame>(frame) &&
		ecs.getComponent<ecs::CTextFrame>(frame).ignoreWrap) {
		return result;
	}
	const entt::entity page = pageOf(ecs, frame);
	if (page == entt::null) {
		return result;
	}
	// One cheap scan first: most pages carry no wrapping item.
	bool any = false;
	for (auto e : ecs.view<ecs::CLayoutTextWrap>()) {
		if (e != frame) {
			any = true;
			break;
		}
	}
	if (!any) {
		return result;
	}
	const float det = glm::determinant(toPage);
	if (std::fabs(det) < 1e-12f) {
		return result;
	}
	const glm::mat4 inv = glm::inverse(toPage);

	const auto paints = spreadPaintsForPage(ecs, page, false);
	int frameIndex = -1;
	for (size_t i = 0; i < paints.size(); ++i) {
		if (paints[i].entity == frame) {
			frameIndex = static_cast<int>(i);
			break;
		}
	}
	for (size_t i = 0; i < paints.size(); ++i) {
		const auto& paint = paints[i];
		const entt::entity e = paint.entity;
		if (e == frame || !ecs.hasComponent<ecs::CLayoutTextWrap>(e)) {
			continue;
		}
		const auto& wrap = ecs.getComponent<ecs::CLayoutTextWrap>(e);
		if (wrap.affects == ecs::CLayoutTextWrap::AffectsBelow &&
			static_cast<int>(i) < frameIndex) {
			continue; // painted beneath the frame: text above it is not pushed away
		}
		const auto layer = itemDocumentLayer(ecs, e);
		if (layer != entt::null) {
			const auto& docLayer = ecs.getComponent<ecs::CDocumentLayer>(layer);
			if (!docLayer.visible && docLayer.suppressWrapWhenHidden) {
				continue;
			}
		}
		const int spine = spineDirection(ecs, paint.parent);
		for (const auto& poly : outlinesOf(ecs, e, wrap.shape)) {
			Obstacle o;
			o.outline.reserve(poly.size());
			for (const auto& p : poly) {
				const glm::vec4 q = inv * glm::vec4(p.x - paint.shiftX, p.y, 0.f, 1.f);
				o.outline.push_back({q.x, q.y});
			}
			o.offTop = wrap.offsetTop;
			o.offRight = wrap.offsetRight;
			o.offBottom = wrap.offsetBottom;
			o.offLeft = wrap.offsetLeft;
			o.beside = besideFor(wrap.sides, spine);
			o.invert = wrap.invert;
			result.add(std::move(o));
		}
	}
	return result;
}

std::vector<WrapInterval> WrapObstacles::bandSpans(const std::vector<glm::vec2>& outline,
												   float a, float b) {
	std::vector<WrapInterval> out;
	const size_t n = outline.size();
	if (n < 3 || b < a) {
		return out;
	}
	std::vector<float> ys{a, b};
	for (const auto& p : outline) {
		if (p.y > a && p.y < b) {
			ys.push_back(p.y);
		}
	}
	std::sort(ys.begin(), ys.end());
	ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
	if (ys.size() == 1) {
		return crossAt(outline, ys.front());
	}
	struct Edge {
		float xm, x0, x1;
	};
	for (size_t s = 0; s + 1 < ys.size(); ++s) {
		const float y0 = ys[s];
		const float y1 = ys[s + 1];
		const float ym = (y0 + y1) * 0.5f;
		std::vector<Edge> edges;
		for (size_t i = 0; i < n; ++i) {
			const glm::vec2 p = outline[i];
			const glm::vec2 q = outline[(i + 1) % n];
			if (p.y == q.y) {
				continue;
			}
			if (ym < std::min(p.y, q.y) || ym >= std::max(p.y, q.y)) {
				continue;
			}
			const float k = (q.x - p.x) / (q.y - p.y);
			edges.push_back({p.x + k * (ym - p.y), p.x + k * (y0 - p.y), p.x + k * (y1 - p.y)});
		}
		std::sort(edges.begin(), edges.end(),
				  [](const Edge& l, const Edge& r) { return l.xm < r.xm; });
		for (size_t k = 0; k + 1 < edges.size(); k += 2) {
			out.push_back({std::min(edges[k].x0, edges[k].x1),
						   std::max(edges[k + 1].x0, edges[k + 1].x1)});
		}
	}
	mergeIntervals(out);
	return out;
}

std::vector<WrapInterval> WrapObstacles::freeSpans(float x0, float x1, float top, float bottom,
												   bool* columnEnds) const {
	std::vector<WrapInterval> blocked;
	bool largest = false;
	for (const auto& o : m_items) {
		if (!o.invert) {
			const float a = top - o.offBottom;
			const float b = bottom + o.offTop;
			if (b <= o.minY || a >= o.maxY) {
				continue;
			}
			const auto spans = bandSpans(o.outline, a, b);
			if (spans.empty()) {
				continue;
			}
			if (o.beside == Beside::Jump) {
				blocked.push_back({-kInf, kInf});
				continue;
			}
			if (o.beside == Beside::NextColumn) {
				if (columnEnds) {
					*columnEnds = true;
				}
				blocked.push_back({-kInf, kInf});
				continue;
			}
			for (const auto& s : spans) {
				switch (o.beside) {
				case Beside::Left:
					blocked.push_back({s.x0 - o.offLeft, kInf});
					break;
				case Beside::Right:
					blocked.push_back({-kInf, s.x1 + o.offRight});
					break;
				default:
					blocked.push_back({s.x0 - o.offLeft, s.x1 + o.offRight});
					break;
				}
			}
			largest = largest || o.beside == Beside::Largest;
			continue;
		}
		// Inverted: text sits inside the outline, so everything else is blocked.
		if (top < o.minY + o.offTop || bottom > o.maxY - o.offBottom) {
			blocked.push_back({-kInf, kInf});
			continue;
		}
		auto inside = crossAt(o.outline, top);
		inside = intersect(inside, crossAt(o.outline, (top + bottom) * 0.5f));
		inside = intersect(inside, crossAt(o.outline, bottom));
		for (auto& s : inside) {
			s.x0 += o.offLeft;
			s.x1 -= o.offRight;
		}
		float cursor = -kInf;
		std::sort(inside.begin(), inside.end(),
				  [](const WrapInterval& l, const WrapInterval& r) { return l.x0 < r.x0; });
		for (const auto& s : inside) {
			if (s.x1 <= s.x0) {
				continue;
			}
			if (s.x0 > cursor) {
				blocked.push_back({cursor, s.x0});
			}
			cursor = std::max(cursor, s.x1);
		}
		blocked.push_back({cursor, kInf});
	}
	mergeIntervals(blocked);
	std::vector<WrapInterval> free;
	float cursor = x0;
	for (const auto& b : blocked) {
		if (b.x1 <= cursor) {
			continue;
		}
		if (b.x0 > x1) {
			break;
		}
		if (b.x0 > cursor) {
			free.push_back({cursor, std::min(b.x0, x1)});
		}
		cursor = std::max(cursor, b.x1);
		if (cursor >= x1) {
			break;
		}
	}
	if (cursor < x1) {
		free.push_back({cursor, x1});
	}
	free.erase(std::remove_if(free.begin(), free.end(),
							  [](const WrapInterval& s) { return s.x1 - s.x0 < 1e-4f; }),
			   free.end());
	if (largest && free.size() > 1) {
		const auto widest =
			std::max_element(free.begin(), free.end(), [](const WrapInterval& l, const WrapInterval& r) {
				return (l.x1 - l.x0) < (r.x1 - r.x0);
			});
		const WrapInterval keep = *widest;
		free.assign(1, keep);
	}
	return free;
}

} // namespace layout
} // namespace rigkit
