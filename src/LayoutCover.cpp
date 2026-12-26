#include "LayoutCover.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <spdlog/spdlog.h>
#include <string>
#include <unordered_map>
#include <vector>

#include "ecs/MEcs.h"
#include "CAssetRef.h"
#include "CBookBinding.h"
#include "CCoverDocument.h"
#include "CDrawStyle.h"
#include "CGuide.h"
#include "CLayout.h"
#include "CLine.h"
#include "CPage.h"
#include "CPath.h"
#include "CProject.h"
#include "CRectangle.h"
#include "CRelationship.h"
#include "CText.h"
#include "CTransform.h"
#include "LayoutLayers.h"
#include "LayoutOps.h"

namespace rigkit {
namespace layout {

namespace {

constexpr float kEps = 1e-4f;

const char* unitSuffix(CoverUnit unit) {
	switch (unit) {
	case CoverUnit::Inch:
		return "in";
	case CoverUnit::Pt:
		return "pt";
	default:
		return "mm";
	}
}

float toMm(float value, CoverUnit from) {
	switch (from) {
	case CoverUnit::Inch:
		return value * 25.4f;
	case CoverUnit::Pt:
		return value * (25.4f / 72.f);
	default:
		return value;
	}
}

float fromMm(float mm, CoverUnit to) {
	switch (to) {
	case CoverUnit::Inch:
		return mm / 25.4f;
	case CoverUnit::Pt:
		return mm * (72.f / 25.4f);
	default:
		return mm;
	}
}

const CoverMargins& marginsForLabel(const CoverResolved& resolved, const std::string& label) {
	if (label == "Spine") {
		return resolved.marginSpine;
	}
	if (label == "Flap") {
		return resolved.marginFlap;
	}
	if (label == "Bind") {
		return resolved.marginBind;
	}
	return resolved.marginCover;
}

void applyFacingPageMargins(ecs::CPage& sheet, const CoverMargins& m, bool leftLeaf) {
	sheet.marginTop = m.top;
	sheet.marginBottom = m.bottom;
	if (leftLeaf) {
		sheet.marginLeft = m.outside;
		sheet.marginRight = m.inside;
	} else {
		sheet.marginLeft = m.inside;
		sheet.marginRight = m.outside;
	}
}

void fitHingePageMargins(ecs::CPage& sheet, float hinge, bool leftLeaf, bool fit) {
	if (hinge <= kEps) {
		return;
	}
	if (fit) {
		if (leftLeaf) {
			sheet.marginRight += hinge;
		} else {
			sheet.marginLeft += hinge;
		}
		return;
	}
	if (leftLeaf) {
		sheet.marginRight = hinge;
		sheet.marginLeft = 0.f;
	} else {
		sheet.marginLeft = hinge;
		sheet.marginRight = 0.f;
	}
}

void addPanel(std::vector<CoverPanel>& panels, const char* label, float width) {
	if (width <= kEps) {
		return;
	}
	float x = 0.f;
	if (!panels.empty()) {
		x = panels.back().x + panels.back().width;
	}
	panels.push_back({label, x, width});
}

void layoutPanels(CoverResolved& out) {
	out.panels.clear();
	const bool spine = out.spine > kEps;
	const bool flaps = out.flap > kEps;
	const bool bind = out.binding > kEps;

	// CoverBuilder createBlueprint order (L→R): outer flaps around QB stack.
	if (spine) {
		if (bind) {
			if (flaps) {
				addPanel(out.panels, "Flap", out.flap);
			}
			addPanel(out.panels, "Back", out.pageWidth);
			addPanel(out.panels, "Bind", out.binding);
			addPanel(out.panels, "Spine", out.spine);
			addPanel(out.panels, "Bind", out.binding);
			addPanel(out.panels, "Front", out.pageWidth);
			if (flaps) {
				addPanel(out.panels, "Flap", out.flap);
			}
		} else {
			if (flaps) {
				addPanel(out.panels, "Flap", out.flap);
			}
			addPanel(out.panels, "Back", out.pageWidth);
			addPanel(out.panels, "Spine", out.spine);
			addPanel(out.panels, "Front", out.pageWidth);
			if (flaps) {
				addPanel(out.panels, "Flap", out.flap);
			}
		}
	} else if (bind) {
		addPanel(out.panels, "Bind", out.binding);
		addPanel(out.panels, "Front", out.pageWidth);
	} else {
		addPanel(out.panels, "Front", out.pageWidth);
		if (flaps) {
			addPanel(out.panels, "Flap", out.flap);
		}
	}

	out.sheetWidth = 0.f;
	for (const auto& p : out.panels) {
		out.sheetWidth += p.width;
	}
	out.sheetHeight = out.pageHeight;
}

entt::entity ensureFont(MEcs& ecs, const std::string& path) {
	if (path.empty()) {
		return entt::null;
	}
	for (auto e : ecs.view<ecs::CAssetRef>()) {
		const auto& a = ecs.getComponent<ecs::CAssetRef>(e);
		if (a.kind == ecs::CAssetRef::Kind::Font && a.path == path) {
			return e;
		}
	}
	auto e = ecs.createEntity("layout-font");
	ecs::CAssetRef a;
	a.kind = ecs::CAssetRef::Kind::Font;
	a.path = path;
	ecs.addComponent(e, a);
	return e;
}

void placeText(MEcs& ecs, entt::entity page, entt::entity layer, float x, float y,
			   const std::string& text, float fontSize, const glm::vec4& rgba, entt::entity font) {
	auto e = ecs.createEntity("cover-label");
	ecs::CText t;
	t.text = text;
	t.fontSize = fontSize;
	t.rgba = rgba;
	t.font = font;
	ecs.addComponent(e, t);
	ecs::CTransform xf;
	xf.position = {x, y, 0.f};
	ecs.addComponent(e, xf);
	ecs.addComponent(e, ecs::CRelationship{page});
	assignDocumentLayer(ecs, e, layer);
	tagEntity(ecs, e, "cover-guide");
}

void placeLine(MEcs& ecs, entt::entity page, entt::entity layer, float x1, float y1, float x2,
			   float y2, float stroke) {
	auto e = ecs.createEntity("cover-guide");
	ecs::CLine line;
	line.x1 = x1;
	line.y1 = y1;
	line.x2 = x2;
	line.y2 = y2;
	ecs.addComponent(e, line);
	ecs.addComponent(e, ecs::CTransform{});
	ecs::CDrawStyle style;
	style.hasFill = false;
	style.hasStroke = true;
	style.setStrokeColor(0.18f, 0.18f, 0.22f, 0.9f);
	style.strokeWidth = stroke;
	ecs.addComponent(e, style);
	ecs.addComponent(e, ecs::CRelationship{page});
	assignDocumentLayer(ecs, e, layer);
	tagEntity(ecs, e, "cover-guide");
}

/// Snap target companion for a cover mark (CLine is ink; CGuide is what snap reads).
void placeSnapGuide(MEcs& ecs, entt::entity page, entt::entity layer, float position, bool vertical,
					const glm::vec4& color) {
	auto e = ecs.createEntity("cover-snap-guide");
	ecs::CGuide g;
	g.position = position;
	g.vertical = vertical;
	g.color = color;
	ecs.addComponent(e, g);
	ecs.addComponent(e, ecs::CRelationship{page});
	assignDocumentLayer(ecs, e, layer);
	tagEntity(ecs, e, "cover-guide");
}

/// Cover panel marks share the Guides layer with ruler and gutter guides.
bool isCoverChromeItem(MEcs& ecs, entt::entity e) {
	if (entityHasTag(ecs, e, "cover-guide")) {
		return true;
	}
	const std::string name = ecs.entityName(e);
	return name == "cover-label" || name == "cover-guide" || name == "cover-snap-guide";
}

/// Size of the placed ISBN barcode block on the Back panel (POD paperback). Used only by
/// `placeIsbnBarcode`; a new cover draws no barcode area until the user places one.
/// Size is a host convention (2×1.2 in), not a printer template claim — 7.3 presets
/// will replace these with verified numbers when those land.
void barcodeKeepOutInPageUnit(CoverUnit unit, float& w, float& h) {
	const float wIn = 2.f;
	const float hIn = 1.2f;
	switch (unit) {
	case CoverUnit::Mm:
		w = wIn * 25.4f;
		h = hIn * 25.4f;
		break;
	case CoverUnit::Pt:
		w = wIn * 72.f;
		h = hIn * 72.f;
		break;
	default:
		w = wIn;
		h = hIn;
		break;
	}
}

void seedPageInsets(ecs::CPage& sheet, const CoverResolved& resolved, size_t index, size_t count,
					const CoverPanel& panel) {
	const std::string& label = panel.label;
	const float bleed = resolved.bleed;
	const CoverMargins& role = marginsForLabel(resolved, label);
	const bool first = index == 0;
	const bool last = index + 1 == count;
	const bool spinePanel = label == "Spine";
	const bool bindPanel = label == "Bind";
	const bool leftLeaf = count == 1 ? false : (panel.x + panel.width * 0.5f) < resolved.sheetWidth * 0.5f;

	if (spinePanel) {
		sheet.marginTop = role.top;
		sheet.marginBottom = role.bottom;
		sheet.marginLeft = role.inside;
		sheet.marginRight = role.outside;
	} else {
		applyFacingPageMargins(sheet, role, leftLeaf);
	}

	sheet.bleedTop = sheet.bleedBottom = bleed;
	sheet.bleedLeft = sheet.bleedRight = bleed;
	// Spine-facing gutters: bleed only on outer faces.
	if (!first &&
		(spinePanel || bindPanel || label == "Front" || label == "Back" || label == "Flap")) {
		sheet.bleedLeft = 0.f;
	}
	if (!last &&
		(spinePanel || bindPanel || label == "Front" || label == "Back" || label == "Flap")) {
		sheet.bleedRight = 0.f;
	}
	if (first) {
		sheet.bleedLeft = bleed;
	}
	if (last) {
		sheet.bleedRight = bleed;
	}
	if (spinePanel) {
		sheet.bleedLeft = sheet.bleedRight = 0.f;
	}

	if (resolved.hinge > kEps) {
		const bool hingePanel =
			(resolved.binding > kEps) ? bindPanel : (label == "Front" || label == "Back");
		if (hingePanel) {
			const float roleW = bindPanel ? resolved.binding : resolved.pageWidth;
			const CoverMargins& hingeM = bindPanel ? resolved.marginBind : resolved.marginCover;
			if (resolved.hinge + hingeM.outside + hingeM.inside < roleW) {
				fitHingePageMargins(sheet, resolved.hinge, leftLeaf, true);
			} else if (resolved.hinge < roleW) {
				fitHingePageMargins(sheet, resolved.hinge, leftLeaf, false);
			}
		}
	}
	if (resolved.fold > kEps && label == "Flap") {
		if (leftLeaf) {
			sheet.marginRight += resolved.fold;
		} else {
			sheet.marginLeft += resolved.fold;
		}
	}

	const float coverSlug = std::max(0.f, resolved.slug);
	sheet.slugTop = sheet.slugRight = sheet.slugBottom = sheet.slugLeft = coverSlug;
}

entt::entity ensureCoverMaster(MEcs& ecs, int side, const std::string& label,
							   const CoverResolved& resolved, const std::string& unit) {
	for (auto e : ecs.view<ecs::CLayoutMaster, ecs::CPage>()) {
		if (ecs.getComponent<ecs::CLayoutMaster>(e).side == side) {
			return e;
		}
	}
	auto e = ecs.createEntity("master-" + label);
	ecs::CLayoutMaster m;
	m.side = side;
	ecs.addComponent(e, m);
	ecs::CPage page;
	page.name = label;
	page.index = -10 - side;
	page.unit = unit;
	page.width = (label == "Spine")	 ? resolved.spine
				 : (label == "Bind") ? resolved.binding
				 : (label == "Flap") ? resolved.flap
									 : resolved.pageWidth;
	page.height = resolved.pageHeight;
	const CoverMargins& role = marginsForLabel(resolved, label);
	page.marginTop = role.top;
	page.marginBottom = role.bottom;
	page.marginLeft = role.outside;
	page.marginRight = role.inside;
	page.bleedTop = page.bleedRight = page.bleedBottom = page.bleedLeft = resolved.bleed;
	const float coverSlug = std::max(0.f, resolved.slug);
	page.slugTop = page.slugRight = page.slugBottom = page.slugLeft = coverSlug;
	ecs.addComponent(e, page);
	return e;
}

void decorateFlatGuides(MEcs& ecs, entt::entity page, entt::entity guides,
						const CoverResolved& resolved, entt::entity font) {
	const float pt = (resolved.unit == CoverUnit::Mm)	? (25.4f / 72.f)
					 : (resolved.unit == CoverUnit::Pt) ? 1.f
														: (1.f / 72.f);
	const float labelSize = 9.f * pt;
	const float dimSize = 7.f * pt;
	const float stroke = std::max(0.25f * pt, resolved.sheetWidth * 0.0008f);
	const glm::vec4 ink{0.10f, 0.10f, 0.12f, 1.f};
	const glm::vec4 mute{0.32f, 0.32f, 0.36f, 1.f};
	const glm::vec4 panelSnap{0.35f, 0.55f, 0.95f, 1.f};
	const float labelInset = std::max(resolved.marginCover.top, dimSize);

	for (const auto& panel : resolved.panels) {
		if (panel.x > kEps) {
			placeLine(ecs, page, guides, panel.x, 0.f, panel.x, resolved.sheetHeight, stroke);
			placeSnapGuide(ecs, page, guides, panel.x, true, panelSnap);
		}
		const float labelW = static_cast<float>(panel.label.size()) * labelSize * 0.52f;
		const float cx = panel.x + (panel.width - labelW) * 0.5f;
		placeText(ecs, page, guides, std::max(panel.x + dimSize, cx), labelInset * 0.35f,
				  panel.label, labelSize, ink, font);

		char dim[64];
		if (resolved.unit == CoverUnit::Inch) {
			std::snprintf(dim, sizeof(dim), "%.3f %s", panel.width, unitSuffix(resolved.unit));
		} else {
			std::snprintf(dim, sizeof(dim), "%.1f %s", panel.width, unitSuffix(resolved.unit));
		}
		const float dimW = static_cast<float>(std::strlen(dim)) * dimSize * 0.50f;
		placeText(ecs, page, guides, panel.x + (panel.width - dimW) * 0.5f,
				  resolved.sheetHeight - resolved.marginCover.bottom * 0.55f, dim, dimSize, mute,
				  font);
	}

	auto guideX = [&](float x, float y0, float y1) {
		if (x > kEps && x < resolved.sheetWidth - kEps) {
			placeLine(ecs, page, guides, x, y0, x, y1, stroke);
			placeSnapGuide(ecs, page, guides, x, true, panelSnap);
		}
	};

	if (resolved.hinge > kEps) {
		for (const auto& panel : resolved.panels) {
			if (panel.label == "Front") {
				guideX(panel.x + resolved.hinge, 0.f, resolved.sheetHeight);
			} else if (panel.label == "Back") {
				guideX(panel.x + panel.width - resolved.hinge, 0.f, resolved.sheetHeight);
			} else if (panel.label == "Bind") {
				if (panel.x < resolved.sheetWidth * 0.5f) {
					guideX(panel.x + panel.width - resolved.hinge, 0.f, resolved.sheetHeight);
				} else {
					guideX(panel.x + resolved.hinge, 0.f, resolved.sheetHeight);
				}
			}
		}
	}

	if (resolved.fold > kEps) {
		for (const auto& panel : resolved.panels) {
			if (panel.label != "Flap") {
				continue;
			}
			if (panel.x < resolved.sheetWidth * 0.5f) {
				guideX(panel.x + panel.width - resolved.fold, 0.f, resolved.sheetHeight);
			} else {
				guideX(panel.x + resolved.fold, 0.f, resolved.sheetHeight);
			}
		}
	}
}

void decorateSpreadGuides(MEcs& ecs, const CoverResolved& resolved, entt::entity font) {
	(void)font;
	auto guides = ensureGuidesLayer(ecs);
	const glm::vec4 panelSnap{0.35f, 0.55f, 0.95f, 1.f};

	auto pages = documentPagesSorted(ecs);
	if (pages.size() != resolved.panels.size()) {
		return;
	}
	for (size_t i = 0; i < pages.size(); ++i) {
		const auto page = pages[i];
		if (!ecs.hasComponent<ecs::CPage>(page)) {
			continue;
		}
		const auto& sheet = ecs.getComponent<ecs::CPage>(page);
		const auto& panel = resolved.panels[i];
		const bool leftLeaf =
			(panel.x + panel.width * 0.5f) < resolved.sheetWidth * 0.5f;
		if (resolved.hinge > kEps) {
			const bool hingePanel = (resolved.binding > kEps) ? panel.label == "Bind"
															 : (panel.label == "Front" ||
																panel.label == "Back");
			if (hingePanel) {
				const float x = leftLeaf ? sheet.width - resolved.hinge : resolved.hinge;
				placeSnapGuide(ecs, page, guides, x, true, panelSnap);
			}
		}
		if (resolved.fold > kEps && panel.label == "Flap") {
			const float x = leftLeaf ? sheet.width - resolved.fold : resolved.fold;
			placeSnapGuide(ecs, page, guides, x, true, panelSnap);
		}
	}
}

CoverBuildResult buildFlat(MEcs& ecs, const CoverSpec& spec, const CoverResolved& resolved,
						   const std::string& fontPath) {
	CoverBuildResult result;
	auto project = ecs.createEntity("project");
	ecs::CProject meta;
	meta.title = spec.name.empty() ? "Cover" : spec.name;
	meta.defaultUnit = unitSuffix(resolved.unit);
	ecs.addComponent(project, meta);

	auto page = ecs.createEntity("page-0");
	ecs::CPage sheet;
	sheet.name = "Cover";
	sheet.index = 0;
	sheet.unit = meta.defaultUnit;
	sheet.width = resolved.sheetWidth;
	sheet.height = resolved.sheetHeight;
	sheet.marginTop = resolved.marginCover.top;
	sheet.marginBottom = resolved.marginCover.bottom;
	sheet.marginLeft = resolved.marginCover.outside;
	sheet.marginRight = resolved.marginCover.outside;
	sheet.bleedTop = sheet.bleedRight = sheet.bleedBottom = sheet.bleedLeft = resolved.bleed;
	const float coverSlug = std::max(0.f, resolved.slug);
	sheet.slugTop = sheet.slugRight = sheet.slugBottom = sheet.slugLeft = coverSlug;
	ecs.addComponent(page, sheet);

	const auto font = ensureFont(ecs, fontPath);
	auto guides = ensureGuidesLayer(ecs);
	decorateFlatGuides(ecs, page, guides, resolved, font);

	result.ok = true;
	result.panels = static_cast<int>(resolved.panels.size());
	result.pages = 1;
	result.sheetWidth = resolved.sheetWidth;
	result.sheetHeight = resolved.sheetHeight;
	result.unit = unitSuffix(resolved.unit);
	result.title = meta.title;
	result.mode = CoverBuildMode::Flat;
	return result;
}

CoverBuildResult buildSpread(MEcs& ecs, const CoverSpec& spec, const CoverResolved& resolved,
							 const std::string& fontPath) {
	CoverBuildResult result;
	auto project = ecs.createEntity("project");
	ecs::CProject meta;
	meta.title = spec.name.empty() ? "Cover" : spec.name;
	meta.defaultUnit = unitSuffix(resolved.unit);
	ecs.addComponent(project, meta);

	ecs::CLayoutFacing facing;
	facing.enabled = true;
	facing.binding = 0;
	facing.allPagesSpread = true;
	ecs.addComponent(project, facing);

	std::unordered_map<int, entt::entity> mastersBySide;
	const size_t count = resolved.panels.size();
	for (size_t i = 0; i < count; ++i) {
		const auto& panel = resolved.panels[i];
		const int side = coverMasterSideForLabel(panel.label);
		if (side >= 0 && mastersBySide.find(side) == mastersBySide.end()) {
			mastersBySide[side] =
				ensureCoverMaster(ecs, side, panel.label, resolved, meta.defaultUnit);
		}

		auto page = ecs.createEntity("page-" + std::to_string(i));
		ecs::CPage sheet;
		sheet.name = panel.label;
		sheet.index = static_cast<int>(i);
		sheet.unit = meta.defaultUnit;
		sheet.width = panel.width;
		sheet.height = resolved.pageHeight;
		seedPageInsets(sheet, resolved, i, count, panel);
		ecs.addComponent(page, sheet);

		if (side >= 0) {
			ecs.addComponent(page, ecs::CLayoutAppliedMaster{mastersBySide[side]});
		}
	}

	decorateSpreadGuides(ecs, resolved, ensureFont(ecs, fontPath));

	result.ok = true;
	result.panels = static_cast<int>(resolved.panels.size());
	result.pages = result.panels;
	result.sheetWidth = resolved.sheetWidth;
	result.sheetHeight = resolved.sheetHeight;
	result.unit = unitSuffix(resolved.unit);
	result.title = meta.title;
	result.mode = CoverBuildMode::Spread;
	return result;
}

bool expectPanels(const CoverResolved& r, const std::vector<std::string>& labels,
				  const std::vector<float>& widths, float sheetW, float sheetH, std::string& fail,
				  const char* name) {
	if (!r.ok) {
		fail = std::string(name) + ": resolve failed: " + r.error;
		return false;
	}
	if (r.panels.size() != labels.size()) {
		fail = std::string(name) + ": expected " + std::to_string(labels.size()) + " panels, got " +
			   std::to_string(r.panels.size());
		return false;
	}
	for (size_t i = 0; i < labels.size(); ++i) {
		if (r.panels[i].label != labels[i] || std::abs(r.panels[i].width - widths[i]) > 0.02f) {
			fail = std::string(name) + ": panel " + std::to_string(i) + " mismatch";
			return false;
		}
	}
	if (std::abs(r.sheetWidth - sheetW) > 0.02f || std::abs(r.sheetHeight - sheetH) > 0.02f) {
		fail = std::string(name) + ": sheet size mismatch";
		return false;
	}
	return true;
}

} // namespace

int coverMasterSideForLabel(const std::string& label) {
	if (label == "Back") {
		return 3;
	}
	if (label == "Spine") {
		return 4;
	}
	if (label == "Front") {
		return 5;
	}
	if (label == "Flap") {
		return 6;
	}
	if (label == "Bind") {
		return 7;
	}
	return -1;
}

const char* coverUnitName(CoverUnit unit) {
	return unitSuffix(unit);
}

float convertCoverMeasure(float value, CoverUnit from, CoverUnit to) {
	if (from == to) {
		return value;
	}
	return fromMm(toMm(value, from), to);
}

float computedSpine(unsigned pageCount, const ecs::CBookBinding& binding, CoverUnit outUnit) {
	const CoverUnit from =
		(binding.caliperUnit == ecs::BookCaliperUnit::In) ? CoverUnit::Inch : CoverUnit::Mm;
	float spineInCaliper = 0.f;
	if (binding.hasSpineOverride) {
		spineInCaliper = std::max(0.f, binding.spineOverride);
	} else {
		const unsigned pages = std::max(0u, pageCount);
		spineInCaliper = (static_cast<float>(pages) * 0.5f) * std::max(0.f, binding.paperCaliper);
		if (binding.form == ecs::BookBindingForm::Case) {
			spineInCaliper += 2.f * std::max(0.f, binding.boardThickness);
		}
	}
	return convertCoverMeasure(spineInCaliper, from, outUnit);
}

void applyBindingToCoverSpec(CoverSpec& spec, unsigned pageCount,
							 const ecs::CBookBinding& binding) {
	const CoverUnit from =
		(binding.caliperUnit == ecs::BookCaliperUnit::In) ? CoverUnit::Inch : CoverUnit::Mm;
	auto toSpec = [&](float v) { return convertCoverMeasure(v, from, spec.unit); };
	spec.spine = computedSpine(pageCount, binding, spec.unit);
	spec.hinge = toSpec(binding.hinge);
	spec.wrap = toSpec(binding.wrap);
	spec.flap = toSpec(binding.flap);
	spec.fold = toSpec(binding.fold);
}

void applyCoverPreset(CoverSpec& spec, int preset) {
	switch (preset) {
	case 1: // Trade paperback (in)
		spec.unit = CoverUnit::Inch;
		spec.width = 5.5f;
		spec.height = 8.5f;
		spec.spine = 0.5f;
		spec.bleed = 0.125f;
		spec.hinge = 0.f;
		spec.wrap = 0.f;
		spec.flapOrBind = 0.f;
		spec.fold = 0.f;
		spec.safety = 0.4f;
		spec.bindMode = BindMode::Flaps;
		spec.name = "Trade paperback";
		break;
	case 2: // Jacket
		spec.unit = CoverUnit::Inch;
		spec.width = 5.5f;
		spec.height = 8.5f;
		spec.spine = 0.75f;
		spec.bleed = 0.125f;
		spec.hinge = 0.f;
		spec.wrap = 0.f;
		spec.flapOrBind = 3.25f;
		spec.fold = 0.f;
		spec.safety = 0.4f;
		spec.bindMode = BindMode::Flaps;
		spec.foldMode = FoldMode::AddToFlap;
		spec.name = "Jacket";
		break;
	case 3: // Hardcover case
		spec.unit = CoverUnit::Inch;
		spec.width = 5.5f;
		spec.height = 8.5f;
		spec.spine = 0.75f;
		spec.bleed = 0.125f;
		spec.hinge = 0.3f;
		spec.hingeMode = HingeMode::Inside;
		spec.wrap = 0.6f;
		spec.wrapMode = WrapMode::AddToBleed;
		spec.flapOrBind = 0.f;
		spec.fold = 0.f;
		spec.safety = 0.4f;
		spec.bindMode = BindMode::Flaps;
		spec.name = "Hardcover";
		break;
	case 4: // Front only
		spec.unit = CoverUnit::Mm;
		spec.width = 148.f;
		spec.height = 210.f;
		spec.spine = 0.f;
		spec.bleed = 3.f;
		spec.hinge = 0.f;
		spec.wrap = 0.f;
		spec.flapOrBind = 0.f;
		spec.fold = 0.f;
		spec.safety = 10.f;
		spec.name = "Front";
		break;
	default: // Paperback wrap (not CoverBuilder factory PP-B, which has spine 0)
		spec.unit = CoverUnit::Mm;
		spec.width = 129.f;
		spec.height = 198.f;
		spec.spine = 12.f;
		spec.bleed = 3.f;
		spec.hinge = 0.f;
		spec.wrap = 0.f;
		spec.flapOrBind = 0.f;
		spec.fold = 0.f;
		spec.safety = 10.f;
		spec.bindMode = BindMode::Flaps;
		spec.name = "B-format";
		break;
	}
	applyCoverMarginDefaults(spec);
	spec.safety = spec.marginCover.top;
}

CoverResolved resolveCover(CoverSpec spec) {
	CoverResolved out;
	out.unit = spec.unit;

	float width = std::max(0.f, spec.width);
	float height = std::max(0.f, spec.height);
	float spine = std::max(0.f, spec.spine);
	float bleed = std::max(0.f, spec.bleed);
	float hinge = std::max(0.f, spec.hinge);
	float wrap = std::max(0.f, spec.wrap);
	float fold = std::max(0.f, spec.fold);
	float flap = 0.f;
	float binding = 0.f;
	if (spec.bindMode == BindMode::Flaps) {
		flap = std::max(0.f, spec.flapOrBind);
	} else {
		binding = std::max(0.f, spec.flapOrBind);
		flap = std::max(0.f, spec.flap);
	}

	// CoverBuilder resolveSizes (SharedTools.jsxinc): wrap → fold → hinge → QB.
	if (spec.wrapMode == WrapMode::FromBleed) {
		if (wrap > bleed + kEps) {
			out.error = "Can't subtract wrap from bleed";
			return out;
		}
		bleed -= wrap;
	} else if (spec.wrapMode == WrapMode::InclBleed) {
		// Stricter than JS: wrap < bleed is an error (JS left bleed unchanged).
		if (wrap + kEps < bleed) {
			out.error = "Wrap (incl. bleed) must be at least bleed";
			return out;
		}
		bleed = wrap;
	} else {
		bleed += wrap;
	}

	if (spec.foldMode == FoldMode::AddToFlap) {
		flap += fold;
	} else if (spec.foldMode == FoldMode::FromWidth) {
		if (fold > width + kEps) {
			out.error = "Fold is larger than page width";
			return out;
		}
		width -= fold;
		flap += fold;
	}

	if (spec.hingeMode == HingeMode::Extra) {
		width += hinge;
		if (binding > kEps) {
			binding += hinge;
		}
	}

	if (spec.bindMode == BindMode::BindingExcl && binding > kEps) {
		if (binding > width + kEps) {
			out.error = "Binding is larger than page width";
			return out;
		}
		width -= binding;
	}

	if (width <= kEps || height <= kEps) {
		out.error = "Page width and height must be greater than zero";
		return out;
	}
	if (binding > kEps && hinge > binding + kEps) {
		out.error = "Quarter binding can't be smaller than hinge";
		return out;
	}

	out.pageWidth = width;
	out.pageHeight = height;
	out.spine = spine;
	out.bleed = bleed;
	out.hinge = hinge;
	out.flap = flap;
	out.binding = binding;
	out.fold = fold;
	out.wrap = wrap;
	out.safety = std::max(0.f, spec.safety);
	out.slug = std::max(0.f, spec.slug);
	out.marginCover = spec.marginCover;
	out.marginSpine = spec.marginSpine;
	out.marginFlap = spec.marginFlap;
	out.marginBind = spec.marginBind;
	auto clamp = [](CoverMargins& m) {
		m.top = std::max(0.f, m.top);
		m.outside = std::max(0.f, m.outside);
		m.bottom = std::max(0.f, m.bottom);
		m.inside = std::max(0.f, m.inside);
	};
	clamp(out.marginCover);
	clamp(out.marginSpine);
	clamp(out.marginFlap);
	clamp(out.marginBind);
	layoutPanels(out);
	if (out.sheetWidth <= kEps) {
		out.error = "Sheet width resolved to zero";
		return out;
	}
	out.ok = true;
	return out;
}

void rememberCoverDocument(MEcs& ecs, const CoverSpec& spec);

CoverBuildResult buildCover(MEcs& ecs, const CoverSpec& spec, const std::string& fontPath) {
	CoverBuildResult result;
	ensureDocumentLayers(ecs);
	const CoverResolved resolved = resolveCover(spec);
	if (!resolved.ok) {
		result.error = resolved.error.empty() ? "Could not resolve cover" : resolved.error;
		return result;
	}

	result = (spec.buildMode == CoverBuildMode::Spread) ? buildSpread(ecs, spec, resolved, fontPath)
														: buildFlat(ecs, spec, resolved, fontPath);
	if (result.ok) {
		rememberCoverDocument(ecs, spec);
		spdlog::info("cover '{}' {}: {:.2f} x {:.2f} {} ({} panels, {} pages)", result.title,
					 result.mode == CoverBuildMode::Spread ? "spread" : "flat", result.sheetWidth,
					 result.sheetHeight, result.unit, result.panels, result.pages);
	}
	return result;
}

void convertCoverSpec(CoverSpec& spec, CoverUnit to) {
	if (spec.unit == to) {
		return;
	}
	const CoverUnit from = spec.unit;
	auto conv = [&](float v) { return convertCoverMeasure(v, from, to); };
	spec.width = conv(spec.width);
	spec.height = conv(spec.height);
	spec.spine = conv(spec.spine);
	spec.bleed = conv(spec.bleed);
	spec.hinge = conv(spec.hinge);
	spec.wrap = conv(spec.wrap);
	spec.flapOrBind = conv(spec.flapOrBind);
	spec.flap = conv(spec.flap);
	spec.fold = conv(spec.fold);
	spec.safety = conv(spec.safety);
	spec.slug = conv(spec.slug);
	auto convM = [&](CoverMargins& m) {
		m.top = conv(m.top);
		m.outside = conv(m.outside);
		m.bottom = conv(m.bottom);
		m.inside = conv(m.inside);
	};
	convM(spec.marginCover);
	convM(spec.marginSpine);
	convM(spec.marginFlap);
	convM(spec.marginBind);
	spec.unit = to;
}

void applyCoverMarginDefaults(CoverSpec& spec) {
	const float m = convertCoverMeasure(10.f, CoverUnit::Mm, spec.unit);
	spec.marginCover = {m, m, m, m};
	spec.marginFlap = {m, m, m, m};
	spec.marginBind = {m, m, m, m};
	spec.marginSpine = {m, 0.f, m, 0.f};
	spec.slug = convertCoverMeasure(5.f, CoverUnit::Mm, spec.unit);
	spec.safety = m;
}

void seedCoverMarginsFromSafety(CoverSpec& spec) {
	const float m = std::max(0.f, spec.safety);
	spec.marginCover = {m, m, m, m};
	spec.marginFlap = {m, m, m, m};
	spec.marginBind = {m, m, m, m};
	spec.marginSpine = {m, 0.f, m, 0.f};
}

bool coverResolveGoldens(std::string& fail) {
	{
		ecs::CBookBinding b;
		b.paperCaliper = 0.75f;
		b.caliperUnit = ecs::BookCaliperUnit::Mm;
		b.form = ecs::BookBindingForm::Paperback;
		const float spine = computedSpine(32, b, CoverUnit::Mm);
		if (std::fabs(spine - 12.f) > 0.05f) {
			fail = "computedSpine 32pp×0.75mm expected 12mm, got " + std::to_string(spine);
			return false;
		}
		b.hasSpineOverride = true;
		b.spineOverride = 9.5f;
		const float over = computedSpine(32, b, CoverUnit::Mm);
		if (std::fabs(over - 9.5f) > 0.05f) {
			fail = "computedSpine override expected 9.5mm, got " + std::to_string(over);
			return false;
		}
		b.hasSpineOverride = false;
		b.form = ecs::BookBindingForm::Case;
		b.boardThickness = 1.5f;
		const float caseSpine = computedSpine(32, b, CoverUnit::Mm);
		if (std::fabs(caseSpine - 15.f) > 0.05f) {
			fail = "computedSpine case expected 15mm, got " + std::to_string(caseSpine);
			return false;
		}
	}
	{
		CoverSpec s;
		s.width = 129.f;
		s.height = 198.f;
		s.spine = 0.f;
		s.bleed = 5.f;
		s.flapOrBind = 0.f;
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Front"}, {129.f}, 129.f, 198.f, fail, "PP-B")) {
			return false;
		}
	}
	{
		CoverSpec s;
		s.width = 153.f;
		s.height = 234.f;
		s.spine = 0.f;
		s.bleed = 5.f;
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Front"}, {153.f}, 153.f, 234.f, fail, "PP-C")) {
			return false;
		}
	}
	{
		CoverSpec s;
		applyCoverPreset(s, 0);
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Back", "Spine", "Front"}, {129.f, 12.f, 129.f}, 270.f, 198.f, fail,
						  "B-format")) {
			return false;
		}
	}
	{
		CoverSpec s;
		applyCoverPreset(s, 1);
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Back", "Spine", "Front"}, {5.5f, 0.5f, 5.5f}, 11.5f, 8.5f, fail,
						  "Trade")) {
			return false;
		}
	}
	{
		CoverSpec s;
		applyCoverPreset(s, 2);
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Flap", "Back", "Spine", "Front", "Flap"},
						  {3.25f, 5.5f, 0.75f, 5.5f, 3.25f}, 18.25f, 8.5f, fail, "Jacket")) {
			return false;
		}
	}
	{
		CoverSpec s;
		applyCoverPreset(s, 3);
		const auto r = resolveCover(s);
		if (!r.ok || std::abs(r.bleed - 0.725f) > 0.02f) {
			fail = "Hardcover: bleed should be 0.725";
			return false;
		}
		if (!expectPanels(r, {"Back", "Spine", "Front"}, {5.5f, 0.75f, 5.5f}, 11.75f, 8.5f, fail,
						  "Hardcover")) {
			return false;
		}
	}
	{
		CoverSpec s;
		applyCoverPreset(s, 4);
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Front"}, {148.f}, 148.f, 210.f, fail, "Front-only")) {
			return false;
		}
	}
	{
		CoverSpec s;
		s.width = 120.f;
		s.height = 200.f;
		s.spine = 10.f;
		s.flapOrBind = 8.f;
		s.bindMode = BindMode::BindingExcl;
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Back", "Bind", "Spine", "Bind", "Front"},
						  {112.f, 8.f, 10.f, 8.f, 112.f}, 250.f, 200.f, fail, "QB-excl")) {
			return false;
		}
	}
	{
		CoverSpec s;
		s.width = 120.f;
		s.height = 200.f;
		s.spine = 10.f;
		s.flapOrBind = 30.f;
		s.bindMode = BindMode::Flaps;
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Flap", "Back", "Spine", "Front", "Flap"},
						  {30.f, 120.f, 10.f, 120.f, 30.f}, 310.f, 200.f, fail, "flaps+spine")) {
			return false;
		}
	}
	{
		CoverSpec s;
		s.width = 120.f;
		s.height = 200.f;
		s.spine = 10.f;
		s.flapOrBind = 8.f;
		s.bindMode = BindMode::BindingExcl;
		s.flap = 30.f;
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Flap", "Back", "Bind", "Spine", "Bind", "Front", "Flap"},
						  {30.f, 112.f, 8.f, 10.f, 8.f, 112.f, 30.f}, 310.f, 200.f, fail,
						  "QB+flaps")) {
			return false;
		}
	}
	{
		CoverSpec s;
		s.bleed = 3.f;
		s.wrap = 5.f;
		s.wrapMode = WrapMode::FromBleed;
		const auto r = resolveCover(s);
		if (r.ok) {
			fail = "FromBleed overflow should error";
			return false;
		}
	}
	{
		CoverSpec s;
		s.bleed = 5.f;
		s.wrap = 2.f;
		s.wrapMode = WrapMode::FromBleed;
		s.spine = 0.f;
		const auto r = resolveCover(s);
		if (!r.ok || std::abs(r.bleed - 3.f) > 0.02f) {
			fail = "FromBleed OK";
			return false;
		}
	}
	{
		CoverSpec s;
		s.width = 100.f;
		s.fold = 15.f;
		s.foldMode = FoldMode::FromWidth;
		s.bindMode = BindMode::Flaps;
		s.flapOrBind = 0.f;
		s.spine = 0.f;
		const auto r = resolveCover(s);
		if (!r.ok || std::abs(r.pageWidth - 85.f) > 0.02f || std::abs(r.flap - 15.f) > 0.02f) {
			fail = "FromWidth fold";
			return false;
		}
	}
	{
		CoverSpec s;
		s.width = 100.f;
		s.fold = 150.f;
		s.foldMode = FoldMode::FromWidth;
		const auto r = resolveCover(s);
		if (r.ok) {
			fail = "FromWidth overflow should error";
			return false;
		}
	}
	{
		// InclBleed wrap < bleed — intentional RigKit error vs soft JS.
		CoverSpec s;
		s.bleed = 5.f;
		s.wrap = 3.f;
		s.wrapMode = WrapMode::InclBleed;
		const auto r = resolveCover(s);
		if (r.ok) {
			fail = "InclBleed wrap<bleed should error";
			return false;
		}
	}
	fail.clear();
	return true;
}

namespace {

entt::entity coverProject(MEcs& ecs) {
	entt::entity fallback = entt::null;
	for (auto e : ecs.view<ecs::CProject>()) {
		if (ecs.hasComponent<ecs::CCoverDocument>(e)) {
			return e;
		}
		if (fallback == entt::null) {
			fallback = e;
		}
	}
	return fallback;
}

bool loadCoverSpec(MEcs& ecs, CoverSpec& spec) {
	const auto proj = coverProject(ecs);
	if (proj == entt::null || !ecs.hasComponent<ecs::CCoverDocument>(proj)) {
		return false;
	}
	const auto& c = ecs.getComponent<ecs::CCoverDocument>(proj);
	spec = {};
	spec.unit = static_cast<CoverUnit>(std::clamp(c.unit, 0, 2));
	spec.width = c.width;
	spec.height = c.height;
	spec.spine = c.spine;
	spec.bleed = c.bleed;
	spec.hinge = c.hinge;
	spec.wrap = c.wrap;
	spec.flapOrBind = c.flapOrBind;
	spec.flap = c.flap;
	spec.fold = c.fold;
	spec.safety = c.safety;
	spec.slug = c.slug;
	spec.marginCover = {c.marginCover.top, c.marginCover.outside, c.marginCover.bottom,
						c.marginCover.inside};
	spec.marginSpine = {c.marginSpine.top, c.marginSpine.outside, c.marginSpine.bottom,
						c.marginSpine.inside};
	spec.marginFlap = {c.marginFlap.top, c.marginFlap.outside, c.marginFlap.bottom,
					   c.marginFlap.inside};
	spec.marginBind = {c.marginBind.top, c.marginBind.outside, c.marginBind.bottom,
					   c.marginBind.inside};
	if (!c.marginsAuthored) {
		seedCoverMarginsFromSafety(spec);
	}
	if (spec.slug <= 0.f && !c.marginsAuthored) {
		spec.slug = convertCoverMeasure(5.f, CoverUnit::Mm, spec.unit);
	}
	spec.hingeMode = static_cast<HingeMode>(c.hingeMode);
	spec.wrapMode = static_cast<WrapMode>(c.wrapMode);
	spec.bindMode = static_cast<BindMode>(c.bindMode);
	spec.foldMode = static_cast<FoldMode>(c.foldMode);
	spec.buildMode = static_cast<CoverBuildMode>(c.buildMode);
	return true;
}

bool tagged(MEcs& ecs, const char* tag) {
	for (auto e : ecs.view<ecs::CRelationship>()) {
		if (entityHasTag(ecs, e, tag)) {
			return true;
		}
	}
	return false;
}

void destroyTag(MEcs& ecs, const char* tag) {
	std::vector<entt::entity> dead;
	for (auto e : ecs.view<ecs::CRelationship>()) {
		if (entityHasTag(ecs, e, tag)) {
			dead.push_back(e);
		}
	}
	for (auto e : dead) {
		ecs.destroyEntity(e);
	}
}

entt::entity registrationLayer(MEcs& ecs) {
	return createDocumentLayer(ecs, "Registration", nextDocumentLayerOrder(ecs), 0.45f, 0.28f,
							   0.22f);
}

entt::entity placeTaggedText(MEcs& ecs, entt::entity page, entt::entity layer, float x, float y,
							 const std::string& text, float fontSize, const char* tag,
							 entt::entity font) {
	auto e = ecs.createEntity(tag);
	ecs::CText t;
	t.text = text;
	t.fontSize = fontSize;
	t.rgba = {0.12f, 0.12f, 0.14f, 1.f};
	t.font = font;
	ecs.addComponent(e, t);
	ecs::CTransform xf;
	xf.position = {x, y, 0.f};
	ecs.addComponent(e, xf);
	ecs.addComponent(e, ecs::CRelationship{page});
	assignDocumentLayer(ecs, e, layer);
	tagEntity(ecs, e, tag);
	return e;
}

float itemOriginX(MEcs& ecs, entt::entity e) {
	if (!ecs.hasComponent<ecs::CTransform>(e)) {
		return 0.f;
	}
	return ecs.getComponent<ecs::CTransform>(e).position.x;
}

void shiftPastSpine(MEcs& ecs, entt::entity page, float spineRight, float delta) {
	if (std::abs(delta) < kEps) {
		return;
	}
	for (auto e : ecs.view<ecs::CRelationship>()) {
		if (ecs.getComponent<ecs::CRelationship>(e).parent != page) {
			continue;
		}
		// Cover marks are rebuilt from the new spine. Other Guides stay and shift.
		if (isCoverChromeItem(ecs, e)) {
			continue;
		}
		if (ecs.hasComponent<ecs::CRectangle>(e) && ecs.hasComponent<ecs::CTransform>(e)) {
			auto& rect = ecs.getComponent<ecs::CRectangle>(e);
			auto& xf = ecs.getComponent<ecs::CTransform>(e);
			const float left = xf.position.x + rect.x;
			const float right = left + rect.width;
			if (left >= spineRight - kEps) {
				xf.position.x += delta;
			} else if (right > spineRight + kEps) {
				rect.width = std::max(spineRight - left, rect.width + delta);
			}
			continue;
		}
		if (ecs.hasComponent<ecs::CPath>(e)) {
			const float ox = itemOriginX(ecs, e);
			auto& path = ecs.getComponent<ecs::CPath>(e);
			for (auto& cmd : path.commands) {
				if (ox + cmd.p.x >= spineRight - kEps) {
					cmd.p.x += delta;
				}
				if (ox + cmd.c1.x >= spineRight - kEps) {
					cmd.c1.x += delta;
				}
				if (ox + cmd.c2.x >= spineRight - kEps) {
					cmd.c2.x += delta;
				}
			}
			continue;
		}
		if (ecs.hasComponent<ecs::CLine>(e)) {
			const float ox = itemOriginX(ecs, e);
			auto& line = ecs.getComponent<ecs::CLine>(e);
			if (ox + line.x1 >= spineRight - kEps) {
				line.x1 += delta;
			}
			if (ox + line.x2 >= spineRight - kEps) {
				line.x2 += delta;
			}
			continue;
		}
		if (ecs.hasComponent<ecs::CTransform>(e) && itemOriginX(ecs, e) >= spineRight - kEps) {
			ecs.getComponent<ecs::CTransform>(e).position.x += delta;
		}
	}
}

void destroyCoverGuideItems(MEcs& ecs) {
	std::vector<entt::entity> dead;
	for (auto e : ecs.view<ecs::CRelationship>()) {
		if (isCoverChromeItem(ecs, e)) {
			dead.push_back(e);
		}
	}
	for (auto e : dead) {
		ecs.destroyEntity(e);
	}
}

CoverUnit unitOf(const ecs::CPage& page) {
	if (page.unit == "in") {
		return CoverUnit::Inch;
	}
	if (page.unit == "pt") {
		return CoverUnit::Pt;
	}
	return CoverUnit::Mm;
}

int isbn13Check(const std::string& d12) {
	int sum = 0;
	for (int i = 0; i < 12; ++i) {
		const int digit = d12[static_cast<size_t>(i)] - '0';
		sum += digit * ((i % 2 == 0) ? 1 : 3);
	}
	return (10 - (sum % 10)) % 10;
}

/// 13 digits, or empty when the check digit is wrong.
std::string normalizeIsbn(const std::string& raw) {
	std::string d;
	d.reserve(raw.size());
	for (unsigned char c : raw) {
		if (c >= '0' && c <= '9') {
			d.push_back(static_cast<char>(c));
		} else if (c == 'x' || c == 'X') {
			d.push_back('X');
		}
	}
	if (d.size() == 10) {
		int sum = 0;
		for (int i = 0; i < 9; ++i) {
			if (d[static_cast<size_t>(i)] < '0' || d[static_cast<size_t>(i)] > '9') {
				return {};
			}
			sum += (d[static_cast<size_t>(i)] - '0') * (10 - i);
		}
		const char last = d[9];
		const int check = (last == 'X') ? 10 : (last - '0');
		if ((11 - (sum % 11)) % 11 != check) {
			return {};
		}
		std::string isbn = "978" + d.substr(0, 9);
		isbn.push_back(static_cast<char>('0' + isbn13Check(isbn)));
		return isbn;
	}
	if (d.size() == 13) {
		for (char c : d) {
			if (c < '0' || c > '9') {
				return {};
			}
		}
		if (isbn13Check(d) != (d[12] - '0')) {
			return {};
		}
		return d;
	}
	return {};
}

void addRect(ecs::CPath& path, float x, float y, float w, float h) {
	using Cmd = ecs::CPath::Cmd;
	ecs::CPath::Command cmd;
	cmd.type = Cmd::MoveTo;
	cmd.p = {x, y};
	path.commands.push_back(cmd);
	cmd.type = Cmd::LineTo;
	cmd.p = {x + w, y};
	path.commands.push_back(cmd);
	cmd.p = {x + w, y + h};
	path.commands.push_back(cmd);
	cmd.p = {x, y + h};
	path.commands.push_back(cmd);
	cmd.type = Cmd::Close;
	path.commands.push_back(cmd);
}

entt::entity placePath(MEcs& ecs, entt::entity page, entt::entity layer, ecs::CPath path,
					   const glm::vec4& fill, bool stroke, const char* tag) {
	auto e = ecs.createEntity(tag);
	ecs.addComponent(e, std::move(path));
	ecs::CDrawStyle style;
	style.hasFill = fill.a > 0.f;
	style.setFillColor(fill.r, fill.g, fill.b, fill.a);
	style.hasStroke = stroke;
	style.setStrokeColor(0.15f, 0.15f, 0.16f, 1.f);
	style.strokeWidth = 0.4f;
	ecs.addComponent(e, style);
	ecs.addComponent(e, ecs::CTransform{});
	ecs.addComponent(e, ecs::CRelationship{page});
	assignDocumentLayer(ecs, e, layer);
	tagEntity(ecs, e, tag);
	return e;
}

/// EAN-13 modules. Empty when @p isbn is not 13 digits.
std::string ean13Modules(const std::string& isbn) {
	static const char* L[] = {"0001101", "0011001", "0010011", "0111101", "0100011",
							  "0110001", "0101111", "0111011", "0110111", "0001011"};
	static const char* G[] = {"0100111", "0110011", "0011011", "0100001", "0011101",
							  "0111001", "0000101", "0010001", "0001001", "0010111"};
	static const char* R[] = {"1110010", "1100110", "1101100", "1000010", "1011100",
							  "1001110", "1010000", "1000100", "1001000", "1110100"};
	static const char* parity[] = {"LLLLLL", "LLGLGG", "LLGGLG", "LLGGGL", "LGLLGG",
								   "LGGLLG", "LGGGLL", "LGLGLG", "LGLGGL", "LGGLGL"};
	if (isbn.size() != 13) {
		return {};
	}
	const char* par = parity[isbn[0] - '0'];
	std::string bits = "101";
	for (int i = 0; i < 6; ++i) {
		const int d = isbn[static_cast<size_t>(i + 1)] - '0';
		bits += (par[i] == 'G') ? G[d] : L[d];
	}
	bits += "01010";
	for (int i = 0; i < 6; ++i) {
		bits += R[isbn[static_cast<size_t>(i + 7)] - '0'];
	}
	bits += "101";
	return bits;
}

struct BarcodeBox {
	entt::entity page{entt::null};
	float x0 = 0.f;
	float y0 = 0.f;
	float w = 0.f;
	float h = 0.f;
	CoverUnit unit = CoverUnit::Mm;
};

BarcodeBox barcodeBox(MEcs& ecs, entt::entity preferPage) {
	BarcodeBox box;
	CoverSpec spec;
	const bool have = loadCoverSpec(ecs, spec);
	const CoverResolved resolved = have ? resolveCover(spec) : CoverResolved{};
	auto pages = documentPagesSorted(ecs);
	entt::entity back = entt::null;
	entt::entity cover = entt::null;
	for (auto page : pages) {
		const auto& sheet = ecs.getComponent<ecs::CPage>(page);
		if (sheet.name == "Back") {
			back = page;
		} else if (sheet.name == "Cover") {
			cover = page;
		}
	}
	if (back != entt::null) {
		const auto& sheet = ecs.getComponent<ecs::CPage>(back);
		box.page = back;
		box.unit = have ? spec.unit : unitOf(sheet);
		barcodeKeepOutInPageUnit(box.unit, box.w, box.h);
		const float insetX = have ? std::max(sheet.marginLeft, sheet.marginRight) : sheet.marginLeft;
		const float insetY = have ? std::max(sheet.marginTop, sheet.marginBottom) : sheet.marginLeft;
		box.w = std::min(box.w, std::max(1.f, sheet.width - sheet.marginLeft - sheet.marginRight));
		box.h = std::min(box.h, std::max(1.f, sheet.height - sheet.marginTop - sheet.marginBottom));
		box.x0 = sheet.marginLeft > kEps ? sheet.marginLeft : insetX;
		box.y0 = sheet.height - (sheet.marginBottom > kEps ? sheet.marginBottom : insetY) - box.h;
		return box;
	}
	if (cover != entt::null && resolved.ok) {
		const auto& sheet = ecs.getComponent<ecs::CPage>(cover);
		box.page = cover;
		box.unit = spec.unit;
		for (const auto& panel : resolved.panels) {
			if (panel.label != "Back") {
				continue;
			}
			barcodeKeepOutInPageUnit(box.unit, box.w, box.h);
			const float insetX = resolved.marginCover.outside;
			const float insetY = resolved.marginCover.bottom;
			box.w = std::min(box.w, std::max(1.f, panel.width - resolved.marginCover.outside -
													 resolved.marginCover.inside));
			box.h = std::min(box.h, std::max(1.f, sheet.height - resolved.marginCover.top -
													 resolved.marginCover.bottom));
			box.x0 = panel.x + insetX;
			box.y0 = sheet.height - insetY - box.h;
			return box;
		}
	}
	if (preferPage != entt::null && ecs.hasComponent<ecs::CPage>(preferPage)) {
		const auto& sheet = ecs.getComponent<ecs::CPage>(preferPage);
		box.page = preferPage;
		box.unit = unitOf(sheet);
		barcodeKeepOutInPageUnit(box.unit, box.w, box.h);
		const float safety = std::max(sheet.marginLeft, sheet.bleedLeft);
		box.w = std::min(box.w, std::max(1.f, sheet.width - safety * 2.f));
		box.h = std::min(box.h, std::max(1.f, sheet.height - safety * 2.f));
		box.x0 = safety;
		box.y0 = sheet.height - safety - box.h;
	}
	return box;
}

} // namespace

void rememberCoverDocument(MEcs& ecs, const CoverSpec& spec) {
	const auto proj = coverProject(ecs);
	if (proj == entt::null) {
		return;
	}
	ecs::CCoverDocument doc;
	if (ecs.hasComponent<ecs::CCoverDocument>(proj)) {
		doc = ecs.getComponent<ecs::CCoverDocument>(proj);
	}
	doc.unit = static_cast<int>(spec.unit);
	doc.width = spec.width;
	doc.height = spec.height;
	doc.spine = spec.spine;
	doc.bleed = spec.bleed;
	doc.hinge = spec.hinge;
	doc.wrap = spec.wrap;
	doc.flapOrBind = spec.flapOrBind;
	doc.flap = spec.flap;
	doc.fold = spec.fold;
	doc.safety = spec.marginCover.top;
	doc.slug = spec.slug;
	doc.marginCover = {spec.marginCover.top, spec.marginCover.outside, spec.marginCover.bottom,
					   spec.marginCover.inside};
	doc.marginSpine = {spec.marginSpine.top, spec.marginSpine.outside, spec.marginSpine.bottom,
					   spec.marginSpine.inside};
	doc.marginFlap = {spec.marginFlap.top, spec.marginFlap.outside, spec.marginFlap.bottom,
					  spec.marginFlap.inside};
	doc.marginBind = {spec.marginBind.top, spec.marginBind.outside, spec.marginBind.bottom,
					  spec.marginBind.inside};
	doc.marginsAuthored = true;
	doc.hingeMode = static_cast<int>(spec.hingeMode);
	doc.wrapMode = static_cast<int>(spec.wrapMode);
	doc.bindMode = static_cast<int>(spec.bindMode);
	doc.foldMode = static_cast<int>(spec.foldMode);
	doc.buildMode = static_cast<int>(spec.buildMode);
	if (ecs.hasComponent<ecs::CCoverDocument>(proj)) {
		ecs.getComponent<ecs::CCoverDocument>(proj) = doc;
	} else {
		ecs.addComponent(proj, doc);
	}
}

std::string correctCoverSpine(MEcs& ecs, float newSpine, const std::string& fontPath) {
	CoverSpec spec;
	if (!loadCoverSpec(ecs, spec)) {
		return "This document was not built with New Cover.";
	}
	if (newSpine <= kEps) {
		return "Spine width has to be greater than zero.";
	}
	const CoverResolved before = resolveCover(spec);
	if (!before.ok) {
		return before.error.empty() ? "Could not read the cover." : before.error;
	}
	spec.spine = newSpine;
	const CoverResolved after = resolveCover(spec);
	if (!after.ok) {
		return after.error.empty() ? "That spine does not resolve." : after.error;
	}
	if (before.panels.size() != after.panels.size()) {
		return "That spine changes the panel count. Build the cover again.";
	}
	float spineRight = 0.f;
	bool hadSpine = false;
	for (const auto& panel : before.panels) {
		if (panel.label == "Spine") {
			spineRight = panel.x + panel.width;
			hadSpine = true;
		}
	}
	if (!hadSpine) {
		return "This cover has no spine panel. Build it again with a spine.";
	}
	const float delta = after.spine - before.spine;
	const bool refreshSlug = tagged(ecs, "cover-slug");
	if (spec.buildMode == CoverBuildMode::Spread) {
		bool found = false;
		for (auto page : documentPagesSorted(ecs)) {
			auto& sheet = ecs.getComponent<ecs::CPage>(page);
			if (sheet.name == "Spine") {
				sheet.width = after.spine;
				found = true;
			}
		}
		for (auto e : ecs.view<ecs::CLayoutMaster, ecs::CPage>()) {
			if (ecs.getComponent<ecs::CLayoutMaster>(e).side == 4) {
				ecs.getComponent<ecs::CPage>(e).width = after.spine;
			}
		}
		if (!found) {
			return "Could not find the Spine page.";
		}
	} else {
		auto pages = documentPagesSorted(ecs);
		if (pages.empty()) {
			return "The cover has no page.";
		}
		entt::entity sheet = pages.front();
		for (auto page : pages) {
			if (ecs.getComponent<ecs::CPage>(page).name == "Cover") {
				sheet = page;
			}
		}
		ecs.getComponent<ecs::CPage>(sheet).width = after.sheetWidth;
		destroyCoverGuideItems(ecs);
		shiftPastSpine(ecs, sheet, spineRight, delta);
		decorateFlatGuides(ecs, sheet, ensureGuidesLayer(ecs), after, ensureFont(ecs, fontPath));
	}
	rememberCoverDocument(ecs, spec);
	if (refreshSlug) {
		const auto proj = coverProject(ecs);
		const auto& doc = ecs.getComponent<ecs::CCoverDocument>(proj);
		return placeCoverSlug(ecs, doc.finish, doc.profile, fontPath);
	}
	return {};
}

std::string placeCoverSlug(MEcs& ecs, const std::string& finish, const std::string& profile,
						   const std::string& fontPath, const std::string& customText) {
	auto pages = documentPagesSorted(ecs);
	if (pages.empty()) {
		return "Open a document with at least one page first.";
	}

	CoverUnit unit = CoverUnit::Mm;
	float pageW = 0.f;
	float pageH = 0.f;
	float spineW = 0.f;
	float bleed = 0.f;
	float sheetW = 0.f;
	float sheetH = 0.f;
	bool hasSpine = false;

	CoverSpec spec;
	if (loadCoverSpec(ecs, spec)) {
		const CoverResolved resolved = resolveCover(spec);
		if (!resolved.ok) {
			return resolved.error.empty() ? "Could not read the cover." : resolved.error;
		}
		const auto proj = coverProject(ecs);
		auto& doc = ecs.getComponent<ecs::CCoverDocument>(proj);
		doc.finish = finish;
		doc.profile = profile;
		unit = spec.unit;
		pageW = resolved.pageWidth;
		pageH = resolved.pageHeight;
		spineW = resolved.spine;
		bleed = resolved.bleed;
		sheetW = resolved.sheetWidth;
		sheetH = resolved.sheetHeight;
		hasSpine = true;
	} else {
		const auto& first = ecs.getComponent<ecs::CPage>(pages.front());
		if (first.unit == "in") {
			unit = CoverUnit::Inch;
		} else if (first.unit == "pt") {
			unit = CoverUnit::Pt;
		} else {
			unit = CoverUnit::Mm;
		}
		pageW = first.width;
		pageH = first.height;
		bleed = std::max({first.bleedTop, first.bleedRight, first.bleedBottom, first.bleedLeft});
		sheetW = first.width;
		sheetH = first.height;
		const auto spreads = documentSpreads(ecs);
		if (!spreads.empty() && spreads.front().size() >= 2) {
			sheetW = 0.f;
			sheetH = 0.f;
			for (auto pe : spreads.front()) {
				const auto& p = ecs.getComponent<ecs::CPage>(pe);
				sheetW += p.width;
				sheetH = std::max(sheetH, p.height);
				if (p.name == "Spine") {
					spineW = p.width;
					hasSpine = true;
				}
			}
		}
	}

	const float pt = (unit == CoverUnit::Mm) ? (25.4f / 72.f)
					 : (unit == CoverUnit::Pt) ? 1.f
											   : (1.f / 72.f);
	const float slugH = std::max(convertCoverMeasure(8.f, CoverUnit::Mm, unit), 20.f * pt);
	float slug5 = convertCoverMeasure(5.f, CoverUnit::Mm, unit);
	CoverSpec slugSpec;
	if (loadCoverSpec(ecs, slugSpec) && slugSpec.slug > 0.f) {
		slug5 = slugSpec.slug;
	}
	for (auto page : pages) {
		auto& sheet = ecs.getComponent<ecs::CPage>(page);
		const bool missing = sheet.slugTop <= 0.f && sheet.slugRight <= 0.f &&
							 sheet.slugBottom <= 0.f && sheet.slugLeft <= 0.f;
		if (missing) {
			sheet.slugTop = sheet.slugRight = sheet.slugBottom = sheet.slugLeft = slug5;
		}
		sheet.slugBottom = std::max(sheet.slugBottom, slugH);
	}
	destroyTag(ecs, "cover-slug");
	const auto& host = ecs.getComponent<ecs::CPage>(pages.front());
	char line[320];
	const char* u = unitSuffix(unit);
	if (hasSpine) {
		if (unit == CoverUnit::Inch) {
			std::snprintf(line, sizeof(line),
						  "Trim %.3f x %.3f %s   Spine %.3f %s   Bleed %.3f %s   Sheet %.3f x %.3f %s",
						  pageW, pageH, u, spineW, u, bleed, u, sheetW, sheetH, u);
		} else {
			std::snprintf(line, sizeof(line),
						  "Trim %.1f x %.1f %s   Spine %.1f %s   Bleed %.1f %s   Sheet %.1f x %.1f %s",
						  pageW, pageH, u, spineW, u, bleed, u, sheetW, sheetH, u);
		}
	} else {
		if (unit == CoverUnit::Inch) {
			std::snprintf(line, sizeof(line),
						  "Trim %.3f x %.3f %s   Bleed %.3f %s   Sheet %.3f x %.3f %s",
						  pageW, pageH, u, bleed, u, sheetW, sheetH, u);
		} else {
			std::snprintf(line, sizeof(line),
						  "Trim %.1f x %.1f %s   Bleed %.1f %s   Sheet %.1f x %.1f %s",
						  pageW, pageH, u, bleed, u, sheetW, sheetH, u);
		}
	}
	std::string text = line;
	if (!finish.empty()) {
		text += "   Finish: " + finish;
	}
	if (!profile.empty()) {
		text += "   Profile: " + profile;
	}
	if (!customText.empty()) {
		std::string note = customText;
		for (char& ch : note) {
			if (ch == '\r' || ch == '\n') {
				ch = ' ';
			}
		}
		const size_t first = note.find_first_not_of(" \t");
		if (first != std::string::npos) {
			const size_t last = note.find_last_not_of(" \t");
			text += "   " + note.substr(first, last - first + 1);
		}
	}
	const auto layer = registrationLayer(ecs);
	// CText y is the baseline: drop 8 pt into the slug band below the bottom bleed edge,
	// indented 12 pt right of left trim so it clears the bottom-left vertical crop mark.
	placeTaggedText(ecs, pages.front(), layer, 12.f * pt, host.height + host.bleedBottom + 8.f * pt,
					text, 7.f * pt, "cover-slug", ensureFont(ecs, fontPath));
	return {};
}

std::string placeIsbnBarcode(MEcs& ecs, const std::string& isbn, const std::string& fontPath,
							 entt::entity preferPage) {
	const std::string digits = normalizeIsbn(isbn);
	if (digits.empty()) {
		return "That ISBN check digit is wrong. Use 10 or 13 digits.";
	}
	const std::string bits = ean13Modules(digits);
	if (bits.size() != 95) {
		return "Could not encode that ISBN.";
	}
	const BarcodeBox box = barcodeBox(ecs, preferPage);
	if (box.page == entt::null || box.w < kEps || box.h < kEps) {
		return "Open a page to place the barcode on.";
	}
	destroyTag(ecs, "cover-barcode");
	const auto layer = registrationLayer(ecs);
	const float quiet = 9.f;
	const float modules = static_cast<float>(bits.size()) + quiet * 2.f;
	const float moduleW = box.w / modules;
	const float barH = box.h * 0.72f;
	const float xBars = box.x0 + quiet * moduleW;

	ecs::CPath paper;
	addRect(paper, box.x0, box.y0, box.w, box.h);
	placePath(ecs, box.page, layer, std::move(paper), {1.f, 1.f, 1.f, 1.f}, false, "cover-barcode");

	ecs::CPath bars;
	size_t i = 0;
	while (i < bits.size()) {
		if (bits[i] != '1') {
			++i;
			continue;
		}
		const size_t start = i;
		while (i < bits.size() && bits[i] == '1') {
			++i;
		}
		const float x = xBars + static_cast<float>(start) * moduleW;
		const float w = static_cast<float>(i - start) * moduleW;
		const bool guard = start < 3 || (start >= 45 && start < 50) || start >= 92;
		const float h = guard ? barH + box.h * 0.08f : barH;
		addRect(bars, x, box.y0, w, h);
	}
	placePath(ecs, box.page, layer, std::move(bars), {0.f, 0.f, 0.f, 1.f}, false, "cover-barcode");

	const float pt = (box.unit == CoverUnit::Mm)   ? (25.4f / 72.f)
					 : (box.unit == CoverUnit::Pt) ? 1.f
												   : (1.f / 72.f);
	placeTaggedText(ecs, box.page, layer, xBars, box.y0 + barH + pt, digits, 8.f * pt,
					"cover-barcode", ensureFont(ecs, fontPath));

	if (const auto proj = coverProject(ecs);
		proj != entt::null && ecs.hasComponent<ecs::CCoverDocument>(proj)) {
		ecs.getComponent<ecs::CCoverDocument>(proj).isbn = digits;
	}
	return {};
}

CoverBuildResult buildEndpapers(MEcs& ecs, float width, float height, float bleed, CoverUnit unit,
								const std::string& fontPath) {
	CoverBuildResult result;
	if (width <= kEps || height <= kEps) {
		result.error = "Endpaper width and height have to be greater than zero.";
		return result;
	}
	bleed = std::max(0.f, bleed);
	auto project = ecs.createEntity("project");
	ecs::CProject meta;
	meta.title = "Endpapers";
	meta.defaultUnit = unitSuffix(unit);
	ecs.addComponent(project, meta);
	ecs::CLayoutFacing facing;
	facing.enabled = true;
	facing.binding = 0;
	ecs.addComponent(project, facing);

	const char* names[] = {"Front stuckdown", "Front endpaper", "Back endpaper", "Back stuckdown"};
	std::vector<entt::entity> pages;
	for (int i = 0; i < 4; ++i) {
		auto page = ecs.createEntity(std::string("page-") + std::to_string(i));
		ecs::CPage sheet;
		sheet.name = names[i];
		sheet.index = i;
		sheet.unit = meta.defaultUnit;
		sheet.width = width;
		sheet.height = height;
		sheet.bleedTop = sheet.bleedRight = sheet.bleedBottom = sheet.bleedLeft = bleed;
		ecs.addComponent(page, sheet);
		pages.push_back(page);
	}
	const auto font = ensureFont(ecs, fontPath);
	const auto art = createDocumentLayer(ecs, "Art", 1, 0.25f, 0.45f, 0.7f);
	const float pt = (unit == CoverUnit::Mm)   ? (25.4f / 72.f)
					 : (unit == CoverUnit::Pt) ? 1.f
											   : (1.f / 72.f);
	for (int i : {1, 2}) {
		ecs::CPath frame;
		addRect(frame, -bleed, -bleed, width + bleed * 2.f, height + bleed * 2.f);
		placePath(ecs, pages[static_cast<size_t>(i)], art, std::move(frame), {0.f, 0.f, 0.f, 0.f},
				  true, "endpaper");
		placeTaggedText(ecs, pages[static_cast<size_t>(i)], art, width * 0.08f, height * 0.08f,
						"Endpaper", 11.f * pt, "endpaper", font);
	}
	for (int i : {0, 3}) {
		placeTaggedText(ecs, pages[static_cast<size_t>(i)], art, width * 0.28f, height * 0.46f,
						"< Stuckdown >", 12.f * pt, "endpaper", font);
	}
	result.ok = true;
	result.pages = 4;
	result.panels = 4;
	result.sheetWidth = width;
	result.sheetHeight = height;
	result.unit = meta.defaultUnit;
	result.title = meta.title;
	return result;
}

} // namespace layout
} // namespace rigkit
