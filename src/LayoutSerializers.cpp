#include "LayoutSerializers.h"

#include "ecs/AddSerializer.h"
#include "CBookBinding.h"
#include "CBookPublication.h"
#include "CColor.h"
#include "CCoverDocument.h"
#include "CDrawStyle.h"
#include "CLayout.h"
#include "FaceInsets.h"
#include "LayoutCompose.h"
#include "ProjectJson.h"
#include "SerializerHelpers.h"

#include <cmath>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace rigkit {
namespace layout {
namespace {

using detail::enumIndex;
using detail::enumName;
using detail::writeEntity;
using detail::writeIfChanged;
using detail::writeIfNotEmpty;
using project::addSerializer;
using project::entityIdString;
using project::ordered_json;

struct LayoutTag {};

constexpr const char* kMasterSides[] = {"left",	 "right", "single", "back",
										"spine", "front", "flap",	"bind"};
constexpr const char* kAlignments[] = {"left", "center", "right", "justify"};
constexpr const char* kTabAligns[] = {"left", "center", "right", "decimal"};
constexpr const char* kCaseOptions[] = {"none", "upper", "lower", "small-caps"};
constexpr const char* kKerningModes[] = {"off", "metrics"};
constexpr const char* kNumberingStyles[] = {"arabic", "roman", "Roman", "alpha", "Alpha"};
constexpr const char* kSectionSides[] = {"any", "recto", "verso"};
constexpr const char* kVerticalAligns[] = {"top", "center", "bottom"};
constexpr const char* kWrapShapes[] = {"box", "contour", "alpha"};
constexpr const char* kWrapSides[] = {"both", "left", "right", "largest", "toward-spine", "away-from-spine", "jump", "next-column"};
constexpr const char* kWrapAffects[] = {"below", "all"};
constexpr const char* kCaps[] = {"butt", "square", "round"};
constexpr const char* kJoins[] = {"miter", "bevel", "round"};
constexpr const char* kBindingForms[] = {"paperback", "case", "jacket", "saddle"};
constexpr const char* kCaliperUnits[] = {"mm", "in"};
constexpr const char* kProductForms[] = {"hardcover", "paperback", "ebook", "audiobook", "other"};

void syncPaintRgba(entt::registry& reg, entt::entity paint, glm::vec4& out) {
	if (!reg.valid(paint)) {
		return;
	}
	if (reg.all_of<ecs::CColor>(paint)) {
		out = reg.get<ecs::CColor>(paint).rgba;
	} else if (reg.all_of<ecs::CDrawStyle>(paint)) {
		const auto& d = reg.get<ecs::CDrawStyle>(paint);
		out = {d.fillR, d.fillG, d.fillB, d.fillA};
	} else if (reg.all_of<ecs::CPaintFill>(paint)) {
		const auto inner = reg.get<ecs::CPaintFill>(paint).paint;
		if (inner != entt::null && reg.valid(inner) && reg.all_of<ecs::CColor>(inner)) {
			out = reg.get<ecs::CColor>(inner).rgba;
		}
	}
}

template <typename Comp>
void stagePaintRef(entt::registry& reg, entt::entity owner, const ordered_json& j) {
	detail::stageCustomRef<LayoutTag>(
		reg, owner, j, "paint",
		[](entt::registry& r, entt::entity o, entt::entity target, size_t, size_t) {
			if (!r.valid(o) || !r.all_of<Comp>(o)) {
				return;
			}
			auto& s = r.get<Comp>(o);
			s.paint = target;
			syncPaintRgba(r, target, s.rgba);
		});
}

void applyFrameSlot(entt::registry& r, entt::entity o, entt::entity target, size_t index, size_t) {
	if (!r.valid(o) || !r.all_of<ecs::CLayoutFrameChain>(o)) {
		return;
	}
	auto& frames = r.get<ecs::CLayoutFrameChain>(o).frames;
	if (index < frames.size()) {
		frames[index] = target;
	}
}

void applyGrepStyle(entt::registry& r, entt::entity o, entt::entity target, size_t index, size_t) {
	if (!r.valid(o) || !r.all_of<ecs::CLayoutParagraphStyle>(o)) {
		return;
	}
	auto& rules = r.get<ecs::CLayoutParagraphStyle>(o).grepRules;
	if (index < rules.size()) {
		rules[index].style = target;
	}
}

void applyConditionRef(entt::registry& r, entt::entity o, entt::entity target, size_t index,
					   size_t) {
	if (!r.valid(o) || !r.all_of<ecs::CLayoutConditions>(o)) {
		return;
	}
	auto& rules = r.get<ecs::CLayoutConditions>(o).rules;
	if (index < rules.size()) {
		rules[index].ref = target;
	}
}

constexpr const char* kConditionKinds[] = {
	"left-to-left",		 "right-to-right",	"top-to-top",		  "bottom-to-bottom",
	"center-x",			 "center-y",		"fit-width",		  "fit-height",
	"fit-box",			 "fit-grid-cell",	"shrink-to-text-height", "float-top",
	"float-left",		 "below-ref",		"right-of-ref",		  "snap-top-to-baseline"};
constexpr const char* kConditionTargets[] = {"margin", "trim", "bleed", "grid-cell", "sibling"};

bool serializeMaster(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutMaster>(e)) {
		return false;
	}
	const int side = reg.get<ecs::CLayoutMaster>(e).side;
	j["side"] = enumName(side, kMasterSides, "single");
	return true;
}

bool deserializeMaster(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutMaster m;
	m.side = enumIndex(j.value("side", std::string("single")), kMasterSides, 2);
	reg.emplace_or_replace<ecs::CLayoutMaster>(e, m);
	return true;
}

bool serializeAppliedMaster(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutAppliedMaster>(e)) {
		return false;
	}
	writeEntity(j, "master", reg.get<ecs::CLayoutAppliedMaster>(e).master);
	return true;
}

bool deserializeAppliedMaster(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutAppliedMaster a;
	detail::stageRef<LayoutTag, ecs::CLayoutAppliedMaster, &ecs::CLayoutAppliedMaster::master>(
		reg, e, j, "master");
	reg.emplace_or_replace<ecs::CLayoutAppliedMaster>(e, a);
	return true;
}

bool serializeFacing(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutFacing>(e)) {
		return false;
	}
	const auto& f = reg.get<ecs::CLayoutFacing>(e);
	j["enabled"] = f.enabled;
	j["binding"] = (f.binding == 1) ? "right" : "left";
	if (f.allPagesSpread) {
		j["spread"] = "all";
	}
	if (f.startSide == 2) {
		j["startSide"] = "verso";
	} else if (f.startSide == 1) {
		// Absent = recto; omit the default.
	} else if (f.startSide != 0) {
		j["startSide"] = "recto";
	}
	return true;
}

bool deserializeFacing(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutFacing f;
	f.enabled = j.value("enabled", true);
	const std::string b = j.value("binding", std::string("left"));
	f.binding = (b == "right") ? 1 : 0;
	const std::string spread = j.value("spread", std::string("pairs"));
	f.allPagesSpread = (spread == "all");
	const std::string side = j.value("startSide", std::string("recto"));
	f.startSide = (side == "verso") ? 2 : 1;
	reg.emplace_or_replace<ecs::CLayoutFacing>(e, f);
	return true;
}

bool serializeChrome(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutChrome>(e)) {
		return false;
	}
	const auto& c = reg.get<ecs::CLayoutChrome>(e);
	j["runningHead"] = c.runningHead;
	writeIfNotEmpty(j, "runningHeader", c.runningHeader);
	j["pageNumbers"] = c.pageNumbers;
	j["pageOutline"] = c.pageOutline;
	return true;
}

bool deserializeChrome(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutChrome c;
	c.runningHead = j.value("runningHead", false);
	c.runningHeader = j.value("runningHeader", std::string());
	c.pageNumbers = j.value("pageNumbers", true);
	c.pageOutline = j.value("pageOutline", true);
	reg.emplace_or_replace<ecs::CLayoutChrome>(e, std::move(c));
	return true;
}

bool serializeParagraphStyle(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutParagraphStyle>(e)) {
		return false;
	}
	const auto& s = reg.get<ecs::CLayoutParagraphStyle>(e);
	const ecs::CLayoutParagraphStyle def{};
	writeEntity(j, "storyStyle", s.storyStyle);
	writeEntity(j, "basedOn", s.basedOn);
	writeEntity(j, "font", s.font);
	writeEntity(j, "paint", s.paint);
	j["fontSize"] = s.fontSize;
	j["leading"] = s.leading;
	if (const char* name = enumName(s.alignment, kAlignments)) {
		j["alignment"] = name;
	}
	j["spaceBefore"] = s.spaceBefore;
	j["spaceAfter"] = s.spaceAfter;
	j["firstLineIndent"] = s.firstLineIndent;
	writeIfChanged(j, "leftIndent", s.leftIndent, def.leftIndent);
	writeIfChanged(j, "rightIndent", s.rightIndent, def.rightIndent);
	writeIfChanged(j, "tracking", s.tracking, def.tracking);
	writeIfChanged(j, "wordSpacingMin", s.wordSpacingMin, def.wordSpacingMin);
	writeIfChanged(j, "wordSpacingDesired", s.wordSpacingDesired, def.wordSpacingDesired);
	writeIfChanged(j, "wordSpacingMax", s.wordSpacingMax, def.wordSpacingMax);
	writeIfChanged(j, "letterSpacingMin", s.letterSpacingMin, def.letterSpacingMin);
	writeIfChanged(j, "letterSpacingMax", s.letterSpacingMax, def.letterSpacingMax);
	writeIfChanged(j, "opticalMargin", s.opticalMargin, def.opticalMargin);
	if (s.lastLineAlignment != def.lastLineAlignment) {
		if (const char* name = enumName(s.lastLineAlignment, kAlignments)) {
			j["lastLineAlignment"] = name;
		}
	}
	writeIfChanged(j, "keepFirstLines", s.keepFirstLines, def.keepFirstLines);
	writeIfChanged(j, "keepLastLines", s.keepLastLines, def.keepLastLines);
	writeIfChanged(j, "keepLastWords", s.keepLastWords, def.keepLastWords);
	writeIfChanged(j, "hyphenate", s.hyphenate, def.hyphenate);
	writeIfChanged(j, "alignToBaselineGrid", s.alignToBaselineGrid, def.alignToBaselineGrid);
	writeIfChanged(j, "baselineGridFirstLineOnly", s.baselineGridFirstLineOnly,
				   def.baselineGridFirstLineOnly);
	if (!s.grepRules.empty()) {
		auto rules = ordered_json::array();
		for (const auto& r : s.grepRules) {
			ordered_json rule;
			rule["pattern"] = r.pattern;
			if (r.style != entt::null) {
				rule["characterStyle"] = entityIdString(r.style);
			}
			rules.push_back(std::move(rule));
		}
		j["grepStyles"] = std::move(rules);
	}
	if (!s.tabStops.empty()) {
		auto tabs = ordered_json::array();
		for (const auto& t : s.tabStops) {
			ordered_json stop;
			stop["position"] = t.position;
			if (const char* name = enumName(t.alignment, kTabAligns)) {
				stop["align"] = name;
			}
			if (!t.alignOn.empty() && t.alignOn != ".") {
				stop["alignOn"] = t.alignOn;
			}
			writeIfNotEmpty(stop, "leader", t.leader);
			tabs.push_back(std::move(stop));
		}
		j["tabStops"] = std::move(tabs);
	}
	writeIfNotEmpty(j, "importedId", s.importedId);
	return true;
}

bool deserializeParagraphStyle(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutParagraphStyle s;
	detail::stageRef<LayoutTag, ecs::CLayoutParagraphStyle,
					 &ecs::CLayoutParagraphStyle::storyStyle>(reg, e, j, "storyStyle");
	detail::stageRef<LayoutTag, ecs::CLayoutParagraphStyle, &ecs::CLayoutParagraphStyle::basedOn>(
		reg, e, j, "basedOn");
	detail::stageRef<LayoutTag, ecs::CLayoutParagraphStyle, &ecs::CLayoutParagraphStyle::font>(
		reg, e, j, "font");
	stagePaintRef<ecs::CLayoutParagraphStyle>(reg, e, j);
	s.fontSize = j.value("fontSize", s.fontSize);
	s.leading = j.value("leading", s.leading);
	s.spaceBefore = j.value("spaceBefore", s.spaceBefore);
	s.spaceAfter = j.value("spaceAfter", s.spaceAfter);
	s.firstLineIndent = j.value("firstLineIndent", s.firstLineIndent);
	s.leftIndent = j.value("leftIndent", s.leftIndent);
	s.rightIndent = j.value("rightIndent", s.rightIndent);
	s.tracking = j.value("tracking", s.tracking);
	s.wordSpacingMin = j.value("wordSpacingMin", s.wordSpacingMin);
	s.wordSpacingDesired = j.value("wordSpacingDesired", s.wordSpacingDesired);
	s.wordSpacingMax = j.value("wordSpacingMax", s.wordSpacingMax);
	s.letterSpacingMin = j.value("letterSpacingMin", s.letterSpacingMin);
	s.letterSpacingMax = j.value("letterSpacingMax", s.letterSpacingMax);
	s.opticalMargin = j.value("opticalMargin", s.opticalMargin);
	s.keepFirstLines = j.value("keepFirstLines", s.keepFirstLines);
	s.keepLastLines = j.value("keepLastLines", s.keepLastLines);
	s.keepLastWords = j.value("keepLastWords", s.keepLastWords);
	s.hyphenate = j.value("hyphenate", s.hyphenate);
	s.alignToBaselineGrid = j.value("alignToBaselineGrid", s.alignToBaselineGrid);
	s.baselineGridFirstLineOnly = j.value("baselineGridFirstLineOnly", s.baselineGridFirstLineOnly);
	s.lastLineAlignment = enumIndex(j.value("lastLineAlignment", std::string("left")), kAlignments);
	s.alignment = enumIndex(j.value("alignment", std::string("left")), kAlignments);
	if (j.contains("grepStyles") && j["grepStyles"].is_array()) {
		for (const auto& rule : j["grepStyles"]) {
			ecs::SGrepRule r;
			r.pattern = rule.value("pattern", std::string());
			if (r.pattern.empty()) {
				continue;
			}
			if (rule.contains("characterStyle") && rule["characterStyle"].is_string()) {
				detail::stageIndexedRef<LayoutTag>(reg, e,
												   rule["characterStyle"].get<std::string>(),
												   s.grepRules.size(), 0, applyGrepStyle);
			}
			s.grepRules.push_back(std::move(r));
		}
	}
	if (j.contains("tabStops") && j["tabStops"].is_array()) {
		for (const auto& stop : j["tabStops"]) {
			ecs::STabStop t;
			t.position = stop.value("position", 0.f);
			t.alignment = enumIndex(stop.value("align", std::string("left")), kTabAligns);
			t.alignOn = stop.value("alignOn", std::string("."));
			t.leader = stop.value("leader", std::string());
			s.tabStops.push_back(std::move(t));
		}
	}
	s.importedId = j.value("importedId", s.importedId);
	reg.emplace_or_replace<ecs::CLayoutParagraphStyle>(e, std::move(s));
	return true;
}

bool serializeCharacterStyle(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutCharacterStyle>(e)) {
		return false;
	}
	const auto& s = reg.get<ecs::CLayoutCharacterStyle>(e);
	const ecs::CLayoutCharacterStyle def{};
	writeEntity(j, "storyStyle", s.storyStyle);
	writeEntity(j, "basedOn", s.basedOn);
	writeEntity(j, "font", s.font);
	writeEntity(j, "paint", s.paint);
	if (s.fontSize > 0.f) {
		j["fontSize"] = s.fontSize;
	}
	writeIfChanged(j, "italic", s.italic, def.italic);
	writeIfChanged(j, "bold", s.bold, def.bold);
	writeIfChanged(j, "tracking", s.tracking, def.tracking);
	if (s.kerningMode != def.kerningMode) {
		if (const char* name = enumName(s.kerningMode, kKerningModes)) {
			j["kerningMode"] = name;
		}
	}
	writeIfChanged(j, "baselineShift", s.baselineShift, def.baselineShift);
	if (s.caseOption != def.caseOption) {
		if (const char* name = enumName(s.caseOption, kCaseOptions)) {
			j["case"] = name;
		}
	}
	writeIfChanged(j, "underline", s.underline, def.underline);
	writeIfChanged(j, "strikeThrough", s.strikeThrough, def.strikeThrough);
	writeIfNotEmpty(j, "importedId", s.importedId);
	return true;
}

bool deserializeCharacterStyle(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutCharacterStyle s;
	detail::stageRef<LayoutTag, ecs::CLayoutCharacterStyle,
					 &ecs::CLayoutCharacterStyle::storyStyle>(reg, e, j, "storyStyle");
	detail::stageRef<LayoutTag, ecs::CLayoutCharacterStyle, &ecs::CLayoutCharacterStyle::basedOn>(
		reg, e, j, "basedOn");
	detail::stageRef<LayoutTag, ecs::CLayoutCharacterStyle, &ecs::CLayoutCharacterStyle::font>(
		reg, e, j, "font");
	stagePaintRef<ecs::CLayoutCharacterStyle>(reg, e, j);
	s.fontSize = j.value("fontSize", s.fontSize);
	s.italic = j.value("italic", false);
	s.bold = j.value("bold", false);
	s.tracking = j.value("tracking", s.tracking);
	s.baselineShift = j.value("baselineShift", s.baselineShift);
	s.kerningMode = enumIndex(j.value("kerningMode", std::string("metrics")), kKerningModes, 1);
	const std::string cs = j.value("case", std::string("none"));
	if (cs == "smallCaps") {
		// Legacy camel accepted.
		s.caseOption = 3;
	} else {
		s.caseOption = enumIndex(cs, kCaseOptions);
	}
	s.underline = j.value("underline", false);
	s.strikeThrough = j.value("strikeThrough", false);
	s.importedId = j.value("importedId", s.importedId);
	reg.emplace_or_replace<ecs::CLayoutCharacterStyle>(e, std::move(s));
	return true;
}

bool serializeFrameChain(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutFrameChain>(e)) {
		return false;
	}
	const auto& c = reg.get<ecs::CLayoutFrameChain>(e);
	writeEntity(j, "story", c.story);
	writeEntity(j, "master", c.master);
	auto frames = ordered_json::array();
	for (auto f : c.frames) {
		frames.push_back(entityIdString(f));
	}
	if (!frames.empty()) {
		j["frames"] = std::move(frames);
	}
	writeIfChanged(j, "overset", c.overset, false);
	writeIfChanged(j, "fixed", c.fixed, false);
	return true;
}

bool deserializeFrameChain(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutFrameChain c;
	detail::stageRef<LayoutTag, ecs::CLayoutFrameChain, &ecs::CLayoutFrameChain::story>(reg, e, j,
																						"story");
	detail::stageRef<LayoutTag, ecs::CLayoutFrameChain, &ecs::CLayoutFrameChain::master>(reg, e, j,
																						 "master");
	if (j.contains("frames") && j["frames"].is_array()) {
		for (const auto& f : j["frames"]) {
			if (!f.is_string()) {
				continue;
			}
			const size_t slot = c.frames.size();
			c.frames.push_back(entt::null);
			detail::stageIndexedRef<LayoutTag>(reg, e, f.get<std::string>(), slot, 0,
											   applyFrameSlot);
		}
	}
	c.overset = j.value("overset", false);
	c.fixed = j.value("fixed", false);
	reg.emplace_or_replace<ecs::CLayoutFrameChain>(e, std::move(c));
	return true;
}

bool serializeDocumentLayer(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CDocumentLayer>(e)) {
		return false;
	}
	const auto& l = reg.get<ecs::CDocumentLayer>(e);
	j["name"] = l.name;
	j["visible"] = l.visible;
	j["locked"] = l.locked;
	j["order"] = l.order;
	j["rgba"] = ordered_json::array({l.colorR, l.colorG, l.colorB, l.colorA});
	writeIfChanged(j, "printable", l.printable, true);
	writeIfChanged(j, "showGuides", l.showGuides, true);
	writeIfChanged(j, "lockGuides", l.lockGuides, false);
	writeIfChanged(j, "suppressWrapWhenHidden", l.suppressWrapWhenHidden, true);
	return true;
}

bool deserializeDocumentLayer(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CDocumentLayer l;
	if (reg.all_of<ecs::CDocumentLayer>(e)) {
		l = reg.get<ecs::CDocumentLayer>(e);
	}
	l.name = j.value("name", l.name);
	l.visible = j.value("visible", l.visible);
	l.locked = j.value("locked", l.locked);
	l.order = j.value("order", l.order);
	l.printable = j.value("printable", l.printable);
	l.showGuides = j.value("showGuides", l.showGuides);
	l.lockGuides = j.value("lockGuides", l.lockGuides);
	l.suppressWrapWhenHidden = j.value("suppressWrapWhenHidden", l.suppressWrapWhenHidden);
	if (j.contains("rgba") && j["rgba"].is_array() && j["rgba"].size() >= 3) {
		l.colorR = j["rgba"][0].get<float>();
		l.colorG = j["rgba"][1].get<float>();
		l.colorB = j["rgba"][2].get<float>();
		if (j["rgba"].size() >= 4) {
			l.colorA = j["rgba"][3].get<float>();
		}
	}
	reg.emplace_or_replace<ecs::CDocumentLayer>(e, std::move(l));
	return true;
}

bool serializeLayerRef(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayerRef>(e)) {
		return false;
	}
	writeEntity(j, "layer", reg.get<ecs::CLayerRef>(e).layer);
	return true;
}

bool deserializeLayerRef(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayerRef r;
	detail::stageRef<LayoutTag, ecs::CLayerRef, &ecs::CLayerRef::layer>(reg, e, j, "layer");
	reg.emplace_or_replace<ecs::CLayerRef>(e, r);
	return true;
}

bool serializeGrid(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutGrid>(e)) {
		return false;
	}
	const auto& g = reg.get<ecs::CLayoutGrid>(e);
	j["baselineEnabled"] = g.baselineEnabled;
	j["baselineStart"] = g.baselineStart;
	j["baselineIncrement"] = g.baselineIncrement;
	j["baselineViewThreshold"] = g.baselineViewThreshold;
	j["columns"] = g.columns;
	j["gutter"] = g.gutter;
	// Omit defaults so older readers that ignore unknown keys stay clean, and
	// column-only documents stay byte-stable when rows are unused.
	if (g.rows > 1) {
		j["rows"] = g.rows;
	}
	if (g.rows > 1 || std::fabs(g.rowGutter - 12.f) > 1e-4f) {
		j["rowGutter"] = g.rowGutter;
	}
	return true;
}

bool deserializeGrid(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutGrid g;
	g.baselineEnabled = j.value("baselineEnabled", g.baselineEnabled);
	g.baselineStart = j.value("baselineStart", g.baselineStart);
	g.baselineIncrement = j.value("baselineIncrement", g.baselineIncrement);
	g.baselineViewThreshold = j.value("baselineViewThreshold", g.baselineViewThreshold);
	g.columns = j.value("columns", g.columns);
	g.gutter = j.value("gutter", g.gutter);
	g.rows = j.value("rows", g.rows);
	g.rowGutter = j.value("rowGutter", g.rowGutter);
	reg.emplace_or_replace<ecs::CLayoutGrid>(e, g);
	return true;
}

bool serializeConditions(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutConditions>(e)) {
		return false;
	}
	const auto& c = reg.get<ecs::CLayoutConditions>(e);
	if (!c.enabled) {
		j["enabled"] = false;
	}
	writeIfChanged(j, "padTop", c.padTop, 0.f);
	writeIfChanged(j, "padRight", c.padRight, 0.f);
	writeIfChanged(j, "padBottom", c.padBottom, 0.f);
	writeIfChanged(j, "padLeft", c.padLeft, 0.f);
	if (c.rules.empty()) {
		return true;
	}
	ordered_json rules = ordered_json::array();
	for (const auto& r : c.rules) {
		ordered_json rule;
		rule["kind"] = enumName(r.kind, kConditionKinds, "left-to-left");
		if (r.target != 0) {
			rule["target"] = enumName(r.target, kConditionTargets, "margin");
		}
		writeEntity(rule, "ref", r.ref);
		writeIfChanged(rule, "col", r.col, 0);
		writeIfChanged(rule, "row", r.row, 0);
		writeIfChanged(rule, "colSpan", r.colSpan, 1);
		writeIfChanged(rule, "rowSpan", r.rowSpan, 1);
		writeIfChanged(rule, "offset", r.offset, 0.f);
		writeIfChanged(rule, "minValue", r.minValue, 0.f);
		rules.push_back(std::move(rule));
	}
	j["rules"] = std::move(rules);
	return true;
}

bool deserializeConditions(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutConditions c;
	c.enabled = j.value("enabled", true);
	c.padTop = j.value("padTop", 0.f);
	c.padRight = j.value("padRight", 0.f);
	c.padBottom = j.value("padBottom", 0.f);
	c.padLeft = j.value("padLeft", 0.f);
	if (j.contains("rules") && j["rules"].is_array()) {
		size_t index = 0;
		for (const auto& ruleJ : j["rules"]) {
			ecs::SLayoutCondition r;
			r.kind = enumIndex(ruleJ.value("kind", std::string("left-to-left")), kConditionKinds, 0);
			r.target =
				enumIndex(ruleJ.value("target", std::string("margin")), kConditionTargets, 0);
			r.col = ruleJ.value("col", 0);
			r.row = ruleJ.value("row", 0);
			r.colSpan = ruleJ.value("colSpan", 1);
			r.rowSpan = ruleJ.value("rowSpan", 1);
			r.offset = ruleJ.value("offset", 0.f);
			r.minValue = ruleJ.value("minValue", 0.f);
			c.rules.push_back(r);
			detail::stageIndexedRef<LayoutTag>(reg, e, ruleJ.value("ref", std::string()), index, 0,
											   applyConditionRef);
			++index;
		}
	}
	reg.emplace_or_replace<ecs::CLayoutConditions>(e, c);
	return true;
}

bool serializeSection(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutSection>(e)) {
		return false;
	}
	const auto& s = reg.get<ecs::CLayoutSection>(e);
	writeIfNotEmpty(j, "name", s.name);
	if (const char* name = enumName(s.numberingStyle, kNumberingStyles)) {
		j["numberingStyle"] = name;
	}
	j["startAt"] = s.startAt;
	writeIfNotEmpty(j, "prefix", s.prefix);
	if (const char* name = enumName(s.startSide, kSectionSides)) {
		j["startSide"] = name;
	}
	return true;
}

bool deserializeSection(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutSection s;
	s.name = j.value("name", s.name);
	s.startAt = j.value("startAt", s.startAt);
	s.prefix = j.value("prefix", s.prefix);
	s.startSide = enumIndex(j.value("startSide", std::string("any")), kSectionSides);
	s.numberingStyle =
		enumIndex(j.value("numberingStyle", std::string("arabic")), kNumberingStyles);
	reg.emplace_or_replace<ecs::CLayoutSection>(e, std::move(s));
	return true;
}

bool serializeTextFrame(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CTextFrame>(e)) {
		return false;
	}
	const auto& f = reg.get<ecs::CTextFrame>(e);
	j["insetTop"] = f.insetTop;
	j["insetRight"] = f.insetRight;
	j["insetBottom"] = f.insetBottom;
	j["insetLeft"] = f.insetLeft;
	j["columns"] = f.columns;
	j["gutter"] = f.gutter;
	if (const char* name = enumName(f.verticalAlign, kVerticalAligns)) {
		j["verticalAlign"] = name;
	}
	writeIfChanged(j, "overset", f.overset, false);
	writeIfChanged(j, "ignoreWrap", f.ignoreWrap, false);
	return true;
}

bool deserializeTextFrame(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CTextFrame f;
	f.insetTop = j.value("insetTop", f.insetTop);
	f.insetRight = j.value("insetRight", f.insetRight);
	f.insetBottom = j.value("insetBottom", f.insetBottom);
	f.insetLeft = j.value("insetLeft", f.insetLeft);
	f.columns = j.value("columns", f.columns);
	f.gutter = j.value("gutter", f.gutter);
	f.overset = j.value("overset", false);
	f.ignoreWrap = j.value("ignoreWrap", false);
	f.verticalAlign = enumIndex(j.value("verticalAlign", std::string("top")), kVerticalAligns);
	reg.emplace_or_replace<ecs::CTextFrame>(e, f);
	return true;
}

bool serializeTextWrap(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutTextWrap>(e)) {
		return false;
	}
	const ecs::CLayoutTextWrap def;
	const auto& w = reg.get<ecs::CLayoutTextWrap>(e);
	if (w.shape != def.shape) {
		if (const char* name = enumName(w.shape, kWrapShapes)) {
			j["shape"] = name;
		}
	}
	project::FaceInsets offset;
	offset.top = w.offsetTop;
	offset.right = w.offsetRight;
	offset.bottom = w.offsetBottom;
	offset.left = w.offsetLeft;
	project::writeFaceInsets(j, "offset", offset);
	if (w.sides != def.sides) {
		if (const char* name = enumName(w.sides, kWrapSides)) {
			j["sides"] = name;
		}
	}
	writeIfChanged(j, "invert", w.invert, def.invert);
	if (w.affects != def.affects) {
		if (const char* name = enumName(w.affects, kWrapAffects)) {
			j["affects"] = name;
		}
	}
	writeIfChanged(j, "alphaThreshold", w.alphaThreshold, def.alphaThreshold);
	return true;
}

bool deserializeTextWrap(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutTextWrap w;
	w.shape = enumIndex(j.value("shape", std::string("box")), kWrapShapes);
	if (j.contains("offset")) {
		project::FaceInsets offset;
		if (project::expandFaceInsets(j["offset"], offset)) {
			w.offsetTop = offset.top;
			w.offsetRight = offset.right;
			w.offsetBottom = offset.bottom;
			w.offsetLeft = offset.left;
		}
	}
	w.sides = enumIndex(j.value("sides", std::string("both")), kWrapSides);
	w.invert = j.value("invert", false);
	w.affects = enumIndex(j.value("affects", std::string("below")), kWrapAffects);
	w.alphaThreshold = j.value("alphaThreshold", 0.f);
	reg.emplace_or_replace<ecs::CLayoutTextWrap>(e, w);
	return true;
}
bool serializeTableStyle(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutTableStyle>(e)) {
		return false;
	}
	const auto& s = reg.get<ecs::CLayoutTableStyle>(e);
	j["name"] = s.name;
	j["borderStroke"] = s.borderStroke;
	j["cellInset"] = s.cellInset;
	j["cellSize"] = s.cellSize;
	j["cellLeading"] = s.cellLeading;
	// Colours are paint entities (CColor) so exact cmyk / ink survives round-trip.
	writeEntity(j, "borderColor", s.borderColor);
	writeEntity(j, "headerFill", s.headerFill);
	writeEntity(j, "rowStripeFill", s.rowStripeFill);
	writeEntity(j, "cellInk", s.cellInk);
	writeEntity(j, "headerInk", s.headerInk);
	return true;
}

bool deserializeTableStyle(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutTableStyle s;
	s.name = j.value("name", s.name);
	s.borderStroke = j.value("borderStroke", s.borderStroke);
	s.cellInset = j.value("cellInset", s.cellInset);
	s.cellSize = j.value("cellSize", s.cellSize);
	s.cellLeading = j.value("cellLeading", s.cellLeading);
	detail::stageRef<LayoutTag, ecs::CLayoutTableStyle, &ecs::CLayoutTableStyle::borderColor>(
		reg, e, j, "borderColor");
	detail::stageRef<LayoutTag, ecs::CLayoutTableStyle, &ecs::CLayoutTableStyle::headerFill>(
		reg, e, j, "headerFill");
	detail::stageRef<LayoutTag, ecs::CLayoutTableStyle, &ecs::CLayoutTableStyle::rowStripeFill>(
		reg, e, j, "rowStripeFill");
	detail::stageRef<LayoutTag, ecs::CLayoutTableStyle, &ecs::CLayoutTableStyle::cellInk>(
		reg, e, j, "cellInk");
	detail::stageRef<LayoutTag, ecs::CLayoutTableStyle, &ecs::CLayoutTableStyle::headerInk>(
		reg, e, j, "headerInk");
	reg.emplace_or_replace<ecs::CLayoutTableStyle>(e, std::move(s));
	return true;
}

bool serializeObjectStyle(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutObjectStyle>(e)) {
		return false;
	}
	const auto& s = reg.get<ecs::CLayoutObjectStyle>(e);
	const ecs::CLayoutObjectStyle def{};
	j["name"] = s.name;
	writeIfChanged(j, "fill", s.fillOn, def.fillOn);
	if (s.fillR != def.fillR || s.fillG != def.fillG || s.fillB != def.fillB) {
		j["fillRgb"] = {s.fillR, s.fillG, s.fillB};
	}
	writeIfChanged(j, "fillOverprint", s.fillOverprint, def.fillOverprint);
	if (!s.strokeOn) {
		j["stroke"] = false;
	}
	if (s.strokeR != def.strokeR || s.strokeG != def.strokeG || s.strokeB != def.strokeB) {
		j["strokeRgb"] = {s.strokeR, s.strokeG, s.strokeB};
	}
	writeIfChanged(j, "strokeOverprint", s.strokeOverprint, def.strokeOverprint);
	writeIfChanged(j, "strokePt", s.strokePt, def.strokePt);
	if (s.strokeCap >= 1 && s.strokeCap <= 2) {
		j["cap"] = kCaps[s.strokeCap];
	}
	if (s.strokeJoin >= 1 && s.strokeJoin <= 2) {
		j["join"] = kJoins[s.strokeJoin];
	}
	if (s.dashPt > 0.f) {
		j["dashPt"] = s.dashPt;
		if (s.gapPt > 0.f) {
			j["gapPt"] = s.gapPt;
		}
	}
	writeIfChanged(j, "dashOffsetPt", s.dashOffsetPt, def.dashOffsetPt);
	return true;
}

bool deserializeObjectStyle(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutObjectStyle s;
	s.name = j.value("name", s.name);
	s.fillOn = j.value("fill", false);
	if (j.contains("fillRgb") && j["fillRgb"].is_array() && j["fillRgb"].size() >= 3) {
		s.fillR = j["fillRgb"][0].get<float>();
		s.fillG = j["fillRgb"][1].get<float>();
		s.fillB = j["fillRgb"][2].get<float>();
	}
	s.fillOverprint = j.value("fillOverprint", false);
	s.strokeOn = j.value("stroke", true);
	if (j.contains("strokeRgb") && j["strokeRgb"].is_array() && j["strokeRgb"].size() >= 3) {
		s.strokeR = j["strokeRgb"][0].get<float>();
		s.strokeG = j["strokeRgb"][1].get<float>();
		s.strokeB = j["strokeRgb"][2].get<float>();
	}
	s.strokeOverprint = j.value("strokeOverprint", false);
	s.strokePt = j.value("strokePt", s.strokePt);
	s.strokeCap = enumIndex(j.value("cap", std::string("butt")), kCaps);
	s.strokeJoin = enumIndex(j.value("join", std::string("miter")), kJoins);
	s.dashPt = j.value("dashPt", 0.f);
	s.gapPt = j.value("gapPt", 0.f);
	s.dashOffsetPt = j.value("dashOffsetPt", 0.f);
	reg.emplace_or_replace<ecs::CLayoutObjectStyle>(e, std::move(s));
	return true;
}

bool serializeAppliedObjectStyle(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutAppliedObjectStyle>(e)) {
		return false;
	}
	const auto& a = reg.get<ecs::CLayoutAppliedObjectStyle>(e);
	writeEntity(j, "style", a.style);
	writeEntity(j, "fillPaint", a.fillPaint);
	writeEntity(j, "strokePaint", a.strokePaint);
	return true;
}

bool deserializeAppliedObjectStyle(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutAppliedObjectStyle a;
	detail::stageRef<LayoutTag, ecs::CLayoutAppliedObjectStyle,
					 &ecs::CLayoutAppliedObjectStyle::style>(reg, e, j, "style");
	detail::stageRef<LayoutTag, ecs::CLayoutAppliedObjectStyle,
					 &ecs::CLayoutAppliedObjectStyle::fillPaint>(reg, e, j, "fillPaint");
	detail::stageRef<LayoutTag, ecs::CLayoutAppliedObjectStyle,
					 &ecs::CLayoutAppliedObjectStyle::strokePaint>(reg, e, j, "strokePaint");
	reg.emplace_or_replace<ecs::CLayoutAppliedObjectStyle>(e, a);
	return true;
}

bool serializeLink(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLink>(e)) {
		return false;
	}
	const auto& l = reg.get<ecs::CLink>(e);
	j["name"] = l.name;
	j["uri"] = l.uri;
	j["expected"] = l.expected;
	return true;
}

bool deserializeLink(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLink l;
	if (reg.all_of<ecs::CLink>(e)) {
		l = reg.get<ecs::CLink>(e);
	}
	l.name = j.value("name", l.name);
	l.uri = j.value("uri", l.uri);
	l.expected = j.value("expected", l.expected);
	reg.emplace_or_replace<ecs::CLink>(e, std::move(l));
	return true;
}

bool serializeBookBinding(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CBookBinding>(e)) {
		return false;
	}
	const auto& b = reg.get<ecs::CBookBinding>(e);
	const ecs::CBookBinding def{};
	if (const char* name = enumName(static_cast<int>(b.form), kBindingForms)) {
		j["form"] = name;
	}
	j["paperCaliper"] = b.paperCaliper;
	j["caliperUnit"] = enumName(static_cast<int>(b.caliperUnit), kCaliperUnits, "mm");
	writeIfChanged(j, "boardThickness", b.boardThickness, def.boardThickness);
	writeIfChanged(j, "hinge", b.hinge, def.hinge);
	writeIfChanged(j, "wrap", b.wrap, def.wrap);
	writeIfChanged(j, "flap", b.flap, def.flap);
	writeIfChanged(j, "fold", b.fold, def.fold);
	if (b.hasSpineOverride) {
		j["spineOverride"] = b.spineOverride;
	}
	return true;
}

bool deserializeBookBinding(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CBookBinding b;
	b.form = static_cast<ecs::BookBindingForm>(
		enumIndex(j.value("form", std::string("paperback")), kBindingForms));
	b.paperCaliper = j.value("paperCaliper", b.paperCaliper);
	b.caliperUnit = static_cast<ecs::BookCaliperUnit>(
		enumIndex(j.value("caliperUnit", std::string("mm")), kCaliperUnits));
	b.boardThickness = j.value("boardThickness", 0.f);
	b.hinge = j.value("hinge", 0.f);
	b.wrap = j.value("wrap", 0.f);
	b.flap = j.value("flap", 0.f);
	b.fold = j.value("fold", 0.f);
	if (j.contains("spineOverride")) {
		b.hasSpineOverride = true;
		b.spineOverride = j.value("spineOverride", 0.f);
	}
	reg.emplace_or_replace<ecs::CBookBinding>(e, std::move(b));
	return true;
}

bool serializeBookPublication(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CBookPublication>(e)) {
		return false;
	}
	const auto& p = reg.get<ecs::CBookPublication>(e);
	if (p.pageCount > 0) {
		j["pageCount"] = p.pageCount;
	}
	if (const char* name = enumName(p.productForm, kProductForms)) {
		j["productForm"] = name;
	}
	if (p.signature > 0) {
		j["signature"] = p.signature;
	}
	return !j.empty();
}

bool deserializeBookPublication(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CBookPublication p;
	p.pageCount = j.value("pageCount", 0u);
	p.productForm = enumIndex(j.value("productForm", std::string("paperback")), kProductForms, 1);
	p.signature = j.value("signature", 0u);
	reg.emplace_or_replace<ecs::CBookPublication>(e, std::move(p));
	return true;
}

bool serializeCoverDocument(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CCoverDocument>(e)) {
		return false;
	}
	const auto& c = reg.get<ecs::CCoverDocument>(e);
	j["unit"] = c.unit;
	j["width"] = c.width;
	j["height"] = c.height;
	j["spine"] = c.spine;
	j["bleed"] = c.bleed;
	j["hinge"] = c.hinge;
	j["wrap"] = c.wrap;
	j["flapOrBind"] = c.flapOrBind;
	j["flap"] = c.flap;
	j["fold"] = c.fold;
	j["safety"] = c.safety;
	j["slug"] = c.slug;
	auto writeMargins = [&](const char* key, const ecs::CoverMarginBox& m) {
		j[key] = {{"top", m.top},
				  {"outside", m.outside},
				  {"bottom", m.bottom},
				  {"inside", m.inside}};
	};
	writeMargins("marginCover", c.marginCover);
	writeMargins("marginSpine", c.marginSpine);
	writeMargins("marginFlap", c.marginFlap);
	writeMargins("marginBind", c.marginBind);
	j["marginsAuthored"] = c.marginsAuthored;
	j["hingeMode"] = c.hingeMode;
	j["wrapMode"] = c.wrapMode;
	j["bindMode"] = c.bindMode;
	j["foldMode"] = c.foldMode;
	j["buildMode"] = c.buildMode;
	writeIfNotEmpty(j, "finish", c.finish);
	writeIfNotEmpty(j, "profile", c.profile);
	writeIfNotEmpty(j, "isbn", c.isbn);
	return true;
}

bool deserializeCoverDocument(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CCoverDocument c;
	c.unit = j.value("unit", 0);
	c.width = j.value("width", 0.f);
	c.height = j.value("height", 0.f);
	c.spine = j.value("spine", 0.f);
	c.bleed = j.value("bleed", 0.f);
	c.hinge = j.value("hinge", 0.f);
	c.wrap = j.value("wrap", 0.f);
	c.flapOrBind = j.value("flapOrBind", 0.f);
	c.flap = j.value("flap", 0.f);
	c.fold = j.value("fold", 0.f);
	c.safety = j.value("safety", 0.f);
	c.slug = j.value("slug", 0.f);
	auto readMargins = [&](const char* key, ecs::CoverMarginBox& m) {
		if (!j.contains(key) || !j[key].is_object()) {
			return false;
		}
		const auto& o = j[key];
		m.top = o.value("top", m.top);
		m.outside = o.value("outside", m.outside);
		m.bottom = o.value("bottom", m.bottom);
		m.inside = o.value("inside", m.inside);
		return true;
	};
	const bool haveCover = readMargins("marginCover", c.marginCover);
	readMargins("marginSpine", c.marginSpine);
	readMargins("marginFlap", c.marginFlap);
	readMargins("marginBind", c.marginBind);
	c.marginsAuthored = j.value("marginsAuthored", haveCover);
	if (!c.marginsAuthored) {
		const float m = std::max(0.f, c.safety);
		c.marginCover = {m, m, m, m};
		c.marginFlap = {m, m, m, m};
		c.marginBind = {m, m, m, m};
		c.marginSpine = {m, 0.f, m, 0.f};
	}
	c.hingeMode = j.value("hingeMode", 0);
	c.wrapMode = j.value("wrapMode", 0);
	c.bindMode = j.value("bindMode", 0);
	c.foldMode = j.value("foldMode", 0);
	c.buildMode = j.value("buildMode", 1);
	c.finish = j.value("finish", std::string());
	c.profile = j.value("profile", std::string());
	c.isbn = j.value("isbn", std::string());
	reg.emplace_or_replace<ecs::CCoverDocument>(e, std::move(c));
	return true;
}

bool serializeParagraphOverride(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CParagraphOverride>(e)) {
		return false;
	}
	const auto& o = reg.get<ecs::CParagraphOverride>(e);
	if (o.mask == 0) {
		return false;
	}
	j["mask"] = o.mask;
	const uint32_t m = o.mask;
	if (m & ecs::CParagraphOverride::Font) {
		writeEntity(j, "font", o.font);
	}
	if (m & ecs::CParagraphOverride::FontSize) {
		j["fontSize"] = o.fontSize;
	}
	if (m & ecs::CParagraphOverride::Leading) {
		j["leading"] = o.leading;
	}
	if (m & ecs::CParagraphOverride::Alignment) {
		if (const char* name = enumName(o.alignment, kAlignments)) {
			j["alignment"] = name;
		}
	}
	if (m & ecs::CParagraphOverride::SpaceBefore) {
		j["spaceBefore"] = o.spaceBefore;
	}
	if (m & ecs::CParagraphOverride::SpaceAfter) {
		j["spaceAfter"] = o.spaceAfter;
	}
	if (m & ecs::CParagraphOverride::FirstIndent) {
		j["firstLineIndent"] = o.firstLineIndent;
	}
	if (m & ecs::CParagraphOverride::LeftIndent) {
		j["leftIndent"] = o.leftIndent;
	}
	if (m & ecs::CParagraphOverride::RightIndent) {
		j["rightIndent"] = o.rightIndent;
	}
	if (m & ecs::CParagraphOverride::Tracking) {
		j["tracking"] = o.tracking;
	}
	if (m & ecs::CParagraphOverride::WordSpacing) {
		j["wordSpacingMin"] = o.wordSpacingMin;
		j["wordSpacingDesired"] = o.wordSpacingDesired;
		j["wordSpacingMax"] = o.wordSpacingMax;
	}
	if (m & ecs::CParagraphOverride::LetterSpacing) {
		j["letterSpacingMin"] = o.letterSpacingMin;
		j["letterSpacingMax"] = o.letterSpacingMax;
	}
	if (m & ecs::CParagraphOverride::OpticalMargin) {
		j["opticalMargin"] = o.opticalMargin;
	}
	if (m & ecs::CParagraphOverride::LastLine) {
		if (const char* name = enumName(o.lastLineAlignment, kAlignments)) {
			j["lastLineAlignment"] = name;
		}
	}
	if (m & ecs::CParagraphOverride::BaselineGrid) {
		j["alignToBaselineGrid"] = o.alignToBaselineGrid;
		j["baselineGridFirstLineOnly"] = o.baselineGridFirstLineOnly;
	}
	if (m & ecs::CParagraphOverride::Color) {
		j["rgba"] = ordered_json::array({o.rgba.r, o.rgba.g, o.rgba.b, o.rgba.a});
	}
	if ((m & ecs::CParagraphOverride::Tabs) && !o.tabStops.empty()) {
		auto tabs = ordered_json::array();
		for (const auto& t : o.tabStops) {
			ordered_json stop;
			stop["position"] = t.position;
			if (const char* name = enumName(t.alignment, kTabAligns)) {
				stop["align"] = name;
			}
			if (!t.alignOn.empty() && t.alignOn != ".") {
				stop["alignOn"] = t.alignOn;
			}
			writeIfNotEmpty(stop, "leader", t.leader);
			tabs.push_back(std::move(stop));
		}
		j["tabStops"] = std::move(tabs);
	}
	return true;
}

bool deserializeParagraphOverride(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CParagraphOverride o;
	o.mask = j.value("mask", 0u);
	detail::stageRef<LayoutTag, ecs::CParagraphOverride, &ecs::CParagraphOverride::font>(reg, e, j,
																						 "font");
	o.fontSize = j.value("fontSize", o.fontSize);
	o.leading = j.value("leading", o.leading);
	o.alignment = enumIndex(j.value("alignment", std::string("left")), kAlignments);
	o.spaceBefore = j.value("spaceBefore", o.spaceBefore);
	o.spaceAfter = j.value("spaceAfter", o.spaceAfter);
	o.firstLineIndent = j.value("firstLineIndent", o.firstLineIndent);
	o.leftIndent = j.value("leftIndent", o.leftIndent);
	o.rightIndent = j.value("rightIndent", o.rightIndent);
	o.tracking = j.value("tracking", o.tracking);
	o.wordSpacingMin = j.value("wordSpacingMin", o.wordSpacingMin);
	o.wordSpacingDesired = j.value("wordSpacingDesired", o.wordSpacingDesired);
	o.wordSpacingMax = j.value("wordSpacingMax", o.wordSpacingMax);
	o.letterSpacingMin = j.value("letterSpacingMin", o.letterSpacingMin);
	o.letterSpacingMax = j.value("letterSpacingMax", o.letterSpacingMax);
	o.opticalMargin = j.value("opticalMargin", o.opticalMargin);
	o.lastLineAlignment = enumIndex(j.value("lastLineAlignment", std::string("left")), kAlignments);
	o.alignToBaselineGrid = j.value("alignToBaselineGrid", o.alignToBaselineGrid);
	o.baselineGridFirstLineOnly = j.value("baselineGridFirstLineOnly", o.baselineGridFirstLineOnly);
	if (j.contains("rgba") && j["rgba"].is_array() && j["rgba"].size() >= 4) {
		o.rgba = {j["rgba"][0].get<float>(), j["rgba"][1].get<float>(), j["rgba"][2].get<float>(),
				  j["rgba"][3].get<float>()};
	}
	if (j.contains("tabStops") && j["tabStops"].is_array()) {
		for (const auto& stop : j["tabStops"]) {
			ecs::STabStop t;
			t.position = stop.value("position", 0.f);
			t.alignment = enumIndex(stop.value("align", std::string("left")), kTabAligns);
			t.alignOn = stop.value("alignOn", std::string("."));
			t.leader = stop.value("leader", std::string());
			o.tabStops.push_back(std::move(t));
		}
	}
	reg.emplace_or_replace<ecs::CParagraphOverride>(e, std::move(o));
	return true;
}

} // namespace

void clearPendingRefs(entt::registry& reg) {
	detail::clearPendingRefs<LayoutTag>(reg);
}

void registerSerializers(project::ComponentSerializerRegistry& registry) {
	addSerializer<ecs::CLayoutMaster>(registry, "LayoutMaster", "rig.layout.master",
									  serializeMaster, deserializeMaster);
	// resolveContractRefs / clearPendingRefs hang off exactly one codec so the
	// registry runs each once per load.
	addSerializer<ecs::CLayoutAppliedMaster>(
		registry, "LayoutAppliedMaster", "rig.layout.applied_master", serializeAppliedMaster,
		deserializeAppliedMaster, {}, {}, resolveContractRefs, clearPendingRefs);
	addSerializer<ecs::CLayoutFacing>(registry, "LayoutFacing", "rig.layout.facing",
									  serializeFacing, deserializeFacing);
	addSerializer<ecs::CLayoutChrome>(registry, "LayoutChrome", "rig.layout.chrome",
									  serializeChrome, deserializeChrome);
	addSerializer<ecs::CLayoutParagraphStyle>(registry, "LayoutParagraphStyle",
											  "rig.layout.paragraph_style", serializeParagraphStyle,
											  deserializeParagraphStyle);
	addSerializer<ecs::CParagraphOverride>(
		registry, "ParagraphOverride", "rig.layout.paragraph_override", serializeParagraphOverride,
		deserializeParagraphOverride);
	addSerializer<ecs::CLayoutCharacterStyle>(registry, "LayoutCharacterStyle",
											  "rig.layout.character_style", serializeCharacterStyle,
											  deserializeCharacterStyle);
	addSerializer<ecs::CLayoutFrameChain>(registry, "LayoutFrameChain", "rig.layout.frame_chain",
										  serializeFrameChain, deserializeFrameChain);
	addSerializer<ecs::CDocumentLayer>(registry, "DocumentLayer", "rig.layout.layer",
									   serializeDocumentLayer, deserializeDocumentLayer);
	addSerializer<ecs::CLayerRef>(registry, "LayerRef", "rig.layout.layer_ref", serializeLayerRef,
								  deserializeLayerRef);
	addSerializer<ecs::CLayoutGrid>(registry, "LayoutGrid", "rig.layout.grid", serializeGrid,
									deserializeGrid);
	addSerializer<ecs::CLayoutConditions>(registry, "LayoutConditions", "rig.layout.conditions",
										  serializeConditions, deserializeConditions);
	addSerializer<ecs::CLayoutSection>(registry, "LayoutSection", "rig.layout.section",
									   serializeSection, deserializeSection);
	addSerializer<ecs::CTextFrame>(registry, "TextFrame", "rig.layout.text_frame",
								   serializeTextFrame, deserializeTextFrame);
	addSerializer<ecs::CLayoutTextWrap>(registry, "LayoutTextWrap", "rig.layout.text_wrap",
									   serializeTextWrap, deserializeTextWrap);
	addSerializer<ecs::CLayoutTableStyle>(registry, "LayoutTableStyle", "rig.layout.table_style",
										  serializeTableStyle, deserializeTableStyle);
	addSerializer<ecs::CLayoutObjectStyle>(registry, "LayoutObjectStyle", "rig.layout.object_style",
										   serializeObjectStyle, deserializeObjectStyle);
	addSerializer<ecs::CLayoutAppliedObjectStyle>(
		registry, "LayoutAppliedObjectStyle", "rig.layout.applied_object_style",
		serializeAppliedObjectStyle, deserializeAppliedObjectStyle);
	addSerializer<ecs::CLink>(registry, "Link", "rig.layout.link", serializeLink, deserializeLink);
	addSerializer<ecs::CBookBinding>(registry, "BookBinding", "rig.book.binding",
									 serializeBookBinding, deserializeBookBinding);
	addSerializer<ecs::CBookPublication>(registry, "BookPublication", "rig.book.publication",
										 serializeBookPublication, deserializeBookPublication);
	addSerializer<ecs::CCoverDocument>(registry, "CoverDocument", "rig.book.cover",
									   serializeCoverDocument, deserializeCoverDocument);
	// Only overridden master items persist; regenerable stamps are rebuilt.
	addSerializer<CLayoutMasterSource>(
		registry, "LayoutMasterSource", "x.rigkit.layout.master_source",
		[](entt::registry& reg, entt::entity e, ordered_json& j) {
			if (!reg.all_of<CLayoutMasterSource>(e)) {
				return false;
			}
			const auto& s = reg.get<CLayoutMasterSource>(e);
			if (!s.overridden) {
				return false;
			}
			writeEntity(j, "source", s.source);
			j["overridden"] = true;
			return true;
		},
		[](entt::registry& reg, entt::entity e, const ordered_json& j) {
			CLayoutMasterSource s;
			s.overridden = j.value("overridden", true);
			detail::stageRef<LayoutTag, CLayoutMasterSource, &CLayoutMasterSource::source>(
				reg, e, j, "source");
			reg.emplace_or_replace<CLayoutMasterSource>(e, s);
			return true;
		});
}

void resolveContractRefs(entt::registry& reg,
						 const std::unordered_map<std::string, entt::entity>& idMap) {
	detail::resolvePendingRefs<LayoutTag>(reg, idMap);
}

} // namespace layout
} // namespace rigkit
