#include "LayoutCover.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

#include "ecs/MEcs.h"
#include "CAssetRef.h"
#include "CDrawStyle.h"
#include "CLine.h"
#include "CPage.h"
#include "CProject.h"
#include "CRelationship.h"
#include "CText.h"
#include "CTransform.h"
#include "LayoutLayers.h"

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

	if (spine) {
		if (bind) {
			addPanel(out.panels, "Back", out.pageWidth);
			addPanel(out.panels, "Bind", out.binding);
			addPanel(out.panels, "Spine", out.spine);
			addPanel(out.panels, "Bind", out.binding);
			addPanel(out.panels, "Front", out.pageWidth);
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

void placeText(MEcs &ecs, entt::entity page, entt::entity layer,
							 float x, float y, const std::string &text, float fontSize,
							 const glm::vec4 &rgba, entt::entity font) {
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

void placeLine(MEcs &ecs, entt::entity page, entt::entity layer,
							 float x1, float y1, float x2, float y2, float stroke) {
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

} // namespace

const char *coverUnitName(CoverUnit unit) { return unitSuffix(unit); }

float convertCoverMeasure(float value, CoverUnit from, CoverUnit to) {
	if (from == to) {
		return value;
	}
	return fromMm(toMm(value, from), to);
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
	default: // B-format paperback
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
	}

	// Faithful CoverBuilder resolveSizes.
	if (spec.wrapMode == WrapMode::FromBleed) {
		if (wrap > bleed + kEps) {
			out.error = "Can't subtract wrap from bleed";
			return out;
		}
		bleed -= wrap;
	} else if (spec.wrapMode == WrapMode::InclBleed) {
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
	const float pt = (resolved.unit == CoverUnit::Mm)   ? (25.4f / 72.f)
									 : (resolved.unit == CoverUnit::Pt) ? 1.f
																											: (1.f / 72.f);
	const float labelSize = 9.f * pt;
	const float dimSize = 7.f * pt;
	const float stroke = std::max(0.25f * pt, resolved.sheetWidth * 0.0008f);
	const glm::vec4 ink{0.10f, 0.10f, 0.12f, 1.f};
	const glm::vec4 mute{0.32f, 0.32f, 0.36f, 1.f};

	// Screen-only panel chrome: POD/Press omit layers tagged `guide`.
	auto guides = createDocumentLayer(ecs, "Cover Guides", 0,
																										0.55f, 0.45f, 0.70f);
	tagEntity(ecs, guides, "guide");

	for (const auto &panel : resolved.panels) {
		if (panel.x > kEps) {
			placeLine(ecs, page, guides, panel.x, 0.f, panel.x, resolved.sheetHeight,
								stroke);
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
							resolved.sheetHeight - resolved.safety * 0.55f, dim, dimSize,
							mute, font);
	}

	auto guideX = [&](float x, float y0, float y1) {
		if (x > kEps && x < resolved.sheetWidth - kEps) {
			placeLine(ecs, page, guides, x, y0, x, y1, stroke);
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

	result.ok = true;
	result.panels = static_cast<int>(resolved.panels.size());
	result.sheetWidth = resolved.sheetWidth;
	result.sheetHeight = resolved.sheetHeight;
	result.unit = unitSuffix(resolved.unit);
	result.title = meta.title;
	spdlog::info("cover '{}': {:.2f} x {:.2f} {} ({} panels)",
							 result.title, result.sheetWidth, result.sheetHeight, result.unit,
							 result.panels);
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
	spec.fold = conv(spec.fold);
	spec.safety = conv(spec.safety);
	spec.unit = to;
}

} // namespace layout
} // namespace rigkit
