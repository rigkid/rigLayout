#include "LayoutMasters.h"

#include "ecs/MEcs.h"
#include "CDrawStyle.h"
#include "CLayout.h"
#include "CPage.h"
#include "CRectangle.h"
#include "CRelationship.h"
#include "CStory.h"
#include "CText.h"
#include "CTransform.h"
#include "LayoutCompose.h"
#include "LayoutLayers.h"
#include "LayoutMeasure.h"
#include "LayoutOps.h"

#include <algorithm>
#include <cmath>

namespace rigkit {
namespace layout {

namespace {

entt::entity findMaster(MEcs& ecs, int side) {
	for (auto e : ecs.view<ecs::CLayoutMaster, ecs::CPage>()) {
		if (ecs.getComponent<ecs::CLayoutMaster>(e).side == side) {
			return e;
		}
	}
	return entt::null;
}

void applySpecMargins(ecs::CPage& page, const MasterChromeSpec& spec, bool verso) {
	applyFacingMargins(page, spec.marginTop, spec.marginOutside, spec.marginBottom,
					   spec.marginInside, verso);
}

ecs::CPage firstDocumentBox(MEcs& ecs, const MasterChromeSpec& spec) {
	for (auto e : ecs.view<ecs::CPage>()) {
		if (!ecs.hasComponent<ecs::CLayoutMaster>(e)) {
			return ecs.getComponent<ecs::CPage>(e);
		}
	}
	ecs::CPage box;
	box.unit = spec.mm ? "mm" : "in";
	box.width = spec.width;
	box.height = spec.height;
	applySpecMargins(box, spec, false);
	box.bleedTop = box.bleedRight = box.bleedBottom = box.bleedLeft = spec.bleed;
	return box;
}

entt::entity ensureMaster(MEcs& ecs, int side, const ecs::CPage& box,
						  const MasterChromeSpec& spec) {
	auto e = findMaster(ecs, side);
	if (e == entt::null) {
		e = ecs.createEntity(side == 0 ? "master-left" : (side == 1 ? "master-right" : "master"));
		ecs::CPage sheet = box;
		sheet.name = side == 0 ? "A-Left" : "A-Right";
		sheet.index = side == 0 ? -2 : -1;
		applySpecMargins(sheet, spec, side == 0);
		ecs.addComponent(e, sheet);
		ecs::CLayoutMaster m;
		m.side = side;
		ecs.addComponent(e, m);
	} else {
		auto& sheet = ecs.getComponent<ecs::CPage>(e);
		sheet.width = box.width;
		sheet.height = box.height;
		sheet.unit = box.unit;
		applySpecMargins(sheet, spec, side == 0);
		sheet.bleedTop = box.bleedTop;
		sheet.bleedRight = box.bleedRight;
		sheet.bleedBottom = box.bleedBottom;
		sheet.bleedLeft = box.bleedLeft;
	}
	return e;
}

entt::entity chromeItem(MEcs& ecs, entt::entity master, int role) {
	for (auto e : ecs.view<CLayoutMasterItem, ecs::CRelationship>()) {
		if (ecs.getComponent<ecs::CRelationship>(e).parent == master &&
			ecs.getComponent<CLayoutMasterItem>(e).role == role) {
			return e;
		}
	}
	auto e = ecs.createEntity(role == 1 ? "master-folio"
										: (role == 2 ? "master-outline" : "master-header"));
	ecs.addComponent(e, ecs::CRelationship{master});
	ecs.addComponent(e, CLayoutMasterItem{role});
	return e;
}

/// Add @p value to @p e, or replace the one it has.
template <typename T> void setComponent(MEcs& ecs, entt::entity e, const T& value) {
	if (ecs.hasComponent<T>(e)) {
		ecs.getComponent<T>(e) = value;
	} else {
		ecs.addComponent(e, value);
	}
}

/// Trim outline for proofs: a stroked page-sized rect, no fill, stamped like any other master
/// chrome so it shows in the reader and the exported PDF.
void setChromeOutline(MEcs& ecs, entt::entity e, const ecs::CPage& box) {
	ecs::CRectangle rect;
	rect.x = 0.f;
	rect.y = 0.f;
	rect.width = box.width;
	rect.height = box.height;
	rect.cornerRadius = 0.f;
	setComponent(ecs, e, rect);

	const bool mm = box.unit == "mm";
	ecs::CDrawStyle style;
	style.hasFill = false;
	style.setFillColor(0.f, 0.f, 0.f, 0.f);
	style.hasStroke = true;
	style.setStrokeColor(0.55f, 0.55f, 0.58f, 1.f);
	style.setStrokeWidth(mm ? 25.4f / 72.f : 1.f / 72.f); // 1 pt in page units
	setComponent(ecs, e, style);

	ecs::CTransform xf;
	xf.position = {0.f, 0.f, 0.f};
	setComponent(ecs, e, xf);
}

void setChromeText(MEcs& ecs, entt::entity e, const std::string& text, float x, float y,
				   float size, int varKind, int align) {
	ecs::CText t;
	if (ecs.hasComponent<ecs::CText>(e)) {
		t = ecs.getComponent<ecs::CText>(e);
	}
	t.text = text;
	t.fontSize = size;
	t.rgba = {0.12f, 0.12f, 0.14f, 1.f};
	if (const auto face = documentBodyFont(ecs); face != entt::null) {
		t.font = face;
	}
	setComponent(ecs, e, t);

	ecs::CTransform xf;
	xf.position = {x, y, 0.f};
	setComponent(ecs, e, xf);

	CLayoutTextVariable var;
	var.kind = varKind;
	var.align = align;
	setComponent(ecs, e, var);
}

} // namespace

void syncMasterChrome(MEcs& ecs, const MasterChromeSpec& spec) {
	const auto box = firstDocumentBox(ecs, spec);
	const auto left = ensureMaster(ecs, 0, box, spec);
	const auto right = ensureMaster(ecs, 1, box, spec);

	// The document's CLayoutChrome is the truth; the spec only stands in for a document that
	// has none yet.
	ecs::CLayoutChrome chrome = spec.chrome;
	for (auto e : ecs.view<ecs::CLayoutChrome>()) {
		chrome = ecs.getComponent<ecs::CLayoutChrome>(e);
		break;
	}
	const std::string head = chrome.runningHeader;

	const bool mm = box.unit == "mm";
	const float pt = mm ? (25.4f / 72.f) : (1.f / 72.f);
	const float headSize = 8.f * pt;
	const float folioSize = 9.25f * pt;
	const float headY = std::max(box.marginTop * 0.35f, folioSize);

	// The folio rides the document baseline grid: two grid steps below the last baseline that
	// fits the type area. Grid values are authored in points, anchored at the top margin
	// (defaults match rigLayout).
	float gridStart = 0.f;
	float gridInc = 13.f;
	for (auto e : ecs.view<ecs::CLayoutGrid>()) {
		const auto& g = ecs.getComponent<ecs::CLayoutGrid>(e);
		if (g.baselineEnabled && g.baselineIncrement > 1e-4f) {
			gridStart = g.baselineStart;
			gridInc = g.baselineIncrement;
		}
		break;
	}
	const float inc = gridInc * pt;
	const float firstBase = box.marginTop + gridStart * pt;
	const float typeBottom = box.height - box.marginBottom;
	const float lastLine = std::floor((typeBottom - firstBase) / inc);
	const float folioY = firstBase + (lastLine + 2.f) * inc;

	// Document-authored chrome: a master child carrying a story flow in a rectangle (a chrome
	// text frame). When present, the document owns the folio and header - rigLayout stamps and
	// composes those frames - and the app must not synthesise competing CText chrome.
	auto authoredChrome = [&](entt::entity master) {
		for (auto e : ecs.view<ecs::CRelationship, ecs::CStoryFlow>()) {
			if (ecs.getComponent<ecs::CRelationship>(e).parent == master &&
				ecs.hasComponent<ecs::CRectangle>(e)) {
				return true;
			}
		}
		return false;
	};

	auto dress = [&](entt::entity master) {
		const bool authored = authoredChrome(master);

		auto header = chromeItem(ecs, master, 0);
		if (!authored && chrome.runningHead && !head.empty()) {
			setChromeText(ecs, header, head, box.marginLeft, headY, headSize, 2, 1);
		} else if (ecs.registry().valid(header)) {
			ecs.destroyEntity(header);
		}

		auto folio = chromeItem(ecs, master, 1);
		if (!authored && chrome.pageNumbers) {
			// Centred folio: align 1 centres the stamp on the sheet, so the x here is only a
			// nominal anchor. Verso and recto match.
			setChromeText(ecs, folio, "{{page}}", box.width * 0.5f, folioY, folioSize, 0, 1);
		} else if (ecs.registry().valid(folio)) {
			ecs.destroyEntity(folio);
		}

		auto outline = chromeItem(ecs, master, 2);
		if (chrome.pageOutline) {
			setChromeOutline(ecs, outline, box);
			// Screen proof chrome: POD/Press omit layers tagged `proof`.
			auto proof = createDocumentLayer(ecs, "Proof", 3, 0.55f, 0.55f, 0.58f);
			tagEntity(ecs, proof, "proof");
			assignDocumentLayer(ecs, outline, proof);
		} else if (ecs.registry().valid(outline)) {
			ecs.destroyEntity(outline);
		}
	};

	dress(left);
	dress(right);
	TextMeasure measure;
	instantiateMasters(ecs, &measure);
}

} // namespace layout
} // namespace rigkit
