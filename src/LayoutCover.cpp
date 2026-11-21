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
#include "CDrawStyle.h"
#include "CGuide.h"
#include "CLayout.h"
#include "CLine.h"
#include "CBookBinding.h"
#include "CPage.h"
#include "CProject.h"
#include "CRelationship.h"
#include "CText.h"
#include "CTransform.h"
#include "LayoutLayers.h"
#include "LayoutOps.h"

namespace rigkit {
namespace layout {

namespace {

constexpr float kEps = 1e-4f;

const char *unitSuffix(CoverUnit unit) {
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

void addPanel(std::vector<CoverPanel> &panels, const char *label, float width) {
	if (width <= kEps) {
		return;
	}
	float x = 0.f;
	if (!panels.empty()) {
		x = panels.back().x + panels.back().width;
	}
	panels.push_back({label, x, width});
}

void layoutPanels(CoverResolved &out) {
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
	for (const auto &p : out.panels) {
		out.sheetWidth += p.width;
	}
	out.sheetHeight = out.pageHeight;
}

entt::entity ensureFont(MEcs &ecs, const std::string &path) {
	if (path.empty()) {
		return entt::null;
	}
	for (auto e : ecs.view<ecs::CAssetRef>()) {
		const auto &a = ecs.getComponent<ecs::CAssetRef>(e);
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

void placeText(MEcs &ecs, entt::entity page, entt::entity layer, float x, float y,
			   const std::string &text, float fontSize, const glm::vec4 &rgba,
			   entt::entity font) {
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
}

void placeLine(MEcs &ecs, entt::entity page, entt::entity layer, float x1, float y1,
			   float x2, float y2, float stroke) {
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
}

/// Snap target companion for a cover mark (CLine is ink; CGuide is what snap reads).
void placeSnapGuide(MEcs &ecs, entt::entity page, entt::entity layer, float position,
					bool vertical, const glm::vec4 &color) {
	auto e = ecs.createEntity("cover-snap-guide");
	ecs::CGuide g;
	g.position = position;
	g.vertical = vertical;
	g.color = color;
	ecs.addComponent(e, g);
	ecs.addComponent(e, ecs::CRelationship{page});
	assignDocumentLayer(ecs, e, layer);
}

/// Conventional barcode keep-out on the Back panel (POD paperback).
/// Size is a host convention (2×1.2 in), not a printer template claim — 7.3 presets
/// will replace these with verified numbers when those land.
void barcodeKeepOutInPageUnit(CoverUnit unit, float &w, float &h) {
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

void seedPageInsets(ecs::CPage &sheet, const CoverResolved &resolved, size_t index,
					size_t count, const std::string &label) {
	const float safety = resolved.safety;
	const float bleed = resolved.bleed;
	sheet.marginTop = sheet.marginBottom = safety;
	sheet.marginLeft = sheet.marginRight = safety;
	sheet.bleedTop = sheet.bleedBottom = bleed;
	sheet.bleedLeft = sheet.bleedRight = bleed;

	const bool first = index == 0;
	const bool last = index + 1 == count;
	const bool spinePanel = label == "Spine";
	const bool bindPanel = label == "Bind";
	// Spine-facing gutters: no safety margin; bleed only on outer faces.
	if (!first && (spinePanel || bindPanel || label == "Front" || label == "Back" ||
				   label == "Flap")) {
		sheet.marginLeft = 0.f;
		sheet.bleedLeft = 0.f;
	}
	if (!last && (spinePanel || bindPanel || label == "Front" || label == "Back" ||
				  label == "Flap")) {
		sheet.marginRight = 0.f;
		sheet.bleedRight = 0.f;
	}
	if (first) {
		sheet.marginLeft = safety;
		sheet.bleedLeft = bleed;
	}
	if (last) {
		sheet.marginRight = safety;
		sheet.bleedRight = bleed;
	}
	if (spinePanel) {
		sheet.marginLeft = sheet.marginRight = 0.f;
		sheet.bleedLeft = sheet.bleedRight = 0.f;
	}
}

entt::entity ensureCoverMaster(MEcs &ecs, int side, const std::string &label,
							   const CoverResolved &resolved, const std::string &unit) {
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
	page.width = (label == "Spine") ? resolved.spine
				 : (label == "Bind") ? resolved.binding
				 : (label == "Flap")	 ? resolved.flap
									 : resolved.pageWidth;
	page.height = resolved.pageHeight;
	page.marginTop = page.marginBottom = resolved.safety;
	page.marginLeft = page.marginRight = resolved.safety;
	page.bleedTop = page.bleedRight = page.bleedBottom = page.bleedLeft = resolved.bleed;
	ecs.addComponent(e, page);
	return e;
}

void decorateFlatGuides(MEcs &ecs, entt::entity page, entt::entity guides,
						const CoverResolved &resolved, entt::entity font) {
	const float pt = (resolved.unit == CoverUnit::Mm)	  ? (25.4f / 72.f)
					 : (resolved.unit == CoverUnit::Pt) ? 1.f
														: (1.f / 72.f);
	const float labelSize = 9.f * pt;
	const float dimSize = 7.f * pt;
	const float stroke = std::max(0.25f * pt, resolved.sheetWidth * 0.0008f);
	const glm::vec4 ink{0.10f, 0.10f, 0.12f, 1.f};
	const glm::vec4 mute{0.32f, 0.32f, 0.36f, 1.f};
	const glm::vec4 panelSnap{0.35f, 0.55f, 0.95f, 1.f};
	const glm::vec4 safeSnap{0.20f, 0.70f, 0.45f, 1.f};
	const glm::vec4 barcodeSnap{0.85f, 0.45f, 0.20f, 1.f};

	for (const auto &panel : resolved.panels) {
		if (panel.x > kEps) {
			placeLine(ecs, page, guides, panel.x, 0.f, panel.x, resolved.sheetHeight,
					  stroke);
			placeSnapGuide(ecs, page, guides, panel.x, true, panelSnap);
		}
		const float labelW =
			static_cast<float>(panel.label.size()) * labelSize * 0.52f;
		const float cx = panel.x + (panel.width - labelW) * 0.5f;
		placeText(ecs, page, guides, std::max(panel.x + dimSize, cx),
				  resolved.safety * 0.35f, panel.label, labelSize, ink, font);

		char dim[64];
		if (resolved.unit == CoverUnit::Inch) {
			std::snprintf(dim, sizeof(dim), "%.3f %s", panel.width,
						  unitSuffix(resolved.unit));
		} else {
			std::snprintf(dim, sizeof(dim), "%.1f %s", panel.width,
						  unitSuffix(resolved.unit));
		}
		const float dimW = static_cast<float>(std::strlen(dim)) * dimSize * 0.50f;
		placeText(ecs, page, guides, panel.x + (panel.width - dimW) * 0.5f,
				  resolved.sheetHeight - resolved.safety * 0.55f, dim, dimSize, mute,
				  font);
	}

	auto guideX = [&](float x, float y0, float y1) {
		if (x > kEps && x < resolved.sheetWidth - kEps) {
			placeLine(ecs, page, guides, x, y0, x, y1, stroke);
			placeSnapGuide(ecs, page, guides, x, true, panelSnap);
		}
	};

	if (resolved.hinge > kEps) {
		for (const auto &panel : resolved.panels) {
			if (panel.label == "Front") {
				guideX(panel.x + resolved.hinge, 0.f, resolved.sheetHeight);
			} else if (panel.label == "Back") {
				guideX(panel.x + panel.width - resolved.hinge, 0.f,
					   resolved.sheetHeight);
			} else if (panel.label == "Bind") {
				if (panel.x < resolved.sheetWidth * 0.5f) {
					guideX(panel.x + panel.width - resolved.hinge, 0.f,
						   resolved.sheetHeight);
				} else {
					guideX(panel.x + resolved.hinge, 0.f, resolved.sheetHeight);
				}
			}
		}
	}

	if (resolved.fold > kEps) {
		for (const auto &panel : resolved.panels) {
			if (panel.label != "Flap") {
				continue;
			}
			if (panel.x < resolved.sheetWidth * 0.5f) {
				guideX(panel.x + panel.width - resolved.fold, 0.f,
					   resolved.sheetHeight);
			} else {
				guideX(panel.x + resolved.fold, 0.f, resolved.sheetHeight);
			}
		}
	}

	// Safe area: inset by safety from trim (margins already snap; these mark the box).
	if (resolved.safety > kEps) {
		const float s = resolved.safety;
		placeSnapGuide(ecs, page, guides, s, true, safeSnap);
		placeSnapGuide(ecs, page, guides, resolved.sheetWidth - s, true, safeSnap);
		placeSnapGuide(ecs, page, guides, s, false, safeSnap);
		placeSnapGuide(ecs, page, guides, resolved.sheetHeight - s, false, safeSnap);
		placeLine(ecs, page, guides, s, s, resolved.sheetWidth - s, s, stroke * 0.75f);
		placeLine(ecs, page, guides, s, resolved.sheetHeight - s, resolved.sheetWidth - s,
				  resolved.sheetHeight - s, stroke * 0.75f);
		placeLine(ecs, page, guides, s, s, s, resolved.sheetHeight - s, stroke * 0.75f);
		placeLine(ecs, page, guides, resolved.sheetWidth - s, s, resolved.sheetWidth - s,
				  resolved.sheetHeight - s, stroke * 0.75f);
	}

	// Barcode keep-out on Back (bottom, away from spine).
	for (const auto &panel : resolved.panels) {
		if (panel.label != "Back") {
			continue;
		}
		float bw = 0.f;
		float bh = 0.f;
		barcodeKeepOutInPageUnit(resolved.unit, bw, bh);
		bw = std::min(bw, std::max(0.f, panel.width - resolved.safety * 2.f));
		bh = std::min(bh, std::max(0.f, resolved.sheetHeight - resolved.safety * 2.f));
		const float x0 = panel.x + resolved.safety;
		const float x1 = x0 + bw;
		const float y1 = resolved.sheetHeight - resolved.safety;
		const float y0 = y1 - bh;
		placeLine(ecs, page, guides, x0, y0, x1, y0, stroke);
		placeLine(ecs, page, guides, x0, y1, x1, y1, stroke);
		placeLine(ecs, page, guides, x0, y0, x0, y1, stroke);
		placeLine(ecs, page, guides, x1, y0, x1, y1, stroke);
		placeSnapGuide(ecs, page, guides, x0, true, barcodeSnap);
		placeSnapGuide(ecs, page, guides, x1, true, barcodeSnap);
		placeSnapGuide(ecs, page, guides, y0, false, barcodeSnap);
		placeSnapGuide(ecs, page, guides, y1, false, barcodeSnap);
		placeText(ecs, page, guides, x0 + dimSize, y0 + dimSize, "Barcode", dimSize,
				  mute, font);
		break;
	}
}

void decorateSpreadGuides(MEcs &ecs, const CoverResolved &resolved, entt::entity font) {
	(void)font;
	auto guides =
		createDocumentLayer(ecs, "Cover Guides", 0, 0.55f, 0.45f, 0.70f);
	tagEntity(ecs, guides, "guide");
	const glm::vec4 safeSnap{0.20f, 0.70f, 0.45f, 1.f};
	const glm::vec4 barcodeSnap{0.85f, 0.45f, 0.20f, 1.f};
	const float pt = (resolved.unit == CoverUnit::Mm)	  ? (25.4f / 72.f)
					 : (resolved.unit == CoverUnit::Pt) ? 1.f
														: (1.f / 72.f);
	const float stroke = std::max(0.25f * pt, resolved.pageWidth * 0.001f);

	auto pages = documentPagesSorted(ecs);
	for (auto page : pages) {
		if (!ecs.hasComponent<ecs::CPage>(page)) {
			continue;
		}
		const auto &sheet = ecs.getComponent<ecs::CPage>(page);
		if (resolved.safety > kEps) {
			const float s = resolved.safety;
			placeSnapGuide(ecs, page, guides, s, true, safeSnap);
			placeSnapGuide(ecs, page, guides, sheet.width - s, true, safeSnap);
			placeSnapGuide(ecs, page, guides, s, false, safeSnap);
			placeSnapGuide(ecs, page, guides, sheet.height - s, false, safeSnap);
		}
		if (sheet.name != "Back") {
			continue;
		}
		float bw = 0.f;
		float bh = 0.f;
		barcodeKeepOutInPageUnit(resolved.unit, bw, bh);
		bw = std::min(bw, std::max(0.f, sheet.width - resolved.safety * 2.f));
		bh = std::min(bh, std::max(0.f, sheet.height - resolved.safety * 2.f));
		const float x0 = resolved.safety;
		const float x1 = x0 + bw;
		const float y1 = sheet.height - resolved.safety;
		const float y0 = y1 - bh;
		placeLine(ecs, page, guides, x0, y0, x1, y0, stroke);
		placeLine(ecs, page, guides, x0, y1, x1, y1, stroke);
		placeLine(ecs, page, guides, x0, y0, x0, y1, stroke);
		placeLine(ecs, page, guides, x1, y0, x1, y1, stroke);
		placeSnapGuide(ecs, page, guides, x0, true, barcodeSnap);
		placeSnapGuide(ecs, page, guides, x1, true, barcodeSnap);
		placeSnapGuide(ecs, page, guides, y0, false, barcodeSnap);
		placeSnapGuide(ecs, page, guides, y1, false, barcodeSnap);
	}
}

CoverBuildResult buildFlat(MEcs &ecs, const CoverSpec &spec, const CoverResolved &resolved,
						   const std::string &fontPath) {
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
	sheet.marginTop = sheet.marginBottom = resolved.safety;
	sheet.marginLeft = sheet.marginRight = resolved.safety;
	sheet.bleedTop = sheet.bleedRight = sheet.bleedBottom = sheet.bleedLeft =
		resolved.bleed;
	ecs.addComponent(page, sheet);

	const auto font = ensureFont(ecs, fontPath);
	auto guides =
		createDocumentLayer(ecs, "Cover Guides", 0, 0.55f, 0.45f, 0.70f);
	tagEntity(ecs, guides, "guide");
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

CoverBuildResult buildSpread(MEcs &ecs, const CoverSpec &spec,
							 const CoverResolved &resolved, const std::string &fontPath) {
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
		const auto &panel = resolved.panels[i];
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
		seedPageInsets(sheet, resolved, i, count, panel.label);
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

bool expectPanels(const CoverResolved &r, const std::vector<std::string> &labels,
				  const std::vector<float> &widths, float sheetW, float sheetH,
				  std::string &fail, const char *name) {
	if (!r.ok) {
		fail = std::string(name) + ": resolve failed: " + r.error;
		return false;
	}
	if (r.panels.size() != labels.size()) {
		fail = std::string(name) + ": expected " + std::to_string(labels.size()) +
			   " panels, got " + std::to_string(r.panels.size());
		return false;
	}
	for (size_t i = 0; i < labels.size(); ++i) {
		if (r.panels[i].label != labels[i] ||
			std::abs(r.panels[i].width - widths[i]) > 0.02f) {
			fail = std::string(name) + ": panel " + std::to_string(i) + " mismatch";
			return false;
		}
	}
	if (std::abs(r.sheetWidth - sheetW) > 0.02f ||
		std::abs(r.sheetHeight - sheetH) > 0.02f) {
		fail = std::string(name) + ": sheet size mismatch";
		return false;
	}
	return true;
}

} // namespace

int coverMasterSideForLabel(const std::string &label) {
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

const char *coverUnitName(CoverUnit unit) { return unitSuffix(unit); }

float convertCoverMeasure(float value, CoverUnit from, CoverUnit to) {
	if (from == to) {
		return value;
	}
	return fromMm(toMm(value, from), to);
}

float computedSpine(unsigned pageCount, const ecs::CBookBinding& binding, CoverUnit outUnit) {
	const CoverUnit from = (binding.caliperUnit == ecs::BookCaliperUnit::In) ? CoverUnit::Inch
																			: CoverUnit::Mm;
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
	const CoverUnit from = (binding.caliperUnit == ecs::BookCaliperUnit::In) ? CoverUnit::Inch
																			: CoverUnit::Mm;
	auto toSpec = [&](float v) { return convertCoverMeasure(v, from, spec.unit); };
	spec.spine = computedSpine(pageCount, binding, spec.unit);
	spec.hinge = toSpec(binding.hinge);
	spec.wrap = toSpec(binding.wrap);
	spec.flap = toSpec(binding.flap);
	spec.fold = toSpec(binding.fold);
}

void applyCoverPreset(CoverSpec &spec, int preset) {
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
	layoutPanels(out);
	if (out.sheetWidth <= kEps) {
		out.error = "Sheet width resolved to zero";
		return out;
	}
	out.ok = true;
	return out;
}

CoverBuildResult buildCover(MEcs &ecs, const CoverSpec &spec,
							const std::string &fontPath) {
	CoverBuildResult result;
	const CoverResolved resolved = resolveCover(spec);
	if (!resolved.ok) {
		result.error =
			resolved.error.empty() ? "Could not resolve cover" : resolved.error;
		return result;
	}

	result = (spec.buildMode == CoverBuildMode::Spread)
				 ? buildSpread(ecs, spec, resolved, fontPath)
				 : buildFlat(ecs, spec, resolved, fontPath);
	if (result.ok) {
		spdlog::info("cover '{}' {}: {:.2f} x {:.2f} {} ({} panels, {} pages)",
					 result.title,
					 result.mode == CoverBuildMode::Spread ? "spread" : "flat",
					 result.sheetWidth, result.sheetHeight, result.unit, result.panels,
					 result.pages);
	}
	return result;
}

void convertCoverSpec(CoverSpec &spec, CoverUnit to) {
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
	spec.unit = to;
}

bool coverResolveGoldens(std::string &fail) {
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
		if (!expectPanels(r, {"Back", "Spine", "Front"}, {129.f, 12.f, 129.f}, 270.f,
						  198.f, fail, "B-format")) {
			return false;
		}
	}
	{
		CoverSpec s;
		applyCoverPreset(s, 1);
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Back", "Spine", "Front"}, {5.5f, 0.5f, 5.5f}, 11.5f, 8.5f,
						  fail, "Trade")) {
			return false;
		}
	}
	{
		CoverSpec s;
		applyCoverPreset(s, 2);
		const auto r = resolveCover(s);
		if (!expectPanels(r, {"Flap", "Back", "Spine", "Front", "Flap"},
						  {3.25f, 5.5f, 0.75f, 5.5f, 3.25f}, 18.25f, 8.5f, fail,
						  "Jacket")) {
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
		if (!expectPanels(r, {"Back", "Spine", "Front"}, {5.5f, 0.75f, 5.5f}, 11.75f,
						  8.5f, fail, "Hardcover")) {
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
						  {112.f, 8.f, 10.f, 8.f, 112.f}, 250.f, 200.f, fail,
						  "QB-excl")) {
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
						  {30.f, 120.f, 10.f, 120.f, 30.f}, 310.f, 200.f, fail,
						  "flaps+spine")) {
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
						  {30.f, 112.f, 8.f, 10.f, 8.f, 112.f, 30.f}, 310.f, 200.f,
						  fail, "QB+flaps")) {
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
		if (!r.ok || std::abs(r.pageWidth - 85.f) > 0.02f ||
			std::abs(r.flap - 15.f) > 0.02f) {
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

} // namespace layout
} // namespace rigkit
