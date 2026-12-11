#include "LayoutCompose.h"
#include "LayoutComposeInternal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>
#include <vector>

#include "ecs/MEcs.h"
#include "CAssetRef.h"
#include "CDrawStyle.h"
#include "CLayout.h"
#include "CLine.h"
#include "CProject.h"
#include "CRectangle.h"
#include "CRelationship.h"
#include "CStory.h"
#include "CText.h"
#include "CTransform.h"
#include "DocumentEnvelope.h"
#include "LayoutLayers.h"
#include "LayoutMeasure.h"

namespace rigkit {
namespace layout {
namespace {

std::string formatNumber(int n, int style) {
	if (n < 1) {
		n = 1;
	}
	if (style == 1 || style == 2) {
		static const char* kLower[] = {"i",	 "iv", "v",	 "ix", "x",	 "xl", "l",
									   "xc", "c",  "cd", "d",  "cm", "m"};
		static const char* kUpper[] = {"I",	 "IV", "V",	 "IX", "X",	 "XL", "L",
									   "XC", "C",  "CD", "D",  "CM", "M"};
		static const int kVal[] = {1, 4, 5, 9, 10, 40, 50, 90, 100, 400, 500, 900, 1000};
		std::string out;
		const char** glyphs = (style == 2) ? kUpper : kLower;
		for (int i = 12; i >= 0; --i) {
			while (n >= kVal[i]) {
				out += glyphs[i];
				n -= kVal[i];
			}
		}
		return out;
	}
	if (style == 3 || style == 4) {
		std::string out;
		int v = n;
		while (v > 0) {
			--v;
			const char c = static_cast<char>((style == 4 ? 'A' : 'a') + (v % 26));
			out.insert(out.begin(), c);
			v /= 26;
		}
		return out.empty() ? (style == 4 ? "A" : "a") : out;
	}
	return std::to_string(n);
}

entt::entity sectionForPage(MEcs& ecs, entt::entity page) {
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return entt::null;
	}
	const int idx = ecs.getComponent<ecs::CPage>(page).index;
	entt::entity best = entt::null;
	int bestIdx = -1;
	for (auto e : ecs.view<ecs::CPage, ecs::CLayoutSection>()) {
		if (detail::isMasterPage(ecs, e)) {
			continue;
		}
		const int i = ecs.getComponent<ecs::CPage>(e).index;
		if (i <= idx && i >= bestIdx) {
			bestIdx = i;
			best = e;
		}
	}
	return best;
}

int sectionPageNumber(MEcs& ecs, entt::entity page) {
	// An explicit numeric page name is the host's printed folio (a split
	// register page repeats its number); section index math covers the rest.
	try {
		const int n = std::stoi(ecs.getComponent<ecs::CPage>(page).name);
		if (n > 0) {
			return n;
		}
	} catch (...) {
	}
	const auto secPage = sectionForPage(ecs, page);
	const int printed = detail::folioNumber(ecs.getComponent<ecs::CPage>(page));
	if (secPage == entt::null || !ecs.hasComponent<ecs::CLayoutSection>(secPage)) {
		return printed;
	}
	const auto& sec = ecs.getComponent<ecs::CLayoutSection>(secPage);
	const int startIdx = ecs.getComponent<ecs::CPage>(secPage).index;
	const int pageIdx = ecs.getComponent<ecs::CPage>(page).index;
	return sec.startAt + (pageIdx - startIdx);
}

std::string formatSectionPage(MEcs& ecs, entt::entity page) {
	const int n = sectionPageNumber(ecs, page);
	const auto secPage = sectionForPage(ecs, page);
	if (secPage == entt::null || !ecs.hasComponent<ecs::CLayoutSection>(secPage)) {
		return std::to_string(n);
	}
	const auto& sec = ecs.getComponent<ecs::CLayoutSection>(secPage);
	return sec.prefix + formatNumber(n, sec.numberingStyle);
}

std::string sectionNameOf(MEcs& ecs, entt::entity page) {
	const auto secPage = sectionForPage(ecs, page);
	if (secPage == entt::null || !ecs.hasComponent<ecs::CLayoutSection>(secPage)) {
		return {};
	}
	return ecs.getComponent<ecs::CLayoutSection>(secPage).name;
}

std::string projectTitle(MEcs& ecs) {
	if (const ecs::CProject* p = project::documentProject(ecs.registry())) {
		if (!p->title.empty()) {
			return p->title;
		}
	}
	return {};
}

entt::entity findMasterSide(MEcs& ecs, int side) {
	for (auto e : ecs.view<ecs::CLayoutMaster, ecs::CPage>()) {
		if (ecs.getComponent<ecs::CLayoutMaster>(e).side == side) {
			return e;
		}
	}
	return entt::null;
}

entt::entity masterForPage(MEcs& ecs, entt::entity page) {
	if (page == entt::null || detail::isMasterPage(ecs, page)) {
		return entt::null;
	}
	if (ecs.hasComponent<ecs::CLayoutAppliedMaster>(page)) {
		const auto m = ecs.getComponent<ecs::CLayoutAppliedMaster>(page).master;
		if (m == entt::null) {
			// An authored applied_master with no master is an explicit opt-out:
			// the page stays chrome-free (section pads, true blanks).
			return entt::null;
		}
		if (ecs.registry().valid(m)) {
			return m;
		}
	}
	// Cover panel pages: match master side by panel label (Back/Spine/Front/...).
	if (ecs.hasComponent<ecs::CPage>(page)) {
		const auto& sheet = ecs.getComponent<ecs::CPage>(page);
		int coverSide = -1;
		if (sheet.name == "Back") {
			coverSide = 3;
		} else if (sheet.name == "Spine") {
			coverSide = 4;
		} else if (sheet.name == "Front") {
			coverSide = 5;
		} else if (sheet.name == "Flap") {
			coverSide = 6;
		} else if (sheet.name == "Bind") {
			coverSide = 7;
		}
		if (coverSide >= 0) {
			const auto coverMaster = findMasterSide(ecs, coverSide);
			if (coverMaster != entt::null) {
				return coverMaster;
			}
		}
	}
	const int printed = detail::folioNumber(ecs.getComponent<ecs::CPage>(page));
	const bool verso = (printed % 2) == 0;
	const auto left = findMasterSide(ecs, 0);
	const auto right = findMasterSide(ecs, 1);
	const auto single = findMasterSide(ecs, 2);
	if (verso) {
		return left != entt::null ? left : (single != entt::null ? single : right);
	}
	return right != entt::null ? right : (single != entt::null ? single : left);
}

std::string resolveTokens(std::string text, int page, int pages, const std::string& title,
						  const std::string& section = {}) {
	auto replace = [&](const char* token, const std::string& value) {
		for (;;) {
			const auto at = text.find(token);
			if (at == std::string::npos) {
				break;
			}
			text.replace(at, std::strlen(token), value);
		}
	};
	replace("{{page}}", std::to_string(page));
	replace("{{pageCount}}", std::to_string(pages));
	replace("{{title}}", title);
	replace("{{section}}", section);
	return text;
}

/// Honour CLayoutSection::startSide: when a section opens on the wrong
/// physical side (index 0 is a recto), slide the section right by one and
/// drop in a chrome-free pad page, the blank verso a printed book would
/// carry there. Idempotent - a satisfied section inserts nothing.
int enforceSectionStartSides(MEcs& ecs) {
	std::vector<entt::entity> pages;
	for (auto e : ecs.view<ecs::CPage>()) {
		if (!detail::isMasterPage(ecs, e)) {
			pages.push_back(e);
		}
	}
	std::sort(pages.begin(), pages.end(), [&](entt::entity a, entt::entity b) {
		return ecs.getComponent<ecs::CPage>(a).index < ecs.getComponent<ecs::CPage>(b).index;
	});
	int inserted = 0;
	for (size_t i = 0; i < pages.size(); ++i) {
		const auto page = pages[i];
		if (!ecs.hasComponent<ecs::CLayoutSection>(page)) {
			continue;
		}
		const auto& sec = ecs.getComponent<ecs::CLayoutSection>(page);
		if (sec.startSide == 0) {
			continue;
		}
		const int idx = ecs.getComponent<ecs::CPage>(page).index;
		const bool physRecto = (idx % 2) == 0;
		const bool wantRecto = sec.startSide == 1;
		if (physRecto == wantRecto) {
			continue;
		}
		for (size_t j = i; j < pages.size(); ++j) {
			ecs.getComponent<ecs::CPage>(pages[j]).index += 1;
		}
		ecs::CPage pad = ecs.getComponent<ecs::CPage>(page);
		pad.index = idx;
		pad.name.clear();
		std::swap(pad.marginLeft, pad.marginRight);
		auto e = ecs.createEntity("section-pad");
		ecs.addComponent(e, pad);
		ecs.addComponent(e, ecs::CTransform{});
		ecs.addComponent(e, ecs::CLayoutAppliedMaster{entt::null});
		++inserted;
	}
	return inserted;
}

/// Fallback face for chrome text whose paragraph style names no font: the
/// first regular (non bold / italic) font asset in the document. rigPdf
/// skips CText without a face, so chrome must always carry one.
entt::entity chromeFallbackFont(MEcs& ecs) {
	for (auto e : ecs.view<ecs::CAssetRef>()) {
		const auto& a = ecs.getComponent<ecs::CAssetRef>(e);
		if (a.kind != ecs::CAssetRef::Kind::Font || a.path.empty()) {
			continue;
		}
		const auto name = std::filesystem::path(a.path).filename().string();
		if (name.find("Bold") != std::string::npos || name.find("Italic") != std::string::npos) {
			continue;
		}
		return e;
	}
	return entt::null;
}

/// Document-authored page chrome: a master child carrying both a story flow
/// and a rectangle is a chrome text frame (folio, running header). Each
/// paragraph sets one line inside the frame - chrome does not wrap - with
/// alignment, size, leading, paint, and baseline-grid snap taken from the
/// paragraph style. Tokens resolve per page; the stamps are ordinary master
/// items, so eviction keeps them and every re-instantiation refreshes them.
int stampChromeFlow(MEcs& ecs, detail::ComposeContext& cx, TextMeasure* measure, entt::entity child,
					entt::entity page, const ecs::CPage& sheet, const std::string& folio,
					int printed, int pages, const std::string& title, const std::string& section,
					entt::entity fallbackFont) {
	const auto& rect = ecs.getComponent<ecs::CRectangle>(child);
	detail::Pose2 pose;
	if (ecs.hasComponent<ecs::CTransform>(child)) {
		const auto& xf = ecs.getComponent<ecs::CTransform>(child);
		pose.toPage = xf.localMatrix();
		pose.rot = xf.rotation;
	}
	float insetT = 0.f;
	float insetR = 0.f;
	float insetB = 0.f;
	float insetL = 0.f;
	if (ecs.hasComponent<ecs::CTextFrame>(child)) {
		const auto& tf = ecs.getComponent<ecs::CTextFrame>(child);
		insetT = tf.insetTop;
		insetR = tf.insetRight;
		insetB = tf.insetBottom;
		insetL = tf.insetLeft;
	}
	const float frameX = rect.x + insetL;
	const float frameW = std::max(rect.width - insetL - insetR, 0.001f);
	const float frameBottom = rect.y + rect.height - insetB;
	float cursorY = rect.y + insetT;

	const std::string unit = sheet.unit.empty() ? "in" : sheet.unit;
	auto* grid = detail::documentGrid(ecs);
	int made = 0;
	for (auto block : ecs.getComponent<ecs::CStoryFlow>(child).blocks) {
		if (block == entt::null || !ecs.registry().valid(block) ||
			!ecs.hasComponent<ecs::CStoryParagraph>(block)) {
			continue;
		}
		const auto& para = ecs.getComponent<ecs::CStoryParagraph>(block);
		auto vis = detail::resolveParagraphVisual(ecs, para.style, block);
		float size = vis.fontSize;
		float lead = vis.leading;
		float before = vis.spaceBefore;
		float after = vis.spaceAfter;
		detail::ptToPage(unit, size, lead, before, after);
		cursorY += before;
		if (vis.alignToBaselineGrid && grid != nullptr && grid->baselineEnabled &&
			grid->baselineIncrement > 1e-4f) {
			const float inc = detail::baselineIncrementPage(*grid, unit);
			const float start =
				sheet.marginTop + (unit == "in" ? grid->baselineStart / 72.f
												: (unit == "mm" ? grid->baselineStart * 25.4f / 72.f
																: grid->baselineStart));
			cursorY =
				cursorY <= start ? start : start + std::ceil((cursorY - start) / inc - 1e-4f) * inc;
		}
		if (cursorY > frameBottom + 1e-3f) {
			break; // frame is full - chrome does not overflow
		}
		std::string text;
		for (const auto& r : para.runs) {
			text += r.text;
		}
		// {{page}} takes the section-formatted folio; the plain resolver
		// handles {{pageCount}} / {{title}} / {{section}}.
		for (;;) {
			const auto at = text.find("{{page}}");
			if (at == std::string::npos) {
				break;
			}
			text.replace(at, 8, folio);
		}
		text = resolveTokens(std::move(text), printed, pages, title, section);
		if (text.empty()) {
			cursorY += lead + after;
			continue;
		}
		const float w =
			detail::measurePiece(ecs, cx, measure, vis, size, fallbackFont, entt::null, text);
		float x = frameX;
		if (vis.alignment == 1) {
			x += (frameW - w) * 0.5f;
		} else if (vis.alignment == 2) {
			x += frameW - w;
		}
		cx.bakeFrame = child;
		auto e = detail::placeText(ecs, cx, page, x, cursorY, text, vis, size, fallbackFont,
								   measure, entt::null, block, pose);
		cx.bakeFrame = entt::null;
		ecs.addComponent(e, CLayoutMasterItem{1});
		ecs.addComponent(e, CLayoutMasterSource{child, false});
		++made;
		cursorY += lead + after;
	}
	return made;
}

} // namespace

namespace detail {

bool isMasterPage(MEcs& ecs, entt::entity e) {
	return e != entt::null && ecs.hasComponent<ecs::CLayoutMaster>(e);
}

int folioNumber(const ecs::CPage& page) {
	try {
		const int n = std::stoi(page.name);
		if (n > 0) {
			return n;
		}
	} catch (...) {
	}
	return page.index + 1;
}

int documentPageCount(MEcs& ecs) {
	int n = 0;
	for (auto e : ecs.view<ecs::CPage>()) {
		if (!isMasterPage(ecs, e)) {
			++n;
		}
	}
	return n;
}

void assignAppliedMasters(MEcs& ecs) {
	for (auto page : ecs.view<ecs::CPage>()) {
		if (isMasterPage(ecs, page)) {
			continue;
		}
		const auto master = masterForPage(ecs, page);
		if (master == entt::null) {
			continue;
		}
		if (ecs.hasComponent<ecs::CLayoutAppliedMaster>(page)) {
			ecs.getComponent<ecs::CLayoutAppliedMaster>(page).master = master;
		} else {
			ecs.addComponent(page, ecs::CLayoutAppliedMaster{master});
		}
	}
}

} // namespace detail

int instantiateMasters(MEcs& ecs, TextMeasure* measure) {
	enforceSectionStartSides(ecs);
	detail::assignAppliedMasters(ecs);
	detail::ComposeContext cx;

	std::vector<entt::entity> doomed;
	for (auto e : ecs.view<CLayoutBake, CLayoutMasterItem>()) {
		doomed.push_back(e);
	}
	for (auto e : doomed) {
		if (ecs.registry().valid(e)) {
			ecs.destroyEntity(e);
		}
	}

	const int pages = detail::documentPageCount(ecs);
	const std::string title = projectTitle(ecs);
	const auto chromeFont = chromeFallbackFont(ecs);
	int stamped = 0;

	// Chrome stamping mutates the registry: snapshot pages and children
	// first so the entt views stay valid.
	std::vector<entt::entity> docPages;
	for (auto page : ecs.view<ecs::CPage>()) {
		if (!detail::isMasterPage(ecs, page)) {
			docPages.push_back(page);
		}
	}
	std::vector<entt::entity> masterKids;
	for (auto child : ecs.view<ecs::CRelationship>()) {
		masterKids.push_back(child);
	}

	auto pageHasOverride = [&](entt::entity page, entt::entity source) {
		for (auto e : ecs.view<CLayoutMasterSource, ecs::CRelationship>()) {
			const auto& src = ecs.getComponent<CLayoutMasterSource>(e);
			if (!src.overridden || src.source != source) {
				continue;
			}
			if (ecs.getComponent<ecs::CRelationship>(e).parent == page) {
				return true;
			}
		}
		return false;
	};

	for (auto page : docPages) {
		const auto master = masterForPage(ecs, page);
		if (master == entt::null) {
			continue;
		}
		const auto& sheet = ecs.getComponent<ecs::CPage>(page);
		const int printed = sectionPageNumber(ecs, page);
		const std::string folio = formatSectionPage(ecs, page);
		const std::string section = sectionNameOf(ecs, page);

		for (auto child : masterKids) {
			if (ecs.getComponent<ecs::CRelationship>(child).parent != master) {
				continue;
			}
			if (detail::isMasterPage(ecs, child) || ecs.hasComponent<ecs::CPage>(child)) {
				continue;
			}
			if (pageHasOverride(page, child)) {
				continue;
			}
			if (ecs.hasComponent<ecs::CStoryFlow>(child)) {
				// Document-authored chrome: a flow in a rectangle is a
				// chrome text frame - the frame and its paragraph styles
				// own placement, no synthesized geometry involved.
				if (ecs.hasComponent<ecs::CRectangle>(child)) {
					cx.bakeLayer = defaultMasterLayer(ecs);
					cx.bakeOrder = -1;
					stamped += stampChromeFlow(ecs, cx, measure, child, page, sheet, folio, printed,
											   pages, title, section, chromeFont);
				}
				continue;
			}

			auto stamp = ecs.createEntity("master-stamp");
			ecs.addComponent(stamp, ecs::CRelationship{page});
			ecs.addComponent(stamp, CLayoutBake{});
			ecs.addComponent(stamp, CLayoutMasterItem{});
			ecs.addComponent(stamp, CLayoutMasterSource{child, false});

			if (ecs.hasComponent<ecs::CTransform>(child)) {
				ecs.addComponent(stamp, ecs.getComponent<ecs::CTransform>(child));
			}
			if (ecs.hasComponent<ecs::CLine>(child)) {
				ecs.addComponent(stamp, ecs.getComponent<ecs::CLine>(child));
			}
			if (ecs.hasComponent<ecs::CRectangle>(child)) {
				ecs.addComponent(stamp, ecs.getComponent<ecs::CRectangle>(child));
			}
			if (ecs.hasComponent<ecs::CDrawStyle>(child)) {
				ecs.addComponent(stamp, ecs.getComponent<ecs::CDrawStyle>(child));
			}
			if (ecs.hasComponent<ecs::CAssetRef>(child)) {
				ecs.addComponent(stamp, ecs.getComponent<ecs::CAssetRef>(child));
			}
			if (ecs.hasComponent<ecs::CText>(child)) {
				auto text = ecs.getComponent<ecs::CText>(child);
				int align = 0;
				if (ecs.hasComponent<CLayoutTextVariable>(child)) {
					const auto& var = ecs.getComponent<CLayoutTextVariable>(child);
					align = var.align;
					if (var.kind == 0) {
						text.text = folio;
					} else if (var.kind == 1) {
						text.text = std::to_string(pages);
					} else if (var.kind == 2) {
						text.text = title.empty() ? text.text : title;
					} else if (var.kind == 3) {
						text.text = section;
					}
				}
				text.text = resolveTokens(std::move(text.text), printed, pages, title, section);
				CLayoutBake bake;
				if (measure) {
					bake.width = measure->width(ecs, text);
				} else {
					bake.width = static_cast<float>(text.text.size()) *
								 std::max(text.fontSize, 0.001f) * 0.5f;
				}
				if (ecs.hasComponent<ecs::CTransform>(stamp)) {
					auto& xf = ecs.getComponent<ecs::CTransform>(stamp);
					if (align == 1) {
						// Centre between the inside and outside margins (the
						// type area), not the sheet: mirrored margins would
						// otherwise pull the stamp off the text column.
						const float inner = sheet.width - sheet.marginLeft - sheet.marginRight;
						xf.position.x = sheet.marginLeft + (inner - bake.width) * 0.5f;
					} else if (align == 2) {
						xf.position.x = sheet.width - sheet.marginRight - bake.width;
					}
				}
				ecs.addComponent(stamp, text);
				if (ecs.hasComponent<CLayoutBake>(stamp)) {
					ecs.getComponent<CLayoutBake>(stamp).width = bake.width;
				} else {
					ecs.addComponent(stamp, bake);
				}
			}
			if (ecs.hasComponent<CLayoutTextVariable>(child)) {
				ecs.addComponent(stamp, ecs.getComponent<CLayoutTextVariable>(child));
			}
			// Honour the master's document-layer assignment (e.g. Proof / guide).
			if (ecs.hasComponent<ecs::CLayerRef>(child) &&
				ecs.getComponent<ecs::CLayerRef>(child).layer != entt::null) {
				cx.bakeLayer = ecs.getComponent<ecs::CLayerRef>(child).layer;
			} else {
				cx.bakeLayer = defaultMasterLayer(ecs);
			}
			cx.bakeOrder = -1;
			detail::attachLayer(ecs, cx, stamp, page);
			++stamped;
		}
	}
	if (stamped > 0) {
		spdlog::info("[rigLayout] stamped {} master item(s) onto {} page(s)", stamped, pages);
	}
	return stamped;
}

} // namespace layout
} // namespace rigkit
