#include "LayoutSerializers.h"

#include "AddSerializer.h"
#include "CBookBinding.h"
#include "CBookPublication.h"
#include "CCoverDocument.h"
#include "CLayout.h"
#include "EntityIdRemap.h"
#include "LayoutCompose.h"
#include "ProjectJson.h"

#include <glm/glm.hpp>
#include <vector>

namespace rigkit {
namespace layout {
namespace {

using project::addSerializer;
using project::entityIdFromString;
using project::EntityIdMap;
using project::entityIdString;
using project::ordered_json;

struct PendingRef {
	entt::entity owner{entt::null};
	std::string field;
	std::string id;
	size_t index = 0;
};

/// Refs staged by one load. Lives in the loading registry's context (per registry,
/// never process-wide). Cleared at load start and erased once resolveContractRefs has run.
struct LayoutPendingRefs {
	std::vector<PendingRef> refs;
};

entt::entity parseEntityRef(entt::registry& reg, entt::entity owner, const std::string& field,
							const std::string& id, size_t index = 0) {
	if (id.empty()) {
		return entt::null;
	}
	// Always stage through pending: raw eN ids may carry recycled version bits
	// that only become valid after applyContractEntityResolutions / remap.
	reg.ctx().emplace<LayoutPendingRefs>().refs.push_back({owner, field, id, index});
	return entt::null;
}

void writeEntity(ordered_json& j, const char* key, entt::entity e) {
	if (e != entt::null) {
		j[key] = entityIdString(e);
	}
}

bool serializeMaster(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutMaster>(e)) {
		return false;
	}
	const int side = reg.get<ecs::CLayoutMaster>(e).side;
	static const char* const kSide[] = {"left",	 "right", "single", "back",
										"spine", "front", "flap",	"bind"};
	if (side >= 0 && side < 8) {
		j["side"] = kSide[side];
	} else {
		j["side"] = "single";
	}
	return true;
}

bool deserializeMaster(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutMaster m;
	const std::string side = j.value("side", std::string("single"));
	if (side == "left") {
		m.side = 0;
	} else if (side == "right") {
		m.side = 1;
	} else if (side == "back") {
		m.side = 3;
	} else if (side == "spine") {
		m.side = 4;
	} else if (side == "front") {
		m.side = 5;
	} else if (side == "flap") {
		m.side = 6;
	} else if (side == "bind") {
		m.side = 7;
	} else {
		m.side = 2;
	}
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
	if (j.contains("master") && j["master"].is_string()) {
		a.master = parseEntityRef(reg, e, "master", j["master"].get<std::string>());
	}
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
	if (!c.runningHeader.empty()) {
		j["runningHeader"] = c.runningHeader;
	}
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
	writeEntity(j, "storyStyle", s.storyStyle);
	writeEntity(j, "basedOn", s.basedOn);
	writeEntity(j, "font", s.font);
	writeEntity(j, "paint", s.paint);
	j["fontSize"] = s.fontSize;
	j["leading"] = s.leading;
	static const char* const kAlign[] = {"left", "center", "right", "justify"};
	if (s.alignment >= 0 && s.alignment < 4) {
		j["alignment"] = kAlign[s.alignment];
	}
	j["spaceBefore"] = s.spaceBefore;
	j["spaceAfter"] = s.spaceAfter;
	j["firstLineIndent"] = s.firstLineIndent;
	if (s.leftIndent != 0.f) {
		j["leftIndent"] = s.leftIndent;
	}
	if (s.rightIndent != 0.f) {
		j["rightIndent"] = s.rightIndent;
	}
	if (s.tracking != 0.f) {
		j["tracking"] = s.tracking;
	}
	if (s.wordSpacingMin != 80.f) {
		j["wordSpacingMin"] = s.wordSpacingMin;
	}
	if (s.wordSpacingDesired != 100.f) {
		j["wordSpacingDesired"] = s.wordSpacingDesired;
	}
	if (s.wordSpacingMax != 133.f) {
		j["wordSpacingMax"] = s.wordSpacingMax;
	}
	if (s.letterSpacingMin != 0.f) {
		j["letterSpacingMin"] = s.letterSpacingMin;
	}
	if (s.letterSpacingMax != 0.f) {
		j["letterSpacingMax"] = s.letterSpacingMax;
	}
	if (s.opticalMargin) {
		j["opticalMargin"] = true;
	}
	if (s.lastLineAlignment != 0) {
		static const char* const kAlign[] = {"left", "center", "right", "justify"};
		if (s.lastLineAlignment >= 0 && s.lastLineAlignment < 4) {
			j["lastLineAlignment"] = kAlign[s.lastLineAlignment];
		}
	}
	if (s.keepFirstLines != 2) {
		j["keepFirstLines"] = s.keepFirstLines;
	}
	if (s.keepLastLines != 2) {
		j["keepLastLines"] = s.keepLastLines;
	}
	if (s.keepLastWords != 2) {
		j["keepLastWords"] = s.keepLastWords;
	}
	if (!s.hyphenate) {
		j["hyphenate"] = false;
	}
	if (s.alignToBaselineGrid) {
		j["alignToBaselineGrid"] = true;
	}
	if (s.baselineGridFirstLineOnly) {
		j["baselineGridFirstLineOnly"] = true;
	}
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
		static const char* const kTab[] = {"left", "center", "right", "decimal"};
		for (const auto& t : s.tabStops) {
			ordered_json stop;
			stop["position"] = t.position;
			if (t.alignment >= 0 && t.alignment < 4) {
				stop["align"] = kTab[t.alignment];
			}
			if (!t.alignOn.empty() && t.alignOn != ".") {
				stop["alignOn"] = t.alignOn;
			}
			if (!t.leader.empty()) {
				stop["leader"] = t.leader;
			}
			tabs.push_back(std::move(stop));
		}
		j["tabStops"] = std::move(tabs);
	}
	if (!s.importedId.empty()) {
		j["importedId"] = s.importedId;
	}
	return true;
}

bool deserializeParagraphStyle(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutParagraphStyle s;
	if (j.contains("storyStyle") && j["storyStyle"].is_string()) {
		s.storyStyle = parseEntityRef(reg, e, "storyStyle", j["storyStyle"].get<std::string>());
	}
	if (j.contains("basedOn") && j["basedOn"].is_string()) {
		s.basedOn = parseEntityRef(reg, e, "basedOn", j["basedOn"].get<std::string>());
	}
	if (j.contains("font") && j["font"].is_string()) {
		s.font = parseEntityRef(reg, e, "font", j["font"].get<std::string>());
	}
	if (j.contains("paint") && j["paint"].is_string()) {
		s.paint = parseEntityRef(reg, e, "paint", j["paint"].get<std::string>());
	}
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
	const std::string last = j.value("lastLineAlignment", std::string("left"));
	if (last == "center") {
		s.lastLineAlignment = 1;
	} else if (last == "right") {
		s.lastLineAlignment = 2;
	} else if (last == "justify") {
		s.lastLineAlignment = 3;
	} else {
		s.lastLineAlignment = 0;
	}
	const std::string a = j.value("alignment", std::string("left"));
	if (a == "center") {
		s.alignment = 1;
	} else if (a == "right") {
		s.alignment = 2;
	} else if (a == "justify") {
		s.alignment = 3;
	} else {
		s.alignment = 0;
	}
	if (j.contains("grepStyles") && j["grepStyles"].is_array()) {
		for (const auto& rule : j["grepStyles"]) {
			ecs::SGrepRule r;
			r.pattern = rule.value("pattern", std::string());
			if (r.pattern.empty()) {
				continue;
			}
			if (rule.contains("characterStyle") && rule["characterStyle"].is_string()) {
				r.style =
					parseEntityRef(reg, e, "grepStyle", rule["characterStyle"].get<std::string>(),
								   s.grepRules.size());
			}
			s.grepRules.push_back(std::move(r));
		}
	}
	if (j.contains("tabStops") && j["tabStops"].is_array()) {
		for (const auto& stop : j["tabStops"]) {
			ecs::STabStop t;
			t.position = stop.value("position", 0.f);
			const std::string align = stop.value("align", std::string("left"));
			if (align == "center") {
				t.alignment = 1;
			} else if (align == "right") {
				t.alignment = 2;
			} else if (align == "decimal") {
				t.alignment = 3;
			} else {
				t.alignment = 0;
			}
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
	writeEntity(j, "storyStyle", s.storyStyle);
	writeEntity(j, "basedOn", s.basedOn);
	writeEntity(j, "font", s.font);
	writeEntity(j, "paint", s.paint);
	if (s.fontSize > 0.f) {
		j["fontSize"] = s.fontSize;
	}
	if (s.italic) {
		j["italic"] = true;
	}
	if (s.bold) {
		j["bold"] = true;
	}
	if (s.tracking != 0.f) {
		j["tracking"] = s.tracking;
	}
	if (s.kerningMode != 1) {
		j["kerningMode"] = (s.kerningMode == 0) ? "off" : "metrics";
	}
	if (s.baselineShift != 0.f) {
		j["baselineShift"] = s.baselineShift;
	}
	if (s.caseOption != 0) {
		static const char* const kCase[] = {"none", "upper", "lower", "small-caps"};
		if (s.caseOption >= 0 && s.caseOption < 4) {
			j["case"] = kCase[s.caseOption];
		}
	}
	if (s.underline) {
		j["underline"] = true;
	}
	if (s.strikeThrough) {
		j["strikeThrough"] = true;
	}
	if (!s.importedId.empty()) {
		j["importedId"] = s.importedId;
	}
	return true;
}

bool deserializeCharacterStyle(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutCharacterStyle s;
	if (j.contains("storyStyle") && j["storyStyle"].is_string()) {
		s.storyStyle = parseEntityRef(reg, e, "storyStyle", j["storyStyle"].get<std::string>());
	}
	if (j.contains("basedOn") && j["basedOn"].is_string()) {
		s.basedOn = parseEntityRef(reg, e, "basedOn", j["basedOn"].get<std::string>());
	}
	if (j.contains("font") && j["font"].is_string()) {
		s.font = parseEntityRef(reg, e, "font", j["font"].get<std::string>());
	}
	if (j.contains("paint") && j["paint"].is_string()) {
		s.paint = parseEntityRef(reg, e, "paint", j["paint"].get<std::string>());
	}
	s.fontSize = j.value("fontSize", s.fontSize);
	s.italic = j.value("italic", false);
	s.bold = j.value("bold", false);
	s.tracking = j.value("tracking", s.tracking);
	s.baselineShift = j.value("baselineShift", s.baselineShift);
	const std::string kern = j.value("kerningMode", std::string("metrics"));
	s.kerningMode = (kern == "off") ? 0 : 1;
	const std::string cs = j.value("case", std::string("none"));
	if (cs == "upper") {
		s.caseOption = 1;
	} else if (cs == "lower") {
		s.caseOption = 2;
	} else if (cs == "small-caps" || cs == "smallCaps") { // legacy camel accepted
		s.caseOption = 3;
	} else {
		s.caseOption = 0;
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
	if (c.overset) {
		j["overset"] = true;
	}
	if (c.fixed) {
		j["fixed"] = true;
	}
	return true;
}

bool deserializeFrameChain(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutFrameChain c;
	if (j.contains("story") && j["story"].is_string()) {
		c.story = parseEntityRef(reg, e, "story", j["story"].get<std::string>());
	}
	if (j.contains("master") && j["master"].is_string()) {
		c.master = parseEntityRef(reg, e, "master", j["master"].get<std::string>());
	}
	if (j.contains("frames") && j["frames"].is_array()) {
		size_t i = 0;
		for (const auto& f : j["frames"]) {
			if (f.is_string()) {
				c.frames.push_back(parseEntityRef(reg, e, "frame", f.get<std::string>(), i));
			}
			++i;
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
	if (j.contains("layer") && j["layer"].is_string()) {
		r.layer = parseEntityRef(reg, e, "layer", j["layer"].get<std::string>());
	}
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
	reg.emplace_or_replace<ecs::CLayoutGrid>(e, g);
	return true;
}

bool serializeSection(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutSection>(e)) {
		return false;
	}
	const auto& s = reg.get<ecs::CLayoutSection>(e);
	if (!s.name.empty()) {
		j["name"] = s.name;
	}
	static const char* const kStyle[] = {"arabic", "roman", "Roman", "alpha", "Alpha"};
	if (s.numberingStyle >= 0 && s.numberingStyle < 5) {
		j["numberingStyle"] = kStyle[s.numberingStyle];
	}
	j["startAt"] = s.startAt;
	if (!s.prefix.empty()) {
		j["prefix"] = s.prefix;
	}
	static const char* const kSide[] = {"any", "recto", "verso"};
	if (s.startSide >= 0 && s.startSide < 3) {
		j["startSide"] = kSide[s.startSide];
	}
	return true;
}

bool deserializeSection(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CLayoutSection s;
	s.name = j.value("name", s.name);
	s.startAt = j.value("startAt", s.startAt);
	s.prefix = j.value("prefix", s.prefix);
	const std::string side = j.value("startSide", std::string("any"));
	if (side == "recto") {
		s.startSide = 1;
	} else if (side == "verso") {
		s.startSide = 2;
	} else {
		s.startSide = 0;
	}
	const std::string ns = j.value("numberingStyle", std::string("arabic"));
	if (ns == "roman") {
		s.numberingStyle = 1;
	} else if (ns == "Roman") {
		s.numberingStyle = 2;
	} else if (ns == "alpha") {
		s.numberingStyle = 3;
	} else if (ns == "Alpha") {
		s.numberingStyle = 4;
	} else {
		s.numberingStyle = 0;
	}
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
	static const char* const kV[] = {"top", "center", "bottom"};
	if (f.verticalAlign >= 0 && f.verticalAlign < 3) {
		j["verticalAlign"] = kV[f.verticalAlign];
	}
	if (f.overset) {
		j["overset"] = true;
	}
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
	const std::string v = j.value("verticalAlign", std::string("top"));
	if (v == "center") {
		f.verticalAlign = 1;
	} else if (v == "bottom") {
		f.verticalAlign = 2;
	} else {
		f.verticalAlign = 0;
	}
	reg.emplace_or_replace<ecs::CTextFrame>(e, f);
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
	if (j.contains("borderColor") && j["borderColor"].is_string()) {
		s.borderColor = parseEntityRef(reg, e, "borderColor", j["borderColor"].get<std::string>());
	}
	if (j.contains("headerFill") && j["headerFill"].is_string()) {
		s.headerFill = parseEntityRef(reg, e, "headerFill", j["headerFill"].get<std::string>());
	}
	if (j.contains("rowStripeFill") && j["rowStripeFill"].is_string()) {
		s.rowStripeFill =
			parseEntityRef(reg, e, "rowStripeFill", j["rowStripeFill"].get<std::string>());
	}
	if (j.contains("cellInk") && j["cellInk"].is_string()) {
		s.cellInk = parseEntityRef(reg, e, "cellInk", j["cellInk"].get<std::string>());
	}
	if (j.contains("headerInk") && j["headerInk"].is_string()) {
		s.headerInk = parseEntityRef(reg, e, "headerInk", j["headerInk"].get<std::string>());
	}
	reg.emplace_or_replace<ecs::CLayoutTableStyle>(e, std::move(s));
	return true;
}

int capIndex(const std::string& name) {
	if (name == "square") {
		return 1;
	}
	if (name == "round") {
		return 2;
	}
	return 0;
}

int joinIndex(const std::string& name) {
	if (name == "bevel") {
		return 1;
	}
	if (name == "round") {
		return 2;
	}
	return 0;
}

bool serializeObjectStyle(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CLayoutObjectStyle>(e)) {
		return false;
	}
	const auto& s = reg.get<ecs::CLayoutObjectStyle>(e);
	j["name"] = s.name;
	if (s.fillOn) {
		j["fill"] = true;
	}
	if (s.fillR != 1.f || s.fillG != 1.f || s.fillB != 1.f) {
		j["fillRgb"] = {s.fillR, s.fillG, s.fillB};
	}
	if (s.fillOverprint) {
		j["fillOverprint"] = true;
	}
	if (!s.strokeOn) {
		j["stroke"] = false;
	}
	if (s.strokeR != 0.f || s.strokeG != 0.f || s.strokeB != 0.f) {
		j["strokeRgb"] = {s.strokeR, s.strokeG, s.strokeB};
	}
	if (s.strokeOverprint) {
		j["strokeOverprint"] = true;
	}
	if (s.strokePt != 1.f) {
		j["strokePt"] = s.strokePt;
	}
	static const char* const kCap[] = {"butt", "square", "round"};
	static const char* const kJoin[] = {"miter", "bevel", "round"};
	if (s.strokeCap >= 1 && s.strokeCap <= 2) {
		j["cap"] = kCap[s.strokeCap];
	}
	if (s.strokeJoin >= 1 && s.strokeJoin <= 2) {
		j["join"] = kJoin[s.strokeJoin];
	}
	if (s.dashPt > 0.f) {
		j["dashPt"] = s.dashPt;
		if (s.gapPt > 0.f) {
			j["gapPt"] = s.gapPt;
		}
	}
	if (s.dashOffsetPt != 0.f) {
		j["dashOffsetPt"] = s.dashOffsetPt;
	}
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
	s.strokeCap = capIndex(j.value("cap", std::string("butt")));
	s.strokeJoin = joinIndex(j.value("join", std::string("miter")));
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
	if (j.contains("style") && j["style"].is_string()) {
		a.style = parseEntityRef(reg, e, "style", j["style"].get<std::string>());
	}
	if (j.contains("fillPaint") && j["fillPaint"].is_string()) {
		a.fillPaint = parseEntityRef(reg, e, "fillPaint", j["fillPaint"].get<std::string>());
	}
	if (j.contains("strokePaint") && j["strokePaint"].is_string()) {
		a.strokePaint = parseEntityRef(reg, e, "strokePaint", j["strokePaint"].get<std::string>());
	}
	reg.emplace_or_replace<ecs::CLayoutAppliedObjectStyle>(e, a);
	return true;
}

void remapViaEntityIdMap(entt::registry& reg, const EntityIdMap& idMap) {
	auto mapOne = [&](entt::entity& e) {
		if (e == entt::null) {
			return;
		}
		const auto it = idMap.find(static_cast<std::uint32_t>(e));
		e = (it != idMap.end()) ? it->second : entt::null;
	};
	for (auto entity : reg.view<ecs::CLayoutAppliedMaster>()) {
		mapOne(reg.get<ecs::CLayoutAppliedMaster>(entity).master);
	}
	for (auto entity : reg.view<ecs::CLayoutParagraphStyle>()) {
		auto& s = reg.get<ecs::CLayoutParagraphStyle>(entity);
		mapOne(s.storyStyle);
		mapOne(s.basedOn);
		mapOne(s.font);
		mapOne(s.paint);
		for (auto& r : s.grepRules) {
			mapOne(r.style);
		}
	}
	for (auto entity : reg.view<ecs::CLayoutCharacterStyle>()) {
		auto& s = reg.get<ecs::CLayoutCharacterStyle>(entity);
		mapOne(s.storyStyle);
		mapOne(s.basedOn);
		mapOne(s.font);
		mapOne(s.paint);
	}
	for (auto entity : reg.view<ecs::CLayoutFrameChain>()) {
		auto& c = reg.get<ecs::CLayoutFrameChain>(entity);
		mapOne(c.story);
		mapOne(c.master);
		for (auto& f : c.frames) {
			mapOne(f);
		}
	}
	for (auto entity : reg.view<ecs::CLayerRef>()) {
		mapOne(reg.get<ecs::CLayerRef>(entity).layer);
	}
	for (auto entity : reg.view<ecs::CLayoutTableStyle>()) {
		auto& s = reg.get<ecs::CLayoutTableStyle>(entity);
		mapOne(s.borderColor);
		mapOne(s.headerFill);
		mapOne(s.rowStripeFill);
		mapOne(s.cellInk);
		mapOne(s.headerInk);
	}
	for (auto entity : reg.view<ecs::CLayoutAppliedObjectStyle>()) {
		auto& a = reg.get<ecs::CLayoutAppliedObjectStyle>(entity);
		mapOne(a.style);
		mapOne(a.fillPaint);
		mapOne(a.strokePaint);
	}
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
	static const char* const kForm[] = {"paperback", "case", "jacket", "saddle"};
	const int fi = static_cast<int>(b.form);
	if (fi >= 0 && fi < 4) {
		j["form"] = kForm[fi];
	}
	j["paperCaliper"] = b.paperCaliper;
	j["caliperUnit"] = (b.caliperUnit == ecs::BookCaliperUnit::In) ? "in" : "mm";
	if (b.boardThickness > 0.f) {
		j["boardThickness"] = b.boardThickness;
	}
	if (b.hinge > 0.f) {
		j["hinge"] = b.hinge;
	}
	if (b.wrap > 0.f) {
		j["wrap"] = b.wrap;
	}
	if (b.flap > 0.f) {
		j["flap"] = b.flap;
	}
	if (b.fold > 0.f) {
		j["fold"] = b.fold;
	}
	if (b.hasSpineOverride) {
		j["spineOverride"] = b.spineOverride;
	}
	return true;
}

bool deserializeBookBinding(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CBookBinding b;
	const std::string form = j.value("form", std::string("paperback"));
	if (form == "case") {
		b.form = ecs::BookBindingForm::Case;
	} else if (form == "jacket") {
		b.form = ecs::BookBindingForm::Jacket;
	} else if (form == "saddle") {
		b.form = ecs::BookBindingForm::Saddle;
	} else {
		b.form = ecs::BookBindingForm::Paperback;
	}
	b.paperCaliper = j.value("paperCaliper", b.paperCaliper);
	const std::string unit = j.value("caliperUnit", std::string("mm"));
	b.caliperUnit = (unit == "in") ? ecs::BookCaliperUnit::In : ecs::BookCaliperUnit::Mm;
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
	static const char* const kForm[] = {"hardcover", "paperback", "ebook", "audiobook", "other"};
	if (p.productForm >= 0 && p.productForm < 5) {
		j["productForm"] = kForm[p.productForm];
	}
	if (p.signature > 0) {
		j["signature"] = p.signature;
	}
	return !j.empty();
}

bool deserializeBookPublication(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CBookPublication p;
	p.pageCount = j.value("pageCount", 0u);
	const std::string form = j.value("productForm", std::string("paperback"));
	if (form == "hardcover") {
		p.productForm = 0;
	} else if (form == "ebook") {
		p.productForm = 2;
	} else if (form == "audiobook") {
		p.productForm = 3;
	} else if (form == "other") {
		p.productForm = 4;
	} else {
		p.productForm = 1;
	}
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
	j["hingeMode"] = c.hingeMode;
	j["wrapMode"] = c.wrapMode;
	j["bindMode"] = c.bindMode;
	j["foldMode"] = c.foldMode;
	j["buildMode"] = c.buildMode;
	if (!c.finish.empty()) {
		j["finish"] = c.finish;
	}
	if (!c.profile.empty()) {
		j["profile"] = c.profile;
	}
	if (!c.isbn.empty()) {
		j["isbn"] = c.isbn;
	}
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

} // namespace

void clearPendingRefs(entt::registry& reg) {
	reg.ctx().erase<LayoutPendingRefs>();
}

void registerSerializers(project::ComponentSerializerRegistry& registry) {
	addSerializer<ecs::CLayoutMaster>(registry, "LayoutMaster", "rig.layout.master",
									  serializeMaster, deserializeMaster);
	// remapViaEntityIdMap walks every layout component in one pass, so it hangs
	// off exactly one codec - a second registration would remap ids twice.
	addSerializer<ecs::CLayoutAppliedMaster>(
		registry, "LayoutAppliedMaster", "rig.layout.applied_master", serializeAppliedMaster,
		deserializeAppliedMaster, remapViaEntityIdMap, {}, resolveContractRefs, clearPendingRefs);
	addSerializer<ecs::CLayoutFacing>(registry, "LayoutFacing", "rig.layout.facing",
									  serializeFacing, deserializeFacing);
	addSerializer<ecs::CLayoutChrome>(registry, "LayoutChrome", "rig.layout.chrome",
									  serializeChrome, deserializeChrome);
	addSerializer<ecs::CLayoutParagraphStyle>(registry, "LayoutParagraphStyle",
											  "rig.layout.paragraph_style", serializeParagraphStyle,
											  deserializeParagraphStyle);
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
	addSerializer<ecs::CLayoutSection>(registry, "LayoutSection", "rig.layout.section",
									   serializeSection, deserializeSection);
	addSerializer<ecs::CTextFrame>(registry, "TextFrame", "rig.layout.text_frame",
								   serializeTextFrame, deserializeTextFrame);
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
			if (j.contains("source") && j["source"].is_string()) {
				s.source = parseEntityRef(reg, e, "source", j["source"].get<std::string>());
			}
			reg.emplace_or_replace<CLayoutMasterSource>(e, s);
			return true;
		});
}

void resolveContractRefs(entt::registry& reg,
						 const std::unordered_map<std::string, entt::entity>& idMap) {
	auto lookup = [&](const std::string& id) -> entt::entity {
		auto it = idMap.find(id);
		return it == idMap.end() ? entt::null : it->second;
	};
	const auto* staged = reg.ctx().find<LayoutPendingRefs>();
	if (staged == nullptr) {
		return;
	}
	for (const auto& ref : staged->refs) {
		const auto target = lookup(ref.id);
		if (target == entt::null || !reg.valid(ref.owner)) {
			continue;
		}
		if (ref.field == "master" && reg.all_of<ecs::CLayoutAppliedMaster>(ref.owner)) {
			reg.get<ecs::CLayoutAppliedMaster>(ref.owner).master = target;
		} else if (ref.field == "storyStyle") {
			if (reg.all_of<ecs::CLayoutParagraphStyle>(ref.owner)) {
				reg.get<ecs::CLayoutParagraphStyle>(ref.owner).storyStyle = target;
			}
			if (reg.all_of<ecs::CLayoutCharacterStyle>(ref.owner)) {
				reg.get<ecs::CLayoutCharacterStyle>(ref.owner).storyStyle = target;
			}
		} else if (ref.field == "basedOn") {
			if (reg.all_of<ecs::CLayoutParagraphStyle>(ref.owner)) {
				reg.get<ecs::CLayoutParagraphStyle>(ref.owner).basedOn = target;
			}
			if (reg.all_of<ecs::CLayoutCharacterStyle>(ref.owner)) {
				reg.get<ecs::CLayoutCharacterStyle>(ref.owner).basedOn = target;
			}
		} else if (ref.field == "font") {
			if (reg.all_of<ecs::CLayoutParagraphStyle>(ref.owner)) {
				reg.get<ecs::CLayoutParagraphStyle>(ref.owner).font = target;
			}
			if (reg.all_of<ecs::CLayoutCharacterStyle>(ref.owner)) {
				reg.get<ecs::CLayoutCharacterStyle>(ref.owner).font = target;
			}
		} else if (ref.field == "paint") {
			if (reg.all_of<ecs::CLayoutParagraphStyle>(ref.owner)) {
				reg.get<ecs::CLayoutParagraphStyle>(ref.owner).paint = target;
			}
			if (reg.all_of<ecs::CLayoutCharacterStyle>(ref.owner)) {
				reg.get<ecs::CLayoutCharacterStyle>(ref.owner).paint = target;
			}
		} else if (ref.field == "story" && reg.all_of<ecs::CLayoutFrameChain>(ref.owner)) {
			reg.get<ecs::CLayoutFrameChain>(ref.owner).story = target;
		} else if (ref.field == "frame" && reg.all_of<ecs::CLayoutFrameChain>(ref.owner)) {
			auto& frames = reg.get<ecs::CLayoutFrameChain>(ref.owner).frames;
			if (ref.index < frames.size()) {
				frames[ref.index] = target;
			}
		} else if (ref.field == "grepStyle" && reg.all_of<ecs::CLayoutParagraphStyle>(ref.owner)) {
			auto& rules = reg.get<ecs::CLayoutParagraphStyle>(ref.owner).grepRules;
			if (ref.index < rules.size()) {
				rules[ref.index].style = target;
			}
		} else if (ref.field == "layer" && reg.all_of<ecs::CLayerRef>(ref.owner)) {
			reg.get<ecs::CLayerRef>(ref.owner).layer = target;
		} else if (reg.all_of<ecs::CLayoutAppliedObjectStyle>(ref.owner)) {
			auto& a = reg.get<ecs::CLayoutAppliedObjectStyle>(ref.owner);
			if (ref.field == "style") {
				a.style = target;
			} else if (ref.field == "fillPaint") {
				a.fillPaint = target;
			} else if (ref.field == "strokePaint") {
				a.strokePaint = target;
			}
		} else if (reg.all_of<ecs::CLayoutTableStyle>(ref.owner)) {
			auto& ts = reg.get<ecs::CLayoutTableStyle>(ref.owner);
			if (ref.field == "borderColor") {
				ts.borderColor = target;
			} else if (ref.field == "headerFill") {
				ts.headerFill = target;
			} else if (ref.field == "rowStripeFill") {
				ts.rowStripeFill = target;
			} else if (ref.field == "cellInk") {
				ts.cellInk = target;
			} else if (ref.field == "headerInk") {
				ts.headerInk = target;
			}
		}
	}
	reg.ctx().erase<LayoutPendingRefs>();
}

} // namespace layout
} // namespace rigkit
