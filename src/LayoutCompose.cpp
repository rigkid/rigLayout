#include "LayoutCompose.h"
#include "LayoutHyphen.h"
#include "LayoutMeasure.h"
#include "LayoutOps.h"

#include "ecs/MEcs.h"
#include "CAssetRef.h"
#include "CColor.h"
#include "CDrawStyle.h"
#include "CImageFit.h"
#include "CLayer.h"
#include "CLayout.h"
#include "CLine.h"
#include "CPage.h"
#include "CProject.h"
#include "CRectangle.h"
#include "CRelationship.h"
#include "CStory.h"
#include "CText.h"
#include "CTransform.h"
#include "DocumentEnvelope.h"
#include "LayoutLayers.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <optional>
#include <regex>
#include <sstream>
#include <unordered_map>
#include <vector>

#include <spdlog/spdlog.h>

namespace rigkit {
namespace layout {
namespace {

std::string lower(std::string s) {
	for (char& c : s) {
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return s;
}

size_t utf8NextAt(const std::string& s, size_t i) {
	if (i >= s.size()) {
		return s.size();
	}
	const unsigned char c = static_cast<unsigned char>(s[i]);
	size_t n = 1;
	if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
		n = 2;
	} else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
		n = 3;
	} else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
		n = 4;
	}
	return std::min(s.size(), i + n);
}

int utf8Glyphs(const std::string& s) {
	int n = 0;
	for (size_t i = 0; i < s.size(); i = utf8NextAt(s, i)) {
		++n;
	}
	return n;
}

uint32_t utf8CpAt(const std::string& s, size_t i, size_t& next) {
	next = utf8NextAt(s, i);
	if (i >= s.size() || next <= i) {
		return 0;
	}
	const unsigned char c = static_cast<unsigned char>(s[i]);
	if (next == i + 1) {
		return c;
	}
	uint32_t cp = c & ((next - i) == 2 ? 0x1Fu : (next - i) == 3 ? 0x0Fu : 0x07u);
	for (size_t k = i + 1; k < next; ++k) {
		cp = (cp << 6) | (static_cast<unsigned char>(s[k]) & 0x3Fu);
	}
	return cp;
}

/// Fraction of a glyph's advance that hangs outside the measure (opening edge).
float hangOpenFactor(uint32_t cp) {
	switch (cp) {
	case '"':
	case '\'':
	case 0x2018:
	case 0x201C:
	case 0x00AB:
	case 0x2039:
		return 0.8f;
	case '(':
	case '[':
	case '{':
		return 0.4f;
	default:
		return 0.f;
	}
}

/// Fraction of a glyph's advance that hangs outside the measure (closing edge).
float hangCloseFactor(uint32_t cp) {
	switch (cp) {
	case '"':
	case '\'':
	case 0x2019:
	case 0x201D:
	case 0x00BB:
	case 0x203A:
		return 0.8f;
	case ')':
	case ']':
	case '}':
		return 0.4f;
	case '.':
	case ',':
	case '-':
	case 0x2013:
	case 0x2014:
		return 0.7f;
	case ';':
	case ':':
		return 0.5f;
	case '!':
	case '?':
		return 0.2f;
	default:
		return 0.f;
	}
}

/// State one compose / master-stamp call threads through every place helper.
/// Lives on the caller's stack; nothing survives the call.
struct ComposeContext {
	/// Pattern set for this compose; ready() false (or unloaded) = no hyphenation.
	Hyphenator hyphenator;
	const Hyphenator* hyphen = nullptr; ///< &hyphenator when ready, else null

	/// Style-face instances for bold/italic flags. Null keeps the axis fallback
	/// (single variable face).
	entt::entity boldFont{entt::null};
	entt::entity italicFont{entt::null};
	entt::entity boldItalicFont{entt::null};

	entt::entity bakeLayer{entt::null};
	int bakeOrder = -1;					///< >= 0: inherit the frame's CLayer.order (InDesign z)
	entt::entity bakeFrame{entt::null}; ///< active text frame for CLayoutBake::frame
	int tableColumn = -1;
	int tableRow = -1;
	/// Table cells ask the paragraph breaker for line strings and place nothing.
	bool captureLines = false;
	std::vector<std::string>* captured = nullptr;
};

int nextLayerOrder(MEcs& ecs, entt::entity page) {
	int maxOrder = -1;
	for (auto e : ecs.view<ecs::CRelationship>()) {
		if (ecs.getComponent<ecs::CRelationship>(e).parent != page) {
			continue;
		}
		if (!ecs.hasComponent<ecs::CLayer>(e)) {
			continue;
		}
		maxOrder = std::max(maxOrder, ecs.getComponent<ecs::CLayer>(e).order);
	}
	return maxOrder + 1;
}

void attachLayer(MEcs& ecs, ComposeContext& cx, entt::entity e, entt::entity page) {
	if (!ecs.hasComponent<ecs::CLayer>(e)) {
		ecs::CLayer layer;
		layer.order = cx.bakeOrder >= 0 ? cx.bakeOrder : nextLayerOrder(ecs, page);
		ecs.addComponent(e, layer);
	}
	assignDocumentLayer(ecs, e, cx.bakeLayer != entt::null ? cx.bakeLayer : defaultTextLayer(ecs));
}

entt::entity findStoryStyleByName(MEcs& ecs, const std::string& want) {
	const std::string key = lower(want);
	for (auto e : ecs.view<ecs::CStoryParagraphStyle>()) {
		const auto& s = ecs.getComponent<ecs::CStoryParagraphStyle>(e);
		if (lower(s.name) == key || lower(ecs.entityName(e)) == key) {
			return e;
		}
	}
	for (auto e : ecs.view<ecs::CStoryCharacterStyle>()) {
		const auto& s = ecs.getComponent<ecs::CStoryCharacterStyle>(e);
		if (lower(s.name) == key || lower(ecs.entityName(e)) == key) {
			return e;
		}
	}
	return entt::null;
}

entt::entity layoutStyleForStory(MEcs& ecs, entt::entity storyStyle) {
	if (storyStyle == entt::null) {
		return entt::null;
	}
	for (auto e : ecs.view<ecs::CLayoutParagraphStyle>()) {
		if (ecs.getComponent<ecs::CLayoutParagraphStyle>(e).storyStyle == storyStyle) {
			return e;
		}
	}
	for (auto e : ecs.view<ecs::CLayoutCharacterStyle>()) {
		if (ecs.getComponent<ecs::CLayoutCharacterStyle>(e).storyStyle == storyStyle) {
			return e;
		}
	}
	return entt::null;
}

void applyParagraphVisual(ecs::CLayoutParagraphStyle& out, const ecs::CLayoutParagraphStyle& s) {
	if (!s.name.empty()) {
		out.name = s.name;
	}
	if (s.font != entt::null) {
		out.font = s.font;
	}
	if (s.fontSize > 0.f) {
		out.fontSize = s.fontSize;
	}
	if (s.leading > 0.f) {
		out.leading = s.leading;
	}
	out.alignment = s.alignment;
	out.spaceBefore = s.spaceBefore;
	out.spaceAfter = s.spaceAfter;
	out.firstLineIndent = s.firstLineIndent;
	out.leftIndent = s.leftIndent;
	out.rightIndent = s.rightIndent;
	out.tracking = s.tracking;
	out.wordSpacingMin = s.wordSpacingMin;
	out.wordSpacingDesired = s.wordSpacingDesired;
	out.wordSpacingMax = s.wordSpacingMax;
	out.letterSpacingMin = s.letterSpacingMin;
	out.letterSpacingMax = s.letterSpacingMax;
	out.opticalMargin = s.opticalMargin;
	out.lastLineAlignment = s.lastLineAlignment;
	out.keepFirstLines = s.keepFirstLines;
	out.keepLastLines = s.keepLastLines;
	out.keepLastWords = s.keepLastWords;
	out.hyphenate = s.hyphenate;
	out.alignToBaselineGrid = s.alignToBaselineGrid;
	out.baselineGridFirstLineOnly = s.baselineGridFirstLineOnly;
	out.paint = s.paint;
	out.rgba = s.rgba;
	if (!s.grepRules.empty()) {
		out.grepRules = s.grepRules;
	}
	if (!s.tabStops.empty()) {
		out.tabStops = s.tabStops;
	}
}

glm::vec4 paintRgba(MEcs& ecs, entt::entity paint) {
	if (paint == entt::null) {
		return {0.f, 0.f, 0.f, 0.f};
	}
	if (ecs.hasComponent<ecs::CDrawStyle>(paint)) {
		const auto& d = ecs.getComponent<ecs::CDrawStyle>(paint);
		return {d.fillR, d.fillG, d.fillB, d.fillA};
	}
	if (ecs.hasComponent<ecs::CColor>(paint)) {
		return ecs.getComponent<ecs::CColor>(paint).rgba;
	}
	if (ecs.hasComponent<ecs::CPaintFill>(paint)) {
		return paintRgba(ecs, ecs.getComponent<ecs::CPaintFill>(paint).paint);
	}
	return {0.f, 0.f, 0.f, 0.f};
}

bool applyPaintRgba(MEcs& ecs, entt::entity paint, glm::vec4& rgba) {
	const auto c = paintRgba(ecs, paint);
	if (c.a <= 0.f && c.r + c.g + c.b <= 0.f) {
		return false;
	}
	rgba = c;
	return true;
}

void applyParagraphOverride(ecs::CLayoutParagraphStyle& out, const ecs::CParagraphOverride& o) {
	const uint32_t m = o.mask;
	if (m & ecs::CParagraphOverride::Font) {
		out.font = o.font;
	}
	if (m & ecs::CParagraphOverride::FontSize) {
		out.fontSize = o.fontSize;
	}
	if (m & ecs::CParagraphOverride::Leading) {
		out.leading = o.leading;
	}
	if (m & ecs::CParagraphOverride::Alignment) {
		out.alignment = o.alignment;
	}
	if (m & ecs::CParagraphOverride::SpaceBefore) {
		out.spaceBefore = o.spaceBefore;
	}
	if (m & ecs::CParagraphOverride::SpaceAfter) {
		out.spaceAfter = o.spaceAfter;
	}
	if (m & ecs::CParagraphOverride::FirstIndent) {
		out.firstLineIndent = o.firstLineIndent;
	}
	if (m & ecs::CParagraphOverride::LeftIndent) {
		out.leftIndent = o.leftIndent;
	}
	if (m & ecs::CParagraphOverride::RightIndent) {
		out.rightIndent = o.rightIndent;
	}
	if (m & ecs::CParagraphOverride::Tracking) {
		out.tracking = o.tracking;
	}
	if (m & ecs::CParagraphOverride::WordSpacing) {
		out.wordSpacingMin = o.wordSpacingMin;
		out.wordSpacingDesired = o.wordSpacingDesired;
		out.wordSpacingMax = o.wordSpacingMax;
	}
	if (m & ecs::CParagraphOverride::LetterSpacing) {
		out.letterSpacingMin = o.letterSpacingMin;
		out.letterSpacingMax = o.letterSpacingMax;
	}
	if (m & ecs::CParagraphOverride::OpticalMargin) {
		out.opticalMargin = o.opticalMargin;
	}
	if (m & ecs::CParagraphOverride::LastLine) {
		out.lastLineAlignment = o.lastLineAlignment;
	}
	if (m & ecs::CParagraphOverride::BaselineGrid) {
		out.alignToBaselineGrid = o.alignToBaselineGrid;
		out.baselineGridFirstLineOnly = o.baselineGridFirstLineOnly;
	}
	if (m & ecs::CParagraphOverride::Color) {
		out.paint = entt::null;
		out.rgba = o.rgba;
	}
	if (m & ecs::CParagraphOverride::Tabs) {
		out.tabStops = o.tabStops;
	}
}

ecs::CLayoutParagraphStyle resolveParagraphVisual(MEcs& ecs, entt::entity storyStyle,
												  entt::entity block = entt::null) {
	ecs::CLayoutParagraphStyle out;
	out.fontSize = 10.f;
	out.leading = 13.f;
	out.spaceAfter = 6.f;
	out.rgba = {0.f, 0.f, 0.f, 1.f};

	std::vector<entt::entity> chain;
	entt::entity cur = layoutStyleForStory(ecs, storyStyle);
	int guard = 0;
	while (cur != entt::null && guard++ < 16) {
		if (!ecs.hasComponent<ecs::CLayoutParagraphStyle>(cur)) {
			break;
		}
		chain.push_back(cur);
		cur = ecs.getComponent<ecs::CLayoutParagraphStyle>(cur).basedOn;
	}
	for (int i = static_cast<int>(chain.size()) - 1; i >= 0; --i) {
		applyParagraphVisual(
			out, ecs.getComponent<ecs::CLayoutParagraphStyle>(chain[static_cast<size_t>(i)]));
	}
	applyPaintRgba(ecs, out.paint, out.rgba);
	if (block != entt::null && ecs.registry().valid(block) &&
		ecs.hasComponent<ecs::CParagraphOverride>(block)) {
		applyParagraphOverride(out, ecs.getComponent<ecs::CParagraphOverride>(block));
	}
	return out;
}

std::string joinRuns(const ecs::CStoryParagraph& p) {
	std::string out;
	for (const auto& r : p.runs) {
		out += r.text;
	}
	return out;
}

void ptToPage(const std::string& unit, float& size, float& lead, float& before, float& after) {
	if (unit == "in") {
		size /= 72.f;
		lead /= 72.f;
		before /= 72.f;
		after /= 72.f;
	} else if (unit == "mm") {
		const float k = 25.4f / 72.f;
		size *= k;
		lead *= k;
		before *= k;
		after *= k;
	}
}

ecs::CLayoutCharacterStyle resolveCharacterVisual(MEcs& ecs, entt::entity storyStyle) {
	ecs::CLayoutCharacterStyle out;
	std::vector<entt::entity> chain;
	entt::entity cur = layoutStyleForStory(ecs, storyStyle);
	int guard = 0;
	while (cur != entt::null && guard++ < 16) {
		if (!ecs.hasComponent<ecs::CLayoutCharacterStyle>(cur)) {
			break;
		}
		chain.push_back(cur);
		cur = ecs.getComponent<ecs::CLayoutCharacterStyle>(cur).basedOn;
	}
	for (int i = static_cast<int>(chain.size()) - 1; i >= 0; --i) {
		const auto& s = ecs.getComponent<ecs::CLayoutCharacterStyle>(chain[static_cast<size_t>(i)]);
		if (!s.name.empty()) {
			out.name = s.name;
		}
		if (s.font != entt::null) {
			out.font = s.font;
		}
		if (s.fontSize > 0.f) {
			out.fontSize = s.fontSize;
		}
		out.italic = s.italic;
		out.bold = s.bold;
		out.underline = s.underline;
		out.strikeThrough = s.strikeThrough;
		out.tracking = s.tracking;
		out.kerningMode = s.kerningMode;
		out.baselineShift = s.baselineShift;
		out.caseOption = s.caseOption;
		out.paint = s.paint;
		out.rgba = s.rgba;
	}
	applyPaintRgba(ecs, out.paint, out.rgba);
	return out;
}

std::string applyCase(std::string text, int caseOption) {
	if (caseOption == 1) {
		for (char& c : text) {
			c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
		}
	} else if (caseOption == 2 || caseOption == 3) {
		for (char& c : text) {
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
	}
	return text;
}

void dressText(MEcs& ecs, ComposeContext& cx, ecs::CText& t,
			   const ecs::CLayoutParagraphStyle& style, float fontSizePage,
			   entt::entity defaultFont, entt::entity charStyle) {
	t.fontSize = fontSizePage;
	t.rgba = style.rgba;
	t.font = (style.font != entt::null) ? style.font : defaultFont;
	t.useKerning = true;
	t.tracking = style.tracking;
	if (charStyle == entt::null) {
		return;
	}
	const auto ch = resolveCharacterVisual(ecs, charStyle);
	if (ch.font != entt::null) {
		t.font = ch.font;
	}
	if (ch.fontSize > 0.f) {
		t.fontSize =
			(style.fontSize > 0.f) ? (fontSizePage * (ch.fontSize / style.fontSize)) : fontSizePage;
	}
	if (ch.rgba.a > 0.f) {
		t.rgba = ch.rgba;
	}
	t.tracking += ch.tracking;
	t.useKerning = ch.kerningMode != 0;
	if (ch.caseOption != 0) {
		t.text = applyCase(t.text, ch.caseOption);
	}
	entt::entity emphasis = entt::null;
	if (ch.bold && ch.italic && cx.boldItalicFont != entt::null) {
		emphasis = cx.boldItalicFont;
	} else if (ch.bold && !ch.italic && cx.boldFont != entt::null) {
		emphasis = cx.boldFont;
	} else if (ch.italic && !ch.bold && cx.italicFont != entt::null) {
		emphasis = cx.italicFont;
	}
	// House Bold/Italic share the default face; swap those (and unset fonts)
	// to a real instance so PDF embed matches the screen. A style that named
	// its own face keeps it. No instance path: fall back to wght/ital axes.
	const bool canSwap =
		emphasis != entt::null && (ch.font == entt::null || ch.font == defaultFont);
	if (canSwap) {
		t.font = emphasis;
	} else if (ch.italic || ch.bold) {
		if (ch.italic) {
			t.axes.push_back({0x6974616c, 1.f}); // 'ital'
			t.features = t.features.empty() ? "ital" : t.features + ",ital";
		}
		if (ch.bold) {
			t.axes.push_back({0x77676874, 700.f}); // 'wght'
		}
	}
	if (ch.caseOption == 3) {
		t.features = t.features.empty() ? "smcp" : t.features + ",smcp";
	}
	t.underline = ch.underline;
	t.strikeThrough = ch.strikeThrough;
}

/// Frame-local (x, y) → page. Identity when the flow is not in a frame.
struct Pose2 {
	glm::mat4 toPage{1.f};
	glm::quat rot{1.f, 0.f, 0.f, 0.f};

	glm::vec2 map(float x, float y) const {
		const glm::vec4 p = toPage * glm::vec4(x, y, 0.f, 1.f);
		return {p.x, p.y};
	}

	void apply(ecs::CTransform& xf, float x, float y) const {
		const auto p = map(x, y);
		xf.position = {p.x, p.y, 0.f};
		if (std::abs(rot.x) + std::abs(rot.y) + std::abs(rot.z) > 1e-7f) {
			xf.setRotationQuat(rot);
		}
	}
};

entt::entity placeText(MEcs& ecs, ComposeContext& cx, entt::entity page, float x, float y,
					   const std::string& text, const ecs::CLayoutParagraphStyle& style,
					   float fontSizePage, entt::entity defaultFont, TextMeasure* measure,
					   entt::entity charStyle = entt::null, entt::entity storyBlock = entt::null,
					   const Pose2& pose = Pose2{}, float justifyTracking = 0.f) {
	auto e = ecs.createEntity("bake-text");
	ecs::CText t;
	t.text = text;
	// Page units - rigPdf multiplies by unit to pt (same convention as path geometry).
	dressText(ecs, cx, t, style, fontSizePage, defaultFont, charStyle);
	// Justification letterspace, on top of the style's tracking. PDF outline
	// emit already honours CText::tracking.
	if (justifyTracking != 0.f) {
		t.tracking += justifyTracking;
	}
	CLayoutBake bake;
	bake.storyBlock = storyBlock;
	bake.frame = cx.bakeFrame;
	bake.tableColumn = cx.tableColumn;
	bake.tableRow = cx.tableRow;
	if (measure) {
		bake.width = measure->width(ecs, t);
	}
	ecs.addComponent(e, t);
	// Exact ink: the style's paint entity rides the placed text so rigPdf
	// emits its cmyk / separation; CText.rgba stays the screen value.
	entt::entity inkPaint = style.paint;
	if (charStyle != entt::null) {
		const auto chPaint = resolveCharacterVisual(ecs, charStyle).paint;
		if (chPaint != entt::null) {
			inkPaint = chPaint;
		}
	}
	if (inkPaint != entt::null) {
		ecs::CPaintFill pf;
		pf.paint = inkPaint;
		ecs.addComponent(e, pf);
	}
	float ly = y;
	// Baseline shift rides the character style: positive raises the run.
	// Scale pt shift into page units via the paragraph's pt size.
	if (charStyle != entt::null && style.fontSize > 0.f) {
		const auto ch = resolveCharacterVisual(ecs, charStyle);
		if (ch.baselineShift != 0.f) {
			ly -= fontSizePage * (ch.baselineShift / style.fontSize);
		}
	}
	ecs::CTransform xf;
	pose.apply(xf, x, ly);
	ecs.addComponent(e, xf);
	ecs::CRelationship rel;
	rel.parent = page;
	ecs.addComponent(e, rel);
	ecs.addComponent(e, bake);
	attachLayer(ecs, cx, e, page);
	return e;
}

entt::entity placeSwatch(MEcs& ecs, ComposeContext& cx, entt::entity page, float x, float y,
						 float w, float h, const glm::vec4& rgba,
						 entt::entity storyBlock = entt::null, entt::entity paint = entt::null,
						 const Pose2& pose = Pose2{}) {
	auto e = ecs.createEntity("bake-swatch");
	ecs::CRectangle rect;
	rect.x = 0.f;
	rect.y = 0.f;
	rect.width = w;
	rect.height = h;
	ecs.addComponent(e, rect);
	ecs::CDrawStyle style;
	style.setFillColor(rgba.r, rgba.g, rgba.b, rgba.a);
	// Fill only — default strokeWidth is 1 page unit (1in / 1mm), which PDF
	// emits as a massive rule around every cell chip.
	style.hasStroke = false;
	ecs.addComponent(e, style);
	// Paint entity (CColor) rides along so rigPdf keeps exact cmyk / separation.
	if (paint != entt::null) {
		ecs::CPaintFill pf;
		pf.paint = paint;
		ecs.addComponent(e, pf);
	}
	ecs::CTransform xf;
	pose.apply(xf, x, y);
	ecs.addComponent(e, xf);
	ecs::CRelationship rel;
	rel.parent = page;
	ecs.addComponent(e, rel);
	CLayoutBake bake;
	bake.storyBlock = storyBlock;
	bake.frame = cx.bakeFrame;
	bake.tableColumn = cx.tableColumn;
	bake.tableRow = cx.tableRow;
	ecs.addComponent(e, bake);
	attachLayer(ecs, cx, e, page);
	return e;
}

entt::entity placeImage(MEcs& ecs, ComposeContext& cx, entt::entity page, float x, float y, float w,
						float h, const std::string& path, entt::entity storyBlock = entt::null,
						const Pose2& pose = Pose2{}) {
	auto e = ecs.createEntity("bake-image");
	ecs::CRectangle rect;
	rect.x = 0.f;
	rect.y = 0.f;
	rect.width = w;
	rect.height = h;
	ecs.addComponent(e, rect);
	ecs::CAssetRef ref;
	ref.kind = ecs::CAssetRef::Kind::Image;
	ref.path = path;
	ecs.addComponent(e, ref);
	ecs::CImageFit fit;
	fit.fit = ecs::CImageFit::Fit::Contain;
	ecs.addComponent(e, fit);
	ecs::CTransform xf;
	pose.apply(xf, x, y);
	ecs.addComponent(e, xf);
	ecs::CRelationship rel;
	rel.parent = page;
	ecs.addComponent(e, rel);
	CLayoutBake bake;
	bake.storyBlock = storyBlock;
	bake.frame = cx.bakeFrame;
	bake.tableColumn = cx.tableColumn;
	bake.tableRow = cx.tableRow;
	ecs.addComponent(e, bake);
	attachLayer(ecs, cx, e, page);
	return e;
}

std::string stripLayoutPrefix(const std::string& name) {
	static constexpr const char kPrefix[] = "layout-";
	constexpr size_t kLen = sizeof(kPrefix) - 1;
	if (name.size() > kLen && name.compare(0, kLen, kPrefix) == 0) {
		return name.substr(kLen);
	}
	return name;
}

void fillStoryStyleNames(MEcs& ecs) {
	for (auto e : ecs.view<ecs::CStoryParagraphStyle>()) {
		auto& s = ecs.getComponent<ecs::CStoryParagraphStyle>(e);
		if (s.name.empty()) {
			s.name = ecs.entityName(e);
		}
	}
	for (auto e : ecs.view<ecs::CStoryCharacterStyle>()) {
		auto& s = ecs.getComponent<ecs::CStoryCharacterStyle>(e);
		if (s.name.empty()) {
			s.name = ecs.entityName(e);
		}
	}
	for (auto e : ecs.view<ecs::CStoryFlow>()) {
		auto& f = ecs.getComponent<ecs::CStoryFlow>(e);
		if (f.name.empty()) {
			f.name = ecs.entityName(e);
		}
	}
	for (auto e : ecs.view<ecs::CLayoutParagraphStyle>()) {
		auto& s = ecs.getComponent<ecs::CLayoutParagraphStyle>(e);
		if (s.name.empty()) {
			if (s.storyStyle != entt::null && ecs.registry().valid(s.storyStyle)) {
				if (ecs.hasComponent<ecs::CStoryParagraphStyle>(s.storyStyle)) {
					s.name = ecs.getComponent<ecs::CStoryParagraphStyle>(s.storyStyle).name;
				}
				if (s.name.empty()) {
					s.name = ecs.entityName(s.storyStyle);
				}
			}
			if (s.name.empty()) {
				s.name = stripLayoutPrefix(ecs.entityName(e));
			}
		}
		if (s.paint != entt::null) {
			applyPaintRgba(ecs, s.paint, s.rgba);
		}
	}
	for (auto e : ecs.view<ecs::CLayoutCharacterStyle>()) {
		auto& s = ecs.getComponent<ecs::CLayoutCharacterStyle>(e);
		if (s.name.empty()) {
			if (s.storyStyle != entt::null && ecs.registry().valid(s.storyStyle)) {
				if (ecs.hasComponent<ecs::CStoryCharacterStyle>(s.storyStyle)) {
					s.name = ecs.getComponent<ecs::CStoryCharacterStyle>(s.storyStyle).name;
				}
				if (s.name.empty()) {
					s.name = ecs.entityName(s.storyStyle);
				}
			}
			if (s.name.empty()) {
				s.name = stripLayoutPrefix(ecs.entityName(e));
			}
		}
		if (s.paint != entt::null) {
			applyPaintRgba(ecs, s.paint, s.rgba);
		}
	}
}

struct StyleSpec {
	const char* storyName;
	float fontSize;
	float leading;
	float spaceBefore;
	float spaceAfter;
	int alignment;
};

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
		if (isMasterPage(ecs, e)) {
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
	const int printed = folioNumber(ecs.getComponent<ecs::CPage>(page));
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

ecs::CLayoutGrid* documentGrid(MEcs& ecs) {
	for (auto e : ecs.view<ecs::CLayoutGrid>()) {
		return &ecs.getComponent<ecs::CLayoutGrid>(e);
	}
	return nullptr;
}

float baselineIncrementPage(const ecs::CLayoutGrid& grid, const std::string& unit) {
	float inc = grid.baselineIncrement;
	float dummy = 0.f;
	ptToPage(unit.empty() ? "in" : unit, dummy, inc, dummy, dummy);
	return std::max(inc, 0.001f);
}

void snapCursorToBaseline(struct PlaceCtx& ctx, const ecs::CLayoutParagraphStyle& vis);

void ensureDefaultGrid(MEcs& ecs) {
	if (!ecs.view<ecs::CLayoutGrid>().empty()) {
		return;
	}
	auto e = ecs.createEntity("layout-grid");
	ecs::CLayoutGrid g;
	g.baselineEnabled = true;
	g.baselineStart = 0.f;
	g.baselineIncrement = 13.f;
	g.columns = 1;
	g.gutter = 12.f;
	ecs.addComponent(e, g);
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
	if (page == entt::null || isMasterPage(ecs, page)) {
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
	// Cover panel pages: match master side by panel label (Back/Spine/Front/…).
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
	const int printed = folioNumber(ecs.getComponent<ecs::CPage>(page));
	const bool verso = (printed % 2) == 0;
	const auto left = findMasterSide(ecs, 0);
	const auto right = findMasterSide(ecs, 1);
	const auto single = findMasterSide(ecs, 2);
	if (verso) {
		return left != entt::null ? left : (single != entt::null ? single : right);
	}
	return right != entt::null ? right : (single != entt::null ? single : left);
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

entt::entity clonePage(MEcs& ecs, const ecs::CPage& src, int index, entt::entity fromPage) {
	auto e = ecs.createEntity("page-" + std::to_string(index));
	ecs::CPage sheet = src;
	sheet.index = index;
	sheet.name = "Page " + std::to_string(index + 1);
	ecs.addComponent(e, sheet);
	ecs.addComponent(e, CLayoutOverflowPage{});
	if (fromPage != entt::null && ecs.hasComponent<ecs::CLayoutAppliedMaster>(fromPage)) {
		ecs.addComponent(e, ecs.getComponent<ecs::CLayoutAppliedMaster>(fromPage));
	}
	return e;
}

struct PlaceCtx {
	MEcs* ecs = nullptr;
	ComposeContext* cx = nullptr; ///< Compose state; set with ecs before bind()
	entt::entity page{entt::null};
	ecs::CPage spec;
	float cursorX = 0.f;
	float cursorY = 0.f;
	float contentW = 0.f;
	float contentBottom = 0.f;
	int overflows = 0;
	bool usingFrames = false;
	bool overset = false;
	bool fixedChain = false; ///< CLayoutFrameChain::fixed - never add pages past the last frame
	bool topSeated = false;	 ///< text frame: the region's first baseline has been set by ascent
	std::vector<entt::entity> chainFrames;
	int frameIndex = -1;
	int columnIndex = 0;
	int columnCount = 1;
	float columnGutter = 0.f;
	float frameX = 0.f;
	float frameY = 0.f;
	float frameW = 0.f;
	float frameH = 0.f;
	float insetL = 0.f;
	float insetR = 0.f;
	float insetT = 0.f;
	float insetB = 0.f;
	entt::entity chainMaster{entt::null};
	Pose2 pose; ///< frame-local → page; identity on a page-box flow

	void bindPageBox() {
		cursorX = spec.marginLeft;
		cursorY = spec.marginTop;
		contentW = spec.width - spec.marginLeft - spec.marginRight;
		contentBottom = spec.height - spec.marginBottom;
		pose = Pose2{};
		if (cx) {
			cx->bakeFrame = entt::null;
		}
	}

	void bind(entt::entity e) {
		page = e;
		spec = ecs->getComponent<ecs::CPage>(e);
		usingFrames = false;
		bindPageBox();
	}

	// Chains can thread frames across pages. Track the active frame's page so
	// baked items parent to the sheet they sit on - not the flow's start page.
	void rebindPageFrom(entt::entity frame) {
		if (frame == entt::null || !ecs->registry().valid(frame) ||
			!ecs->hasComponent<ecs::CRelationship>(frame)) {
			return;
		}
		const auto parent = ecs->getComponent<ecs::CRelationship>(frame).parent;
		if (parent == entt::null || parent == page || !ecs->hasComponent<ecs::CPage>(parent) ||
			isMasterPage(*ecs, parent)) {
			return;
		}
		page = parent;
		spec = ecs->getComponent<ecs::CPage>(parent);
	}

	void bindColumn() {
		const float innerW = std::max(0.f, frameW - insetL - insetR);
		const float gutters = columnGutter * static_cast<float>(std::max(0, columnCount - 1));
		const float colW = std::max(0.001f, (innerW - gutters) / static_cast<float>(columnCount));
		cursorX = frameX + insetL + (colW + columnGutter) * static_cast<float>(columnIndex);
		cursorY = frameY + insetT;
		topSeated = false;
		contentW = colW;
		contentBottom = frameY + frameH - insetB;
	}

	bool applyFrame(entt::entity f) {
		if (f == entt::null || !ecs->hasComponent<ecs::CRectangle>(f)) {
			return false;
		}
		const auto& r = ecs->getComponent<ecs::CRectangle>(f);
		pose = Pose2{};
		if (ecs->hasComponent<ecs::CTransform>(f)) {
			const auto& xf = ecs->getComponent<ecs::CTransform>(f);
			pose.toPage = xf.localMatrix();
			pose.rot = xf.rotation;
		}
		// Cursor stays in the frame's local box. `pose` carries it onto the page
		// (rotation, scale, shear) so a turned frame still wraps on its own axes.
		frameX = r.x;
		frameY = r.y;
		frameW = r.width;
		frameH = r.height;
		insetL = insetR = insetT = insetB = 0.f;
		columnCount = 1;
		columnGutter = 0.f;
		if (ecs->hasComponent<ecs::CTextFrame>(f)) {
			const auto& tf = ecs->getComponent<ecs::CTextFrame>(f);
			insetT = tf.insetTop;
			insetR = tf.insetRight;
			insetB = tf.insetBottom;
			insetL = tf.insetLeft;
			columnCount = std::max(1, tf.columns);
			columnGutter = tf.gutter;
		}
		columnIndex = 0;
		usingFrames = true;
		// Type lives on the same document layer and z as its frame, so a
		// later page item can sit in front of the story the way InDesign does.
		cx->bakeLayer = itemDocumentLayer(*ecs, f);
		if (cx->bakeLayer == entt::null) {
			cx->bakeLayer = defaultTextLayer(*ecs);
		}
		cx->bakeOrder =
			ecs->hasComponent<ecs::CLayer>(f) ? ecs->getComponent<ecs::CLayer>(f).order : -1;
		cx->bakeFrame = f;
		bindColumn();
		return true;
	}

	bool bindChain(entt::entity flow) {
		chainFrames.clear();
		frameIndex = -1;
		chainMaster = entt::null;
		usingFrames = false;
		overset = false;
		fixedChain = false;
		for (auto e : ecs->view<ecs::CLayoutFrameChain>()) {
			const auto& c = ecs->getComponent<ecs::CLayoutFrameChain>(e);
			if (c.story != flow) {
				continue;
			}
			chainMaster = c.master;
			fixedChain = c.fixed;
			for (auto f : c.frames) {
				if (f != entt::null && ecs->registry().valid(f) &&
					ecs->hasComponent<ecs::CRectangle>(f)) {
					chainFrames.push_back(f);
				}
			}
			break;
		}
		if (chainFrames.empty()) {
			return false;
		}
		frameIndex = 0;
		rebindPageFrom(chainFrames.front());
		return applyFrame(chainFrames.front());
	}

	entt::entity stampMasterFrames(entt::entity ontoPage) {
		if (chainMaster == entt::null || !ecs->registry().valid(chainMaster)) {
			return entt::null;
		}
		entt::entity first = entt::null;
		for (auto child : ecs->view<ecs::CRelationship>()) {
			if (ecs->getComponent<ecs::CRelationship>(child).parent != chainMaster) {
				continue;
			}
			if (!ecs->hasComponent<ecs::CTextFrame>(child) ||
				!ecs->hasComponent<ecs::CRectangle>(child)) {
				continue;
			}
			auto stamp = ecs->createEntity("master-text-frame");
			ecs->addComponent(stamp, ecs::CRelationship{ontoPage});
			ecs->addComponent(stamp, ecs->getComponent<ecs::CRectangle>(child));
			ecs->addComponent(stamp, ecs->getComponent<ecs::CTextFrame>(child));
			if (ecs->hasComponent<ecs::CTransform>(child)) {
				ecs->addComponent(stamp, ecs->getComponent<ecs::CTransform>(child));
			}
			if (ecs->hasComponent<ecs::CDrawStyle>(child)) {
				ecs->addComponent(stamp, ecs->getComponent<ecs::CDrawStyle>(child));
			}
			attachLayer(*ecs, *cx, stamp, ontoPage);
			chainFrames.push_back(stamp);
			if (first == entt::null) {
				first = stamp;
			}
		}
		return first;
	}

	void markOverset() {
		overflows = 500;
		overset = true;
	}

	void overflow() {
		if (usingFrames) {
			if (columnIndex + 1 < columnCount) {
				++columnIndex;
				bindColumn();
				return;
			}
			if (frameIndex + 1 < static_cast<int>(chainFrames.size())) {
				++frameIndex;
				rebindPageFrom(chainFrames[static_cast<size_t>(frameIndex)]);
				applyFrame(chainFrames[static_cast<size_t>(frameIndex)]);
				return;
			}
			if (fixedChain) {
				// Same exit as the page cap: callers already stop on it. No page is added.
				markOverset();
				return;
			}
		}
		if (overflows >= 500) {
			overset = true;
			return;
		}
		++overflows;
		const int insertAt = ecs->getComponent<ecs::CPage>(page).index + 1;
		for (auto e : ecs->view<ecs::CPage>()) {
			if (isMasterPage(*ecs, e)) {
				continue;
			}
			auto& p = ecs->getComponent<ecs::CPage>(e);
			if (p.index >= insertAt) {
				++p.index;
			}
		}
		page = clonePage(*ecs, spec, insertAt, page);
		spec = ecs->getComponent<ecs::CPage>(page);
		if (usingFrames) {
			const auto first = stampMasterFrames(page);
			if (first != entt::null) {
				frameIndex = static_cast<int>(chainFrames.size()) - 1;
				while (frameIndex > 0 && chainFrames[static_cast<size_t>(frameIndex)] != first) {
					--frameIndex;
				}
				applyFrame(first);
				return;
			}
			overset = true;
			usingFrames = false;
		}
		bindPageBox();
	}

	/// Skip remaining columns/frames on this page and move to the next page's first frame.
	void advancePage() {
		if (usingFrames) {
			const entt::entity leavePage = page;
			while (frameIndex + 1 < static_cast<int>(chainFrames.size())) {
				++frameIndex;
				rebindPageFrom(chainFrames[static_cast<size_t>(frameIndex)]);
				if (page != leavePage) {
					applyFrame(chainFrames[static_cast<size_t>(frameIndex)]);
					return;
				}
			}
			if (fixedChain) {
				markOverset();
				return;
			}
		}
		// Unchained (or chain without a later-page frame): invent a page.
		columnIndex = columnCount;
		if (usingFrames && frameIndex + 1 < static_cast<int>(chainFrames.size())) {
			// Same-page leftover frames: fall through to invent a page via overflow.
			frameIndex = static_cast<int>(chainFrames.size()) - 1;
		}
		overflow();
	}

	/// After this paragraph, following content starts on an odd (recto) or even (verso) page.
	void advanceToSide(bool wantOdd) {
		advancePage();
		for (int i = 0; i < 31 && !overset; ++i) {
			const bool isOdd = (folioNumber(spec) % 2) != 0;
			if (isOdd == wantOdd) {
				return;
			}
			advancePage();
		}
		if (!overset) {
			const bool isOdd = (folioNumber(spec) % 2) != 0;
			if (isOdd != wantOdd) {
				markOverset();
			}
		}
	}

	bool full(float lead) const { return cursorY + lead > contentBottom; }
};

void snapCursorToBaseline(PlaceCtx& ctx, const ecs::CLayoutParagraphStyle& vis) {
	if (!vis.alignToBaselineGrid) {
		return;
	}
	auto* grid = documentGrid(*ctx.ecs);
	if (!grid || !grid->baselineEnabled || grid->baselineIncrement <= 1e-4f) {
		return;
	}
	const float inc = baselineIncrementPage(*grid, ctx.spec.unit);
	const float start =
		ctx.spec.marginTop +
		(ctx.spec.unit == "in"
			 ? grid->baselineStart / 72.f
			 : (ctx.spec.unit == "mm" ? grid->baselineStart * 25.4f / 72.f : grid->baselineStart));
	if (ctx.cursorY <= start) {
		ctx.cursorY = start;
		return;
	}
	const float k = std::ceil((ctx.cursorY - start) / inc - 1e-4f);
	ctx.cursorY = start + k * inc;
}

struct StyledWord {
	std::string text;
	entt::entity style{entt::null};
	bool newline = false;
};

float measurePiece(MEcs& ecs, ComposeContext& cx, TextMeasure* measure,
				   const ecs::CLayoutParagraphStyle& vis, float sizeLocal, entt::entity defaultFont,
				   entt::entity charStyle, const std::string& text) {
	ecs::CText probe;
	probe.text = text;
	dressText(ecs, cx, probe, vis, sizeLocal, defaultFont, charStyle);
	if (measure) {
		return measure->width(ecs, probe);
	}
	return static_cast<float>(text.size()) * std::max(sizeLocal, 0.001f) * 0.5f;
}

/// Number gutter: right-align "1." / "20." on the same edge, then hang the text.
float listHang(MEcs& ecs, ComposeContext& cx, TextMeasure* measure,
			   const ecs::CLayoutParagraphStyle& vis, float sizeLocal, entt::entity defaultFont,
			   const std::string& prefix) {
	if (prefix.empty()) {
		return 0.f;
	}
	const float spaceW =
		measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, entt::null, " ");
	const float twoDigit =
		measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, entt::null, "20.");
	const float thisW =
		measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, entt::null, prefix);
	return std::max(twoDigit, thisW) + spaceW;
}

/// GREP styles: split unstyled paragraph text where a rule's regex matches and
/// hand the match to the rule's character style. Rules run in order; earlier
/// matches and authored run styles are never restyled. Invalid patterns are
/// skipped; matching is per run, so a match cannot straddle a style boundary.
/// Returns an empty vector when the style names no rules - caller keeps the
/// original runs in that case.
std::vector<ecs::StoryRun> applyGrepStyles(const ecs::CLayoutParagraphStyle& vis,
										   const std::vector<ecs::StoryRun>& runs) {
	std::vector<ecs::StoryRun> out;
	if (vis.grepRules.empty()) {
		return out;
	}
	// Compose is single-threaded; cache compiled patterns across paragraphs.
	static std::unordered_map<std::string, std::optional<std::regex>> cache;
	auto compiled = [](const std::string& pattern) -> const std::regex* {
		auto it = cache.find(pattern);
		if (it == cache.end()) {
			std::optional<std::regex> rx;
			try {
				rx.emplace(pattern, std::regex::ECMAScript);
			} catch (const std::regex_error&) {
				spdlog::warn("GREP style pattern does not compile: {}", pattern);
			}
			it = cache.emplace(pattern, std::move(rx)).first;
		}
		return it->second ? &*it->second : nullptr;
	};
	out = runs;
	for (const auto& rule : vis.grepRules) {
		if (rule.style == entt::null) {
			continue;
		}
		const std::regex* rx = compiled(rule.pattern);
		if (rx == nullptr) {
			continue;
		}
		std::vector<ecs::StoryRun> next;
		next.reserve(out.size());
		for (auto& run : out) {
			if (run.style != entt::null || run.text.empty()) {
				next.push_back(std::move(run));
				continue;
			}
			size_t last = 0;
			for (auto it = std::sregex_iterator(run.text.begin(), run.text.end(), *rx);
				 it != std::sregex_iterator(); ++it) {
				const auto& m = *it;
				if (m.length() == 0) {
					continue; // zero-width match cannot take a style
				}
				const auto pos = static_cast<size_t>(m.position());
				if (pos > last) {
					next.push_back({run.text.substr(last, pos - last), entt::null});
				}
				next.push_back({m.str(), rule.style});
				last = pos + static_cast<size_t>(m.length());
			}
			if (last == 0) {
				next.push_back(std::move(run)); // no match; run passes through
			} else if (last < run.text.size()) {
				next.push_back({run.text.substr(last), entt::null});
			}
		}
		out = std::move(next);
	}
	return out;
}

void emitWrapped(MEcs& ecs, ComposeContext& cx, PlaceCtx& ctx, TextMeasure* measure,
				 const std::vector<ecs::StoryRun>& runsIn, const std::string& prefix,
				 ecs::CLayoutParagraphStyle vis, float sizeLocal, float leadLocal,
				 float indentLocal, entt::entity defaultFont, int& placed,
				 entt::entity storyBlock = entt::null) {
	const std::vector<ecs::StoryRun> grepRuns = applyGrepStyles(vis, runsIn);
	const std::vector<ecs::StoryRun>& runs = vis.grepRules.empty() ? runsIn : grepRuns;
	// Atoms are break opportunities: a word is one atom; soft hyphens
	// (U+00AD) split a word into atoms that may break with a visible '-'.
	struct Atom {
		std::string text;
		entt::entity style{entt::null};
		float width = 0.f;
		bool spaceAfter = false;	///< inter-word gap follows this atom
		bool breakAfter = false;	///< the line may break after this atom
		bool hyphenAtBreak = false; ///< breaking here appends '-'
		float hyphenW = 0.f;
		bool newline = false; ///< hard line break marker
		bool tab = false;	  ///< jump to the next paragraph tab stop
		int glyphs = 0;
		float em = 0.f;
		float hangL = 0.f; ///< opening punctuation that may sit outside the measure
		float hangR = 0.f;
	};
	std::vector<Atom> atoms;
	auto pushWord = [&](const std::string& w, entt::entity style, bool spaceAfterWord) {
		if (w.empty()) {
			return;
		}
		std::vector<std::string> frags;
		std::string cur;
		for (size_t i = 0; i < w.size(); ++i) {
			if (static_cast<unsigned char>(w[i]) == 0xC2 && i + 1 < w.size() &&
				static_cast<unsigned char>(w[i + 1]) == 0xAD) {
				frags.push_back(cur);
				cur.clear();
				++i;
				continue;
			}
			cur.push_back(w[i]);
		}
		frags.push_back(cur);
		// No authored soft hyphens: ask the dictionary. Punctuation at the
		// edges stays attached; only the letter core hyphenates. A style
		// with hyphenate off skips the dictionary (soft hyphens still break).
		if (frags.size() == 1 && cx.hyphen != nullptr && vis.hyphenate) {
			const std::string whole = frags.front();
			size_t s = 0;
			size_t e = whole.size();
			while (s < e && !std::isalpha(static_cast<unsigned char>(whole[s]))) {
				++s;
			}
			while (e > s && !std::isalpha(static_cast<unsigned char>(whole[e - 1]))) {
				--e;
			}
			if (e > s) {
				const auto cuts = cx.hyphen->breaks(whole.substr(s, e - s));
				if (!cuts.empty()) {
					frags.clear();
					size_t prev = 0;
					for (const size_t cut : cuts) {
						frags.push_back(whole.substr(prev, s + cut - prev));
						prev = s + cut;
					}
					frags.push_back(whole.substr(prev));
				}
			}
		}
		for (size_t i = 0; i < frags.size(); ++i) {
			if (frags[i].empty()) {
				continue;
			}
			Atom a;
			a.text = frags[i];
			a.style = style;
			const bool last = (i + 1 == frags.size());
			a.spaceAfter = last ? spaceAfterWord : false;
			a.breakAfter = last ? spaceAfterWord : true;
			a.hyphenAtBreak = !last;
			atoms.push_back(std::move(a));
		}
	};
	const float hang = listHang(ecs, cx, measure, vis, sizeLocal, defaultFont, prefix);
	const float prefixW = prefix.empty() ? 0.f
										 : measurePiece(ecs, cx, measure, vis, sizeLocal,
														defaultFont, entt::null, prefix);
	const float spaceForGutter =
		measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, entt::null, " ");
	const float gutter = hang > 0.f ? hang - spaceForGutter : 0.f;
	bool openWord = false;
	for (const auto& run : runs) {
		std::string cur;
		for (char c : run.text) {
			if (c == '\n') {
				if (!cur.empty()) {
					pushWord(cur, run.style, true);
					cur.clear();
				} else if (openWord && !atoms.empty()) {
					atoms.back().spaceAfter = true;
					atoms.back().breakAfter = true;
				}
				openWord = false;
				Atom nl;
				nl.newline = true;
				atoms.push_back(nl);
			} else if (c == '\t') {
				if (!cur.empty()) {
					pushWord(cur, run.style, true);
					cur.clear();
				} else if (openWord && !atoms.empty()) {
					atoms.back().spaceAfter = true;
					atoms.back().breakAfter = true;
				}
				openWord = false;
				Atom tab;
				tab.tab = true;
				tab.style = run.style;
				tab.breakAfter = true;
				atoms.push_back(tab);
			} else if (std::isspace(static_cast<unsigned char>(c))) {
				if (!cur.empty()) {
					pushWord(cur, run.style, true);
					cur.clear();
				} else if (openWord && !atoms.empty()) {
					atoms.back().spaceAfter = true;
					atoms.back().breakAfter = true;
				}
				openWord = false;
			} else {
				cur.push_back(c);
			}
		}
		if (!cur.empty()) {
			pushWord(cur, run.style, false);
			openWord = true;
		}
	}
	if (openWord && !atoms.empty()) {
		atoms.back().spaceAfter = true;
		atoms.back().breakAfter = true;
	}
	std::unordered_map<entt::entity, float> emCache;
	auto emFor = [&](entt::entity style) {
		const auto found = emCache.find(style);
		if (found != emCache.end()) {
			return found->second;
		}
		ecs::CText probe;
		probe.text = "n";
		dressText(ecs, cx, probe, vis, sizeLocal, defaultFont, style);
		emCache.emplace(style, probe.fontSize);
		return probe.fontSize;
	};
	auto measureAtom = [&](Atom& a) {
		if (a.newline || a.tab || a.text.empty()) {
			return;
		}
		a.width = measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, a.style, a.text);
		a.glyphs = utf8Glyphs(a.text);
		a.em = emFor(a.style);
		a.hangL = 0.f;
		a.hangR = 0.f;
		if (!vis.opticalMargin || a.glyphs <= 0) {
			return;
		}
		size_t next = 0;
		const uint32_t first = utf8CpAt(a.text, 0, next);
		size_t lastAt = 0;
		for (size_t i = 0; i < a.text.size();) {
			lastAt = i;
			const size_t n = utf8NextAt(a.text, i);
			if (n <= i) {
				break;
			}
			i = n;
		}
		size_t ln = 0;
		const uint32_t last = utf8CpAt(a.text, lastAt, ln);
		const float open = hangOpenFactor(first);
		const float close = hangCloseFactor(last);
		if (open > 0.f) {
			a.hangL = open * measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, a.style,
										  a.text.substr(0, utf8NextAt(a.text, 0)));
		}
		if (close > 0.f) {
			a.hangR = close * measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, a.style,
										   a.text.substr(lastAt));
		}
	};
	for (auto& a : atoms) {
		measureAtom(a);
		if (a.hyphenAtBreak) {
			a.hyphenW = measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, a.style, "-");
		}
	}
	// Words wider than the column split at character fits (no hyphen glyph),
	// measured against the entry region - same policy as the old greedy path.
	{
		const float availBody0 =
			std::max(ctx.contentW - vis.leftIndent - hang - vis.rightIndent, 0.001f);
		for (size_t i = 0; i < atoms.size(); ++i) {
			if (atoms[i].newline || atoms[i].width <= availBody0) {
				continue;
			}
			ecs::CText probe;
			probe.text = atoms[i].text;
			dressText(ecs, cx, probe, vis, sizeLocal, defaultFont, atoms[i].style);
			const auto parts = measure ? measure->wrapPlain(ecs, probe, availBody0)
									   : std::vector<std::string>{atoms[i].text};
			if (parts.size() <= 1) {
				continue;
			}
			const Atom src = atoms[i];
			std::vector<Atom> repl;
			for (size_t p = 0; p < parts.size(); ++p) {
				Atom n;
				n.text = parts[p];
				n.style = src.style;
				measureAtom(n);
				const bool last = (p + 1 == parts.size());
				n.spaceAfter = last ? src.spaceAfter : false;
				n.breakAfter = true;
				n.hyphenAtBreak = last ? src.hyphenAtBreak : false;
				n.hyphenW = src.hyphenW;
				repl.push_back(std::move(n));
			}
			atoms.erase(atoms.begin() + static_cast<std::ptrdiff_t>(i));
			atoms.insert(atoms.begin() + static_cast<std::ptrdiff_t>(i), repl.begin(), repl.end());
			i += repl.size() - 1;
		}
	}

	// Runt keep: the style's keepLastWords glues the paragraph's final words
	// - and any hyphen opportunities inside them - into one unbreakable tail,
	// so the last line never carries a lone word.
	if (vis.keepLastWords > 1 && !atoms.empty()) {
		size_t segStart = 0;
		for (size_t i = atoms.size(); i-- > 0;) {
			if (atoms[i].newline) {
				segStart = i + 1;
				break;
			}
		}
		if (segStart < atoms.size()) {
			const size_t lastIdx = atoms.size() - 1;
			size_t s = lastIdx;
			int gaps = 0;
			while (s > segStart) {
				if (atoms[s - 1].spaceAfter) {
					if (gaps + 1 >= vis.keepLastWords) {
						break; // s starts the first kept word
					}
					++gaps;
				}
				--s;
			}
			for (size_t i = s; i < lastIdx; ++i) {
				atoms[i].breakAfter = false;
				atoms[i].hyphenAtBreak = false;
			}
		}
	}

	struct LineItem {
		std::string text;
		entt::entity style{entt::null};
		float width = 0.f;
		bool tab = false;
		bool spaceAfter = true;
		int glyphs = 0;
		float em = 0.f;
		float hangL = 0.f;
		float hangR = 0.f;
	};

	auto tabStep = [&]() { return ctx.spec.unit == "mm" ? 12.7f : 0.5f; };
	auto nextTabX = [&](float xFromContent) {
		float best = -1.f;
		for (const auto& stop : vis.tabStops) {
			if (stop.position > xFromContent + 1e-4f && (best < 0.f || stop.position < best)) {
				best = stop.position;
			}
		}
		if (best >= 0.f) {
			return best;
		}
		const float step = std::max(tabStep(), 0.05f);
		return (std::floor(xFromContent / step) + 1.f) * step;
	};
	auto tabAt = [&](float xFromContent) -> const ecs::STabStop* {
		const ecs::STabStop* best = nullptr;
		for (const auto& stop : vis.tabStops) {
			if (stop.position > xFromContent + 1e-4f && (!best || stop.position < best->position)) {
				best = &stop;
			}
		}
		return best;
	};
	std::vector<LineItem> line;
	bool firstLine = true;
	const float spaceW =
		measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, entt::null, " ");

	auto lineWidth = [&]() {
		float w = 0.f;
		for (size_t i = 0; i < line.size(); ++i) {
			if (line[i].tab) {
				const float dest = nextTabX(w);
				w = std::max(w, dest);
				continue;
			}
			if (i > 0 && !line[i - 1].tab && line[i - 1].spaceAfter) {
				w += spaceW;
			}
			w += line[i].width;
		}
		return w;
	};

	auto flushLine = [&](bool lastOfPara) {
		if (line.empty()) {
			return;
		}
		if (cx.captureLines && cx.captured) {
			std::string s;
			bool prevSpace = false;
			for (const auto& it : line) {
				if (it.tab || it.text.empty()) {
					continue;
				}
				if (!s.empty() && prevSpace) {
					s += ' ';
				}
				s += it.text;
				prevSpace = it.spaceAfter;
			}
			cx.captured->push_back(s.empty() ? std::string(" ") : std::move(s));
			ctx.cursorY += leadLocal;
			line.clear();
			firstLine = false;
			return;
		}
		// A text frame's first line sits by its ascent, not its leading: a short
		// frame still shows a line whose leading is taller than the frame.
		// Ink still has to stay inside: descenders (~0.28em) hang below the baseline.
		auto roomForLine = [&]() {
			const float inkBottom = ctx.cursorY + sizeLocal * 0.28f;
			const bool firstAscentSeat = ctx.usingFrames && !ctx.topSeated &&
										 ctx.cursorY <= ctx.frameY + ctx.insetT + 1e-4f &&
										 ctx.contentBottom - ctx.cursorY >= sizeLocal * 0.7f;
			if (ctx.usingFrames && inkBottom > ctx.contentBottom + 1e-4f && !firstAscentSeat) {
				return false;
			}
			if (!ctx.full(leadLocal)) {
				return true;
			}
			return firstAscentSeat;
		};
		if (!roomForLine()) {
			ctx.overflow();
		}
		if (!roomForLine()) {
			line.clear();
			return;
		}
		if (ctx.usingFrames && !ctx.topSeated) {
			// InDesign's default first-baseline offset: the first baseline hangs one
			// ascent below the frame's top inset, whatever the leading.
			ctx.topSeated = true;
			float asc = 0.f;
			for (const auto& it : line) {
				if (it.tab || !measure) {
					continue;
				}
				ecs::CText probe;
				probe.text = it.text;
				dressText(ecs, cx, probe, vis, sizeLocal, defaultFont, it.style);
				asc = std::max(asc, measure->ascent(ecs, probe));
			}
			if (asc <= 0.f) {
				asc = sizeLocal * 0.8f;
			}
			ctx.cursorY = std::max(ctx.cursorY, ctx.frameY + ctx.insetT + asc);
		}
		const float indent = (firstLine ? indentLocal : 0.f) + vis.leftIndent + hang;
		const float avail = std::max(ctx.contentW - indent - vis.rightIndent, 0.001f);
		const float used = lineWidth();
		float x = ctx.cursorX + indent;
		float extraGap = 0.f;
		float letterTrack = 0.f;
		const int align = lastOfPara ? vis.lastLineAlignment : vis.alignment;
		const bool justify = (lastOfPara ? (vis.lastLineAlignment == 3) : (vis.alignment == 3));
		const float desiredSpace = spaceW * (vis.wordSpacingDesired / 100.f);
		const float minSpace = spaceW * (vis.wordSpacingMin / 100.f);
		const float maxSpace = spaceW * (vis.wordSpacingMax / 100.f);
		int lineWordGaps = 0;
		for (size_t i = 0; i + 1 < line.size(); ++i) {
			if (!line[i].tab && line[i].spaceAfter) {
				++lineWordGaps;
			}
		}
		const float usedDesired = used + (desiredSpace - spaceW) * static_cast<float>(lineWordGaps);
		bool hasTab = false;
		for (const auto& it : line) {
			if (it.tab) {
				hasTab = true;
				break;
			}
		}
		float hangL = 0.f;
		float hangR = 0.f;
		if (vis.opticalMargin) {
			for (const auto& it : line) {
				if (!it.tab) {
					hangL = it.hangL;
					break;
				}
			}
			for (size_t i = line.size(); i-- > 0;) {
				if (!line[i].tab) {
					hangR = line[i].hangR;
					break;
				}
			}
		}
		const bool meetLeft = align != 2;
		const bool meetRight = justify || align == 1 || align == 2 || used >= avail - 1e-3f;
		if (!meetLeft) {
			hangL = 0.f;
		}
		if (!meetRight) {
			hangR = 0.f;
		}
		if (!justify) {
			if (align == 1) {
				const float body = std::max(0.f, used - hangL - hangR);
				x += (avail - body) * 0.5f - hangL;
			} else if (align == 2) {
				x += avail - used + hangR;
			} else {
				x -= hangL;
			}
		} else {
			x -= hangL;
			if (!hasTab) {
				const int wordGaps = lineWordGaps;
				const float extra = avail - usedDesired + hangL + hangR;
				float wordUse = 0.f;
				if (wordGaps > 0 && std::fabs(extra) > 1e-6f) {
					if (extra > 0.f) {
						const float room =
							std::max(0.f, maxSpace - desiredSpace) * static_cast<float>(wordGaps);
						wordUse = std::min(extra, room);
					} else {
						const float room =
							std::max(0.f, desiredSpace - minSpace) * static_cast<float>(wordGaps);
						wordUse = -std::min(-extra, room);
					}
				}
				if (wordGaps > 0) {
					extraGap = (desiredSpace + wordUse / static_cast<float>(wordGaps)) - spaceW;
				}
				const float remain = extra - wordUse;
				float gapEm = 0.f;
				for (const auto& it : line) {
					if (it.tab || it.glyphs < 2) {
						continue;
					}
					gapEm += static_cast<float>(it.glyphs - 1) * it.em;
				}
				const float letterLo = std::min(vis.letterSpacingMin, vis.letterSpacingMax);
				const float letterHi = std::max(vis.letterSpacingMin, vis.letterSpacingMax);
				if (gapEm > 1e-6f && std::fabs(remain) > 1e-5f) {
					float t = remain * 1000.f / gapEm;
					if (t > 0.f) {
						t = std::min(t, std::max(0.f, letterHi));
					} else {
						t = std::max(t, std::min(0.f, letterLo));
					}
					letterTrack = t;
				}
			}
		}
		auto letterPad = [&](const LineItem& it) {
			if (letterTrack == 0.f || it.tab || it.glyphs < 2) {
				return 0.f;
			}
			return static_cast<float>(it.glyphs - 1) * it.em * (letterTrack / 1000.f);
		};
		if (!vis.baselineGridFirstLineOnly || firstLine) {
			snapCursorToBaseline(ctx, vis);
		}
		if (firstLine && !prefix.empty()) {
			const float numX = ctx.cursorX + vis.leftIndent + (gutter - prefixW);
			placeText(ecs, cx, ctx.page, numX, ctx.cursorY, prefix, vis, sizeLocal, defaultFont,
					  measure, entt::null, storyBlock, ctx.pose);
			++placed;
		}
		if (hasTab) {
			float x = ctx.cursorX + indent - hangL;
			size_t i = 0;
			while (i < line.size()) {
				if (line[i].tab) {
					const float from = x - ctx.cursorX;
					const auto* stop = tabAt(from);
					const float dest = nextTabX(from);
					++i;
					std::string chunk;
					entt::entity chunkStyle = entt::null;
					float chunkW = 0.f;
					bool prevSpace = false;
					while (i < line.size() && !line[i].tab) {
						if (!chunk.empty() && prevSpace) {
							chunk += ' ';
							chunkW += spaceW;
						}
						chunk += line[i].text;
						chunkW += line[i].width;
						chunkStyle = line[i].style;
						prevSpace = line[i].spaceAfter;
						++i;
					}
					if (stop && !stop->leader.empty() && dest > from + 1e-4f) {
						const float room = dest - from;
						const float lw = measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont,
													  entt::null, stop->leader);
						if (lw > 1e-4f) {
							const int n = std::max(0, static_cast<int>(room / lw));
							std::string fill;
							fill.reserve(stop->leader.size() * static_cast<size_t>(n));
							for (int k = 0; k < n; ++k) {
								fill += stop->leader;
							}
							if (!fill.empty()) {
								placeText(ecs, cx, ctx.page, ctx.cursorX + from, ctx.cursorY, fill,
										  vis, sizeLocal, defaultFont, measure, entt::null,
										  storyBlock, ctx.pose);
								++placed;
							}
						}
					}
					float tx = ctx.cursorX + dest;
					const int ta = stop ? stop->alignment : 0;
					if (ta == 1) {
						tx -= chunkW * 0.5f;
					} else if (ta == 2) {
						tx -= chunkW;
					} else if (ta == 3) {
						const std::string on =
							(stop && !stop->alignOn.empty()) ? stop->alignOn : ".";
						const auto dot = chunk.find(on);
						const std::string pre =
							dot == std::string::npos ? chunk : chunk.substr(0, dot);
						tx -= measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont,
										   chunkStyle, pre);
					}
					if (!chunk.empty()) {
						placeText(ecs, cx, ctx.page, tx, ctx.cursorY, chunk, vis, sizeLocal,
								  defaultFont, measure, chunkStyle, storyBlock, ctx.pose);
						++placed;
					}
					x = tx + chunkW;
					continue;
				}
				placeText(ecs, cx, ctx.page, x, ctx.cursorY, line[i].text, vis, sizeLocal,
						  defaultFont, measure, line[i].style, storyBlock, ctx.pose);
				x += line[i].width + (line[i].spaceAfter ? spaceW : 0.f);
				++placed;
				++i;
			}
			ctx.cursorY += leadLocal;
			line.clear();
			firstLine = false;
			return;
		}
		if (std::fabs(extraGap) > 1e-5f || std::fabs(letterTrack) > 1e-5f) {
			for (size_t i = 0; i < line.size(); ++i) {
				placeText(ecs, cx, ctx.page, x, ctx.cursorY, line[i].text, vis, sizeLocal,
						  defaultFont, measure, line[i].style, storyBlock, ctx.pose, letterTrack);
				x += line[i].width + letterPad(line[i]);
				if (i + 1 < line.size() && line[i].spaceAfter) {
					x += spaceW + extraGap;
				}
				++placed;
			}
		} else {
			std::string acc;
			entt::entity accStyle = line.front().style;
			bool needSpace = false;
			auto emitAcc = [&]() {
				if (acc.empty()) {
					return;
				}
				const float w =
					measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, accStyle, acc);
				placeText(ecs, cx, ctx.page, x, ctx.cursorY, acc, vis, sizeLocal, defaultFont,
						  measure, accStyle, storyBlock, ctx.pose);
				x += w;
				++placed;
				acc.clear();
			};
			for (size_t i = 0; i < line.size(); ++i) {
				if (line[i].style != accStyle) {
					emitAcc();
					if (needSpace) {
						x += spaceW;
						needSpace = false;
					}
					accStyle = line[i].style;
				}
				if (!acc.empty() && needSpace) {
					acc += ' ';
				}
				acc += line[i].text;
				needSpace = line[i].spaceAfter;
			}
			emitAcc();
		}
		ctx.cursorY += leadLocal;
		line.clear();
		firstLine = false;
	};

	// Paragraph-optimal line breaking (Knuth-Plass total-fit): pick the break
	// set with the least accumulated demerits instead of first-fit per line.
	struct Chosen {
		size_t end = 0; ///< one past the line's last atom
		bool hyphen = false;
	};
	const bool justifyBody = (vis.alignment == 3);
	const float desiredSp = spaceW * (vis.wordSpacingDesired / 100.f);
	const float minSp = spaceW * (vis.wordSpacingMin / 100.f);
	const float maxSp = spaceW * (vis.wordSpacingMax / 100.f);
	const float stretchPer = justifyBody ? std::max(maxSp - desiredSp, spaceW * 0.05f) : spaceW;
	const float shrinkPer = justifyBody ? std::max(desiredSp - minSp, 0.f) : 0.f;
	const float letterLo = std::min(vis.letterSpacingMin, vis.letterSpacingMax);
	const float letterHi = std::max(vis.letterSpacingMin, vis.letterSpacingMax);
	const float letterHiU = std::max(0.f, letterHi) / 1000.f;
	const float letterLoU = std::max(0.f, -letterLo) / 1000.f;

	auto kpBreak = [&](size_t begin, size_t end, float availFirst, float availBody,
					   bool paraStart) {
		std::vector<Chosen> result;
		const size_t n = end - begin;
		if (n == 0) {
			return result;
		}
		constexpr float kInf = 1e30f;
		struct Node {
			float dem = kInf;
			int prev = -1;
			bool hyphen = false;
		};
		std::vector<Node> nodes(n + 1);
		nodes[0].dem = 0.f;
		for (size_t i = 0; i < n; ++i) {
			if (nodes[i].dem >= kInf) {
				continue;
			}
			const float avail = (i == 0 && paraStart) ? availFirst : availBody;
			float w = 0.f;
			int gaps = 0;
			float letterStretchAcc = 0.f;
			float letterShrinkAcc = 0.f;
			bool sawTab = false;
			bool relaxed = false;
			const float edgeL = vis.opticalMargin ? atoms[begin + i].hangL : 0.f;
			for (size_t j = i; j < n; ++j) {
				const auto& a = atoms[begin + j];
				if (a.tab) {
					sawTab = true;
					const float lineIndent =
						((i == 0 && paraStart) ? indentLocal : 0.f) + vis.leftIndent + hang;
					w = std::max(w, nextTabX(lineIndent + w) - lineIndent);
				} else {
					if (j > i && atoms[begin + j - 1].spaceAfter && !atoms[begin + j - 1].tab) {
						w += desiredSp;
						++gaps;
					}
					w += a.width;
					int lg = std::max(0, a.glyphs - 1);
					if (j > i) {
						const auto& prev = atoms[begin + j - 1];
						if (!prev.spaceAfter && !prev.tab && !prev.newline) {
							++lg;
						}
					}
					letterStretchAcc += static_cast<float>(lg) * a.em * letterHiU;
					letterShrinkAcc += static_cast<float>(lg) * a.em * letterLoU;
				}
				const bool lastL = (j + 1 == n);
				if (!a.breakAfter && !lastL) {
					continue;
				}
				const bool hyph = a.hyphenAtBreak && !lastL;
				const float lineW = w + (hyph ? a.hyphenW : 0.f);
				float ls = letterStretchAcc;
				float lsh = letterShrinkAcc;
				if (hyph) {
					ls += a.em * letterHiU;
					lsh += a.em * letterLoU;
				}
				const bool useLetter = justifyBody && !sawTab;
				const float stretch =
					spaceW * 0.5f + stretchPer * static_cast<float>(gaps) + (useLetter ? ls : 0.f);
				const float shrink = shrinkPer * static_cast<float>(gaps) + (useLetter ? lsh : 0.f);
				const float edgeR = vis.opticalMargin ? (hyph ? 0.7f * a.hyphenW : a.hangR) : 0.f;
				const float diff = avail + edgeL + edgeR - lineW;
				const bool overfull = diff < -shrink;
				if (overfull && relaxed) {
					break; // longer lines only get worse
				}
				float badness;
				if (overfull) {
					// Emergency: keep composing. Dearer than any short line (ragged
					// lines top out near 6400), so a line that can wrap always wraps
					// and only an unbreakable word runs over.
					badness = 100000.f - diff;
				} else if (lastL && !(justifyBody && vis.lastLineAlignment == 3)) {
					badness = 0.f; // ragged last line is free
				} else {
					const float r =
						(diff >= 0.f) ? diff / stretch : diff / std::max(shrink, 0.001f);
					const float ar = std::min(std::fabs(r), 4.f);
					badness = 100.f * ar * ar * ar;
				}
				float dem = (10.f + badness) * (10.f + badness);
				if (hyph) {
					dem += 4900.f;
					if (nodes[i].hyphen) {
						dem += 3000.f; // consecutive hyphenated lines
					}
				}
				if (nodes[i].dem + dem < nodes[j + 1].dem) {
					nodes[j + 1].dem = nodes[i].dem + dem;
					nodes[j + 1].prev = static_cast<int>(i);
					nodes[j + 1].hyphen = hyph;
				}
				relaxed = true;
				if (overfull) {
					break;
				}
			}
		}
		std::vector<Chosen> rev;
		int cur = static_cast<int>(n);
		int guard = 0;
		while (cur > 0 && guard++ < static_cast<int>(n) + 2) {
			rev.push_back(
				{begin + static_cast<size_t>(cur), nodes[static_cast<size_t>(cur)].hyphen});
			cur = nodes[static_cast<size_t>(cur)].prev;
		}
		result.assign(rev.rbegin(), rev.rend());
		return result;
	};

	auto emitLine = [&](size_t ls, size_t le, bool hyph, bool lastOfPara) {
		line.clear();
		LineItem item;
		bool open = false;
		auto flushItem = [&]() {
			if (open) {
				line.push_back(item);
				item = LineItem{};
				open = false;
			}
		};
		for (size_t k = ls; k < le; ++k) {
			const auto& a = atoms[k];
			if (a.tab) {
				flushItem();
				LineItem tab;
				tab.tab = true;
				tab.spaceAfter = false;
				tab.style = a.style;
				line.push_back(tab);
				continue;
			}
			if (open && item.style != a.style) {
				item.spaceAfter = false;
				flushItem();
			}
			if (!open) {
				item.text = a.text;
				item.style = a.style;
				item.width = a.width;
				item.glyphs = a.glyphs;
				item.em = a.em;
				item.hangL = a.hangL;
				item.hangR = a.hangR;
				item.spaceAfter = false;
				open = true;
			} else {
				item.text += a.text;
				item.width += a.width;
				item.glyphs += a.glyphs;
				item.hangR = a.hangR;
			}
			const bool lineEnd = (k + 1 == le);
			if (a.spaceAfter || lineEnd) {
				if (lineEnd && hyph) {
					item.text += '-';
					item.width += a.hyphenW;
					item.glyphs += 1;
					item.hangR = vis.opticalMargin ? 0.7f * a.hyphenW : 0.f;
				}
				item.spaceAfter = a.spaceAfter;
				flushItem();
			}
		}
		flushItem();
		flushLine(lastOfPara);
	};

	// Hard-break segments; per region: break, keep-check, place.
	std::vector<std::pair<size_t, size_t>> segments;
	{
		size_t s = 0;
		for (size_t i = 0; i <= atoms.size(); ++i) {
			if (i == atoms.size() || atoms[i].newline) {
				segments.push_back({s, i});
				s = i + 1;
			}
		}
	}
	const int keepFirst = std::max(0, vis.keepFirstLines);
	const int keepLast = std::max(0, vis.keepLastLines);
	for (size_t si = 0; si < segments.size(); ++si) {
		size_t pos = segments[si].first;
		const size_t segEnd = segments[si].second;
		if (pos >= segEnd) {
			if (segments.size() > 1) {
				ctx.cursorY += leadLocal * 0.5f; // blank forced line
			}
			continue;
		}
		int guard = 0;
		while (pos < segEnd && guard++ < 200) {
			const bool paraStart = firstLine;
			const float indent = (paraStart ? indentLocal : 0.f) + vis.leftIndent + hang;
			const float availFirst = std::max(ctx.contentW - indent - vis.rightIndent, 0.001f);
			const float availBody =
				std::max(ctx.contentW - vis.leftIndent - hang - vis.rightIndent, 0.001f);
			const auto lines = kpBreak(pos, segEnd, availFirst, availBody, paraStart);
			if (lines.empty()) {
				break;
			}
			const int total = static_cast<int>(lines.size());
			int fitNow = static_cast<int>(std::floor(
				(ctx.contentBottom - ctx.cursorY) / std::max(leadLocal, 0.0001f) + 1e-4f));
			fitNow = std::max(fitNow, 0);
			if (fitNow == 0 && ctx.usingFrames && !ctx.topSeated &&
				ctx.cursorY <= ctx.frameY + ctx.insetT + 1e-4f &&
				ctx.contentBottom - ctx.cursorY >= sizeLocal * 0.7f) {
				// A text frame's first line sits by its ascent, not its leading:
				// a short frame still shows a line whose leading is taller than the frame.
				fitNow = 1;
			}
			int emitN = total;
			bool splitHere = false;
			if (fitNow < total) {
				// Keeps: enough lines on both sides of the break, else move on.
				// A fixed chain never moves text to another region, so keeps do not apply.
				if (!ctx.fixedChain && fitNow < std::min(keepFirst, total) && ctx.overflows < 500) {
					const auto beforePage = ctx.page;
					const float beforeY = ctx.cursorY;
					ctx.overflow();
					if (ctx.page == beforePage && ctx.cursorY == beforeY) {
						break; // overset - nothing more fits anywhere
					}
					continue;
				}
				emitN = fitNow;
				const int carried = total - emitN;
				if (!ctx.fixedChain && keepLast > 0 && carried > 0 && carried < keepLast) {
					emitN = std::max(total - keepLast, std::min(keepFirst, total));
				}
				if (emitN <= 0) {
					const auto beforePage = ctx.page;
					const float beforeY = ctx.cursorY;
					ctx.overflow();
					if (ctx.page == beforePage && ctx.cursorY == beforeY) {
						break;
					}
					continue;
				}
				splitHere = true;
			}
			const float planW = ctx.contentW;
			for (int li = 0; li < emitN; ++li) {
				const size_t le = lines[static_cast<size_t>(li)].end;
				const bool lastOfPara = (si + 1 == segments.size()) && (le == segEnd);
				emitLine(pos, le, lines[static_cast<size_t>(li)].hyphen, lastOfPara);
				pos = le;
				if (ctx.contentW != planW) {
					break; // region changed under us - re-break the rest
				}
			}
			if (splitHere && pos < segEnd && ctx.contentW == planW) {
				ctx.overflow(); // widow keep: push the tail to the next region
			}
		}
	}
}

/** @brief Count wrapped lines for a paragraph without placing text. */
int countWrappedLines(MEcs& ecs, ComposeContext& cx, TextMeasure* measure, float contentW,
					  const std::vector<ecs::StoryRun>& runsIn, const std::string& prefix,
					  const ecs::CLayoutParagraphStyle& vis, float sizeLocal, float indentLocal,
					  entt::entity defaultFont) {
	const std::vector<ecs::StoryRun> grepRuns = applyGrepStyles(vis, runsIn);
	const std::vector<ecs::StoryRun>& runs = vis.grepRules.empty() ? runsIn : grepRuns;
	std::vector<StyledWord> words;
	auto pushWord = [&](std::string w, entt::entity style) {
		if (!w.empty()) {
			words.push_back({std::move(w), style, false});
		}
	};
	const float hang = listHang(ecs, cx, measure, vis, sizeLocal, defaultFont, prefix);
	for (const auto& run : runs) {
		std::string cur;
		for (char c : run.text) {
			if (c == '\n') {
				pushWord(cur, run.style);
				cur.clear();
				words.push_back({"", run.style, true});
			} else if (std::isspace(static_cast<unsigned char>(c))) {
				pushWord(cur, run.style);
				cur.clear();
			} else {
				cur.push_back(c);
			}
		}
		pushWord(cur, run.style);
	}

	// Mirror compose's runt keep: the final words wrap as one unit.
	if (vis.keepLastWords > 1 && !words.empty()) {
		size_t s = words.size();
		int taken = 0;
		while (s > 0 && !words[s - 1].newline && taken < vis.keepLastWords) {
			--s;
			++taken;
		}
		if (taken > 1) {
			for (size_t i = s + 1; i < words.size(); ++i) {
				words[s].text += ' ';
				words[s].text += words[i].text;
			}
			words.resize(s + 1);
		}
	}

	int lines = 0;
	float used = 0.f;
	bool firstLine = true;
	bool lineHas = false;
	const float spaceW =
		measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, entt::null, " ");

	auto flush = [&]() {
		if (!lineHas) {
			return;
		}
		++lines;
		used = 0.f;
		lineHas = false;
		firstLine = false;
	};

	for (const auto& w : words) {
		if (w.newline) {
			flush();
			if (!lineHas) {
				++lines; // blank line after hard break
			}
			continue;
		}
		const float indent = (firstLine && !lineHas ? indentLocal : 0.f) + vis.leftIndent + hang;
		const float avail = std::max(contentW - indent - vis.rightIndent, 0.001f);
		float wordW = measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, w.style, w.text);
		if (lineHas && used + spaceW + wordW > avail) {
			flush();
		}
		if (!lineHas && wordW > avail) {
			ecs::CText probe;
			probe.text = w.text;
			dressText(ecs, cx, probe, vis, sizeLocal, defaultFont, w.style);
			const auto parts =
				measure ? measure->wrapPlain(ecs, probe, avail) : std::vector<std::string>{w.text};
			for (size_t i = 0; i < parts.size(); ++i) {
				++lines;
			}
			firstLine = false;
			continue;
		}
		used += (lineHas ? spaceW : 0.f) + wordW;
		lineHas = true;
	}
	flush();
	return std::max(lines, 1);
}

float estimateParagraphHeight(MEcs& ecs, ComposeContext& cx, TextMeasure* measure, float contentW,
							  const std::string& unit, const ecs::CStoryParagraph& para,
							  entt::entity block, entt::entity defaultFont, int listIndexHint) {
	auto vis = resolveParagraphVisual(ecs, para.style, block);
	float sizeLocal = vis.fontSize;
	float leadLocal = vis.leading;
	float spaceBefore = vis.spaceBefore;
	float spaceAfter = vis.spaceAfter;
	float indentLocal = vis.firstLineIndent;
	ptToPage(unit, sizeLocal, leadLocal, spaceBefore, spaceAfter);
	if (unit == "in") {
		indentLocal /= 72.f;
	} else if (unit == "mm") {
		indentLocal *= 25.4f / 72.f;
	}
	std::string prefix;
	if (para.style != entt::null && ecs.hasComponent<ecs::CStoryParagraphStyle>(para.style)) {
		const int listKind = ecs.getComponent<ecs::CStoryParagraphStyle>(para.style).listKind;
		if (listKind == 2) {
			prefix = std::to_string(std::max(1, listIndexHint)) + ".";
		} else if (listKind == 1) {
			prefix = "-";
		}
	}
	const int lines = countWrappedLines(ecs, cx, measure, contentW, para.runs, prefix, vis,
										sizeLocal, indentLocal, defaultFont);
	return spaceBefore + static_cast<float>(lines) * leadLocal + spaceAfter;
}

/**
 * @brief Height of this block plus following blocks until the next section/page break.
 */
float estimateSectionHeight(MEcs& ecs, ComposeContext& cx, TextMeasure* measure,
							const PlaceCtx& ctx, const std::string& unit,
							const std::vector<entt::entity>& blocks, size_t start,
							entt::entity defaultFont) {
	float total = 0.f;
	for (size_t i = start; i < blocks.size(); ++i) {
		if (i > start && ecs.hasComponent<ecs::CStoryParagraph>(blocks[i])) {
			const int br = ecs.getComponent<ecs::CStoryParagraph>(blocks[i]).breakType;
			// page / odd / even end a section; column continues across regions.
			if (br == 2 || br == 3 || br == 4) {
				break;
			}
		}
		const auto block = blocks[i];
		if (ecs.hasComponent<ecs::CStoryParagraph>(block)) {
			const auto& para = ecs.getComponent<ecs::CStoryParagraph>(block);
			const bool emptyRuns =
				para.runs.empty() || (para.runs.size() == 1 && para.runs.front().text.empty());
			if (emptyRuns) {
				continue;
			}
			total += estimateParagraphHeight(ecs, cx, measure, ctx.contentW, unit, para, block,
											 defaultFont, static_cast<int>(i) + 1);
		} else if (ecs.hasComponent<ecs::CStoryImage>(block)) {
			const auto& img = ecs.getComponent<ecs::CStoryImage>(block);
			if (img.path.empty()) {
				continue;
			}
			float w = img.width > 0.f ? img.width : ctx.contentW;
			float h = img.height > 0.f ? img.height : w * 0.75f;
			if (w > ctx.contentW && w > 0.f) {
				h *= ctx.contentW / w;
				w = ctx.contentW;
			}
			const float gap = std::max(ctx.spec.unit == "mm" ? 3.f : 0.12f, h * 0.02f);
			total += h + gap;
		} else if (ecs.hasComponent<ecs::CStoryTable>(block)) {
			const auto& table = ecs.getComponent<ecs::CStoryTable>(block);
			int maxRow = 0;
			for (const auto& cell : table.cells) {
				maxRow = std::max(maxRow, cell.row);
			}
			float sizeLocal = 8.f;
			float leadLocal = 13.f;
			float z0 = 0.f, z1 = 0.f;
			ptToPage(unit, sizeLocal, leadLocal, z0, z1);
			const float pad = unit == "mm" ? 1.4f : 0.055f;
			total += static_cast<float>(maxRow + 1) * (leadLocal + pad);
		}
	}
	return total;
}

} // namespace

ecs::CLayoutParagraphStyle paragraphVisual(MEcs& ecs, entt::entity storyStyle, entt::entity block) {
	return resolveParagraphVisual(ecs, storyStyle, block);
}

entt::entity ensureFontAsset(MEcs& ecs, const std::string& path) {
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

entt::entity documentBodyFont(MEcs& ecs) {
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
	for (auto e : ecs.view<ecs::CAssetRef>()) {
		const auto& a = ecs.getComponent<ecs::CAssetRef>(e);
		if (a.kind == ecs::CAssetRef::Kind::Font && !a.path.empty()) {
			return e;
		}
	}
	return entt::null;
}

void ensureDefaultStylesheet(MEcs& ecs, const ComposeOptions& opts) {
	fillStoryStyleNames(ecs);
	const auto font = ensureFontAsset(ecs, opts.defaultFontPath);
	const auto mono =
		ensureFontAsset(ecs, !opts.monoFontPath.empty() ? opts.monoFontPath : opts.defaultFontPath);

	static const StyleSpec kSpecs[] = {
		{"Paragraph", 10.f, 13.f, 0.f, 6.f, 0},		{"Title", 22.f, 26.f, 0.f, 10.f, 1},
		{"Subtitle", 12.f, 16.f, 0.f, 8.f, 1},		{"Heading", 14.f, 18.f, 10.f, 6.f, 1},
		{"Numbered List", 10.f, 13.f, 0.f, 4.f, 0}, {"Note", 11.f, 15.f, 0.f, 8.f, 0},
		{"Code", 8.5f, 11.f, 4.f, 8.f, 0},
	};

	// Hyphenation is a book-wide voice: freshly derived styles follow the
	// Paragraph base, so an authored "hyphenate": false reaches every style.
	const auto baseHyphenate = [&ecs]() {
		const auto base = layoutStyleForStory(ecs, findStoryStyleByName(ecs, "Paragraph"));
		if (base != entt::null && ecs.hasComponent<ecs::CLayoutParagraphStyle>(base)) {
			return ecs.getComponent<ecs::CLayoutParagraphStyle>(base).hyphenate;
		}
		return true;
	};

	for (const auto& spec : kSpecs) {
		const auto story = findStoryStyleByName(ecs, spec.storyName);
		if (story == entt::null || layoutStyleForStory(ecs, story) != entt::null) {
			continue;
		}
		const bool code = std::string(spec.storyName) == "Code";
		auto e = ecs.createEntity(std::string("layout-") + spec.storyName);
		ecs::CLayoutParagraphStyle s;
		s.name = spec.storyName;
		s.storyStyle = story;
		s.font = code ? mono : font;
		s.fontSize = spec.fontSize;
		s.leading = spec.leading;
		s.spaceBefore = spec.spaceBefore;
		s.spaceAfter = spec.spaceAfter;
		s.alignment = spec.alignment;
		s.lastLineAlignment = spec.alignment;
		s.firstLineIndent = 0.f;
		s.leftIndent = code ? 8.f : 0.f;
		s.rgba = {0.05f, 0.05f, 0.08f, 1.f};
		s.hyphenate = code ? false : baseHyphenate();
		ecs.addComponent(e, s);
	}

	const auto italicStory = findStoryStyleByName(ecs, "Italic");
	if (italicStory != entt::null && layoutStyleForStory(ecs, italicStory) == entt::null) {
		auto e = ecs.createEntity("layout-Italic");
		ecs::CLayoutCharacterStyle s;
		s.name = "Italic";
		s.storyStyle = italicStory;
		s.font = font;
		s.italic = true;
		s.rgba = {0.05f, 0.05f, 0.08f, 1.f};
		ecs.addComponent(e, s);
	}
	const auto boldStory = findStoryStyleByName(ecs, "Bold");
	if (boldStory != entt::null && layoutStyleForStory(ecs, boldStory) == entt::null) {
		auto e = ecs.createEntity("layout-Bold");
		ecs::CLayoutCharacterStyle s;
		s.name = "Bold";
		s.storyStyle = boldStory;
		s.font = font;
		s.bold = true;
		s.rgba = {0.05f, 0.05f, 0.08f, 1.f};
		ecs.addComponent(e, s);
	}
	const auto boldItalicStory = findStoryStyleByName(ecs, "Bold Italic");
	if (boldItalicStory != entt::null && layoutStyleForStory(ecs, boldItalicStory) == entt::null) {
		auto e = ecs.createEntity("layout-BoldItalic");
		ecs::CLayoutCharacterStyle s;
		s.name = "Bold Italic";
		s.storyStyle = boldItalicStory;
		s.font = font;
		s.italic = true;
		s.bold = true;
		s.rgba = {0.05f, 0.05f, 0.08f, 1.f};
		ecs.addComponent(e, s);
	}

	const auto paraLayout = [&]() {
		const auto story = findStoryStyleByName(ecs, "Paragraph");
		return layoutStyleForStory(ecs, story);
	}();
	auto looksMono = [](const std::string& key) {
		return key == "code" || key.find("source code") != std::string::npos ||
			   key.find("verbatim") != std::string::npos ||
			   key.find("preformatted") != std::string::npos ||
			   (key.size() >= 3 && key.compare(key.size() - 3, 3, "tok") == 0);
	};

	for (auto story : ecs.view<ecs::CStoryParagraphStyle>()) {
		if (layoutStyleForStory(ecs, story) != entt::null) {
			continue;
		}
		const auto& ident = ecs.getComponent<ecs::CStoryParagraphStyle>(story);
		const std::string key = lower(ident.name);
		const bool code = looksMono(key);
		auto e = ecs.createEntity(std::string("layout-") + ident.name);
		ecs::CLayoutParagraphStyle s;
		s.name = ident.name;
		s.storyStyle = story;
		s.basedOn = paraLayout;
		s.font = code ? mono : font;
		s.fontSize = code ? 8.5f : 10.f;
		s.leading = code ? 11.f : 13.f;
		s.spaceAfter = 6.f;
		s.leftIndent = code ? 8.f : 0.f;
		s.rgba = {0.05f, 0.05f, 0.08f, 1.f};
		s.hyphenate = code ? false : baseHyphenate();
		ecs.addComponent(e, s);
	}
	for (auto story : ecs.view<ecs::CStoryCharacterStyle>()) {
		if (layoutStyleForStory(ecs, story) != entt::null) {
			continue;
		}
		const auto& ident = ecs.getComponent<ecs::CStoryCharacterStyle>(story);
		const std::string key = lower(ident.name);
		auto e = ecs.createEntity(std::string("layout-") + ident.name);
		ecs::CLayoutCharacterStyle s;
		s.name = ident.name;
		s.storyStyle = story;
		s.font = looksMono(key) ? mono : font;
		s.italic =
			key.find("italic") != std::string::npos || key.find("emphasis") != std::string::npos;
		s.bold = key.find("bold") != std::string::npos || key.find("strong") != std::string::npos;
		s.rgba = {0.05f, 0.05f, 0.08f, 1.f};
		ecs.addComponent(e, s);
	}

	bool hasFacing = false;
	for (auto e : ecs.view<ecs::CLayoutFacing>()) {
		(void)e;
		hasFacing = true;
		break;
	}
	if (!hasFacing) {
		auto face = ecs.createEntity("layout-facing");
		ecs::CLayoutFacing f;
		f.enabled = true;
		f.binding = 0;
		ecs.addComponent(face, f);
	}

	bool hasTableStyle = false;
	for (auto e : ecs.view<ecs::CLayoutTableStyle>()) {
		(void)e;
		hasTableStyle = true;
		break;
	}
	if (!hasTableStyle) {
		// Colours are paint entities so a document keeps exact ink: greys get a
		// K-only cmyk twin, which a print host emits without rgb conversion.
		auto makePaint = [&ecs](const char* name, glm::vec4 rgba, float k) {
			auto p = ecs.createEntity(name);
			ecs::CColor c;
			c.rgba = rgba;
			c.cmyk = {0.f, 0.f, 0.f, k};
			ecs.addComponent(p, c);
			return p;
		};
		auto e = ecs.createEntity("table-style");
		ecs::CLayoutTableStyle s;
		s.name = "Table";
		s.borderStroke = 0.f;
		s.cellInset = 2.f;
		s.headerFill = makePaint("table-header-fill", {0.88f, 0.88f, 0.90f, 1.f}, 0.12f);
		s.rowStripeFill = makePaint("table-stripe-fill", {0.94f, 0.94f, 0.95f, 1.f}, 0.06f);
		s.cellInk = makePaint("table-cell-ink", {0.07f, 0.07f, 0.09f, 1.f}, 1.f);
		s.headerInk = makePaint("table-header-ink", {0.22f, 0.22f, 0.26f, 1.f}, 0.78f);
		ecs.addComponent(e, s);
	}
}

/// Honour CLayoutSection::startSide: when a section opens on the wrong
/// physical side (index 0 is a recto), slide the section right by one and
/// drop in a chrome-free pad page, the blank verso a printed book would
/// carry there. Idempotent - a satisfied section inserts nothing.
int enforceSectionStartSides(MEcs& ecs) {
	std::vector<entt::entity> pages;
	for (auto e : ecs.view<ecs::CPage>()) {
		if (!isMasterPage(ecs, e)) {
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
int stampChromeFlow(MEcs& ecs, ComposeContext& cx, TextMeasure* measure, entt::entity child,
					entt::entity page, const ecs::CPage& sheet, const std::string& folio,
					int printed, int pages, const std::string& title, const std::string& section,
					entt::entity fallbackFont) {
	const auto& rect = ecs.getComponent<ecs::CRectangle>(child);
	Pose2 pose;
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
	auto* grid = documentGrid(ecs);
	int made = 0;
	for (auto block : ecs.getComponent<ecs::CStoryFlow>(child).blocks) {
		if (block == entt::null || !ecs.registry().valid(block) ||
			!ecs.hasComponent<ecs::CStoryParagraph>(block)) {
			continue;
		}
		const auto& para = ecs.getComponent<ecs::CStoryParagraph>(block);
		auto vis = resolveParagraphVisual(ecs, para.style, block);
		float size = vis.fontSize;
		float lead = vis.leading;
		float before = vis.spaceBefore;
		float after = vis.spaceAfter;
		ptToPage(unit, size, lead, before, after);
		cursorY += before;
		if (vis.alignToBaselineGrid && grid != nullptr && grid->baselineEnabled &&
			grid->baselineIncrement > 1e-4f) {
			const float inc = baselineIncrementPage(*grid, unit);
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
		const float w = measurePiece(ecs, cx, measure, vis, size, fallbackFont, entt::null, text);
		float x = frameX;
		if (vis.alignment == 1) {
			x += (frameW - w) * 0.5f;
		} else if (vis.alignment == 2) {
			x += frameW - w;
		}
		cx.bakeFrame = child;
		auto e = placeText(ecs, cx, page, x, cursorY, text, vis, size, fallbackFont, measure,
						   entt::null, block, pose);
		cx.bakeFrame = entt::null;
		ecs.addComponent(e, CLayoutMasterItem{1});
		ecs.addComponent(e, CLayoutMasterSource{child, false});
		++made;
		cursorY += lead + after;
	}
	return made;
}

int instantiateMasters(MEcs& ecs, TextMeasure* measure) {
	enforceSectionStartSides(ecs);
	assignAppliedMasters(ecs);
	ComposeContext cx;

	std::vector<entt::entity> doomed;
	for (auto e : ecs.view<CLayoutBake, CLayoutMasterItem>()) {
		doomed.push_back(e);
	}
	for (auto e : doomed) {
		if (ecs.registry().valid(e)) {
			ecs.destroyEntity(e);
		}
	}

	const int pages = documentPageCount(ecs);
	const std::string title = projectTitle(ecs);
	const auto chromeFont = chromeFallbackFont(ecs);
	int stamped = 0;

	// Chrome stamping mutates the registry: snapshot pages and children
	// first so the entt views stay valid.
	std::vector<entt::entity> docPages;
	for (auto page : ecs.view<ecs::CPage>()) {
		if (!isMasterPage(ecs, page)) {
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
			if (isMasterPage(ecs, child) || ecs.hasComponent<ecs::CPage>(child)) {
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
			attachLayer(ecs, cx, stamp, page);
			++stamped;
		}
	}
	if (stamped > 0) {
		spdlog::info("[rigLayout] stamped {} master item(s) onto {} page(s)", stamped, pages);
	}
	return stamped;
}

int composeDocument(MEcs& ecs, const ComposeOptions& opts) {
	if (opts.clearPreviousBake) {
		std::vector<entt::entity> doomed;
		for (auto e : ecs.view<CLayoutBake>()) {
			doomed.push_back(e);
		}
		for (auto e : ecs.view<CLayoutOverflowPage>()) {
			doomed.push_back(e);
		}
		for (auto e : doomed) {
			if (ecs.registry().valid(e)) {
				ecs.destroyEntity(e);
			}
		}
	}

	ensureDefaultStylesheet(ecs, opts);
	ensureDefaultGrid(ecs);
	ensureDocumentLayers(ecs);
	ComposeContext cx;
	cx.bakeLayer = defaultTextLayer(ecs);
	const auto defaultFont = ensureFontAsset(ecs, opts.defaultFontPath);
	cx.boldFont = ensureFontAsset(ecs, opts.boldFontPath);
	cx.italicFont = ensureFontAsset(ecs, opts.italicFontPath);
	cx.boldItalicFont = ensureFontAsset(ecs, opts.boldItalicFontPath);
	TextMeasure measure(opts.packetRoot);
	int placed = 0;

	// Hyphenation patterns load for this compose and die with it.
	{
		const std::string dic =
			opts.hyphenationDic.empty() ? "data/hyph/hyph_en_US.dic" : opts.hyphenationDic;
		if (cx.hyphenator.load(dic)) {
			spdlog::debug("[rigLayout] hyphenation patterns: {}", dic);
		}
		cx.hyphen = cx.hyphenator.ready() ? &cx.hyphenator : nullptr;
	}

	struct PageFlow {
		entt::entity page{entt::null};
		entt::entity flow{entt::null};
	};
	std::vector<PageFlow> jobs;
	auto hasJob = [&](entt::entity flow) {
		for (const auto& j : jobs) {
			if (j.flow == flow) {
				return true;
			}
		}
		return false;
	};
	for (auto flow : ecs.view<ecs::CStoryFlow, ecs::CRelationship>()) {
		const auto& rel = ecs.getComponent<ecs::CRelationship>(flow);
		if (rel.parent == entt::null || !ecs.hasComponent<ecs::CPage>(rel.parent) ||
			isMasterPage(ecs, rel.parent)) {
			continue;
		}
		jobs.push_back({rel.parent, flow});
	}
	// A chained flow needs no page parent - it starts on the page of the
	// first chain frame that sits on a document page.
	for (auto e : ecs.view<ecs::CLayoutFrameChain>()) {
		const auto& chain = ecs.getComponent<ecs::CLayoutFrameChain>(e);
		if (chain.story == entt::null || !ecs.registry().valid(chain.story) ||
			!ecs.hasComponent<ecs::CStoryFlow>(chain.story) || hasJob(chain.story)) {
			continue;
		}
		for (auto f : chain.frames) {
			if (f == entt::null || !ecs.registry().valid(f) ||
				!ecs.hasComponent<ecs::CRelationship>(f)) {
				continue;
			}
			const auto parent = ecs.getComponent<ecs::CRelationship>(f).parent;
			if (parent != entt::null && ecs.hasComponent<ecs::CPage>(parent) &&
				!isMasterPage(ecs, parent)) {
				jobs.push_back({parent, chain.story});
				break;
			}
		}
	}
	// Chapter order: an optional CStoryBook lists flows in reading order.
	// Booked flows compose first, in book order; the rest by start-page index.
	auto bookIndex = [&](entt::entity flow) -> int {
		for (auto e : ecs.view<ecs::CStoryBook>()) {
			const auto& flows = ecs.getComponent<ecs::CStoryBook>(e).flows;
			for (size_t i = 0; i < flows.size(); ++i) {
				if (flows[i] == flow) {
					return static_cast<int>(i);
				}
			}
			break;
		}
		return -1;
	};
	std::stable_sort(jobs.begin(), jobs.end(), [&](const PageFlow& a, const PageFlow& b) {
		const int ba = bookIndex(a.flow);
		const int bb = bookIndex(b.flow);
		if (ba >= 0 || bb >= 0) {
			if (ba < 0) {
				return false;
			}
			if (bb < 0) {
				return true;
			}
			return ba < bb;
		}
		return ecs.getComponent<ecs::CPage>(a.page).index <
			   ecs.getComponent<ecs::CPage>(b.page).index;
	});

	PlaceCtx ctx;
	ctx.ecs = &ecs;
	ctx.cx = &cx;

	// Keep options live on the paragraph style: keepWithNext binds a block to
	// the one after it (headings), keepWithPrevious to the one before it
	// (captions).
	auto styleKeepWithNext = [&](entt::entity blockEnt) {
		if (!ecs.hasComponent<ecs::CStoryParagraph>(blockEnt)) {
			return false;
		}
		const auto st = ecs.getComponent<ecs::CStoryParagraph>(blockEnt).style;
		return st != entt::null && ecs.hasComponent<ecs::CStoryParagraphStyle>(st) &&
			   ecs.getComponent<ecs::CStoryParagraphStyle>(st).keepWithNext;
	};
	auto styleKeepWithPrevious = [&](entt::entity blockEnt) {
		if (!ecs.hasComponent<ecs::CStoryParagraph>(blockEnt)) {
			return false;
		}
		const auto st = ecs.getComponent<ecs::CStoryParagraph>(blockEnt).style;
		return st != entt::null && ecs.hasComponent<ecs::CStoryParagraphStyle>(st) &&
			   ecs.getComponent<ecs::CStoryParagraphStyle>(st).keepWithPrevious;
	};

	for (const auto& job : jobs) {
		cx.bakeLayer = defaultTextLayer(ecs);
		cx.bakeOrder = -1;
		ctx.bind(job.page);
		ctx.bindChain(job.flow);
		const std::string unit = ctx.spec.unit.empty() ? "in" : ctx.spec.unit;
		int listIndex = 0;
		if (!ctx.usingFrames) {
			const std::string pageName = lower(ctx.spec.name);
			if (ctx.spec.index == 0 || pageName.find("cover") != std::string::npos) {
				const float need = estimateSectionHeight(
					ecs, cx, &measure, ctx, unit,
					ecs.getComponent<ecs::CStoryFlow>(job.flow).blocks, 0, defaultFont);
				const float room = ctx.contentBottom - ctx.spec.marginTop;
				if (need > 0.f && need < room) {
					ctx.cursorY += (room - need) * 0.5f;
				}
			}
		}

		const auto& flow = ecs.getComponent<ecs::CStoryFlow>(job.flow);
		const auto& blocks = flow.blocks;
		for (size_t bi = 0; bi < blocks.size(); ++bi) {
			if (ctx.overset) {
				break;
			}
			const auto block = blocks[bi];
			if (ecs.hasComponent<ecs::CStoryParagraph>(block)) {
				const auto& para = ecs.getComponent<ecs::CStoryParagraph>(block);
				auto vis = resolveParagraphVisual(ecs, para.style, block);
				float sizeLocal = vis.fontSize;
				float leadLocal = vis.leading;
				float spaceBefore = vis.spaceBefore;
				float spaceAfter = vis.spaceAfter;
				float indentLocal = vis.firstLineIndent;
				ptToPage(unit, sizeLocal, leadLocal, spaceBefore, spaceAfter);
				if (unit == "in") {
					indentLocal /= 72.f;
				} else if (unit == "mm") {
					indentLocal *= 25.4f / 72.f;
				}

				std::string prefix;
				if (para.style != entt::null &&
					ecs.hasComponent<ecs::CStoryParagraphStyle>(para.style)) {
					const int listKind =
						ecs.getComponent<ecs::CStoryParagraphStyle>(para.style).listKind;
					if (listKind == 2) {
						++listIndex;
						prefix = std::to_string(listIndex) + ".";
					} else if (listKind == 1) {
						prefix = "-";
					} else {
						listIndex = 0;
					}
				}

				const float topEps = unit == "mm" ? 0.5f : 0.02f;
				const bool emptyRuns =
					para.runs.empty() || (para.runs.size() == 1 && para.runs.front().text.empty());
				if (!emptyRuns) {
					// Keep pairs and fit look-ahead before placing. A fixed chain
					// never invents a region, so look-ahead does not apply there.
					if (!ctx.fixedChain) {
						const float remaining = ctx.contentBottom - ctx.cursorY;
						const float pageBody =
							std::max(0.f, ctx.contentBottom - ctx.spec.marginTop);
						float need =
							estimateParagraphHeight(ecs, cx, &measure, ctx.contentW, unit, para,
													block, defaultFont, listIndex + 1);
						const bool keepPair =
							bi + 1 < blocks.size() &&
							(styleKeepWithNext(block) || styleKeepWithPrevious(blocks[bi + 1]));
						if (keepPair && bi + 1 < blocks.size()) {
							float nextNeed = leadLocal * 3.f;
							const auto next = blocks[bi + 1];
							if (ecs.hasComponent<ecs::CStoryParagraph>(next)) {
								nextNeed = std::min(
									nextNeed, estimateParagraphHeight(
												  ecs, cx, &measure, ctx.contentW, unit,
												  ecs.getComponent<ecs::CStoryParagraph>(next),
												  next, defaultFont, listIndex + 1));
							}
							need += nextNeed;
						}
						if (need > remaining && need <= pageBody) {
							ctx.overflow();
						} else if (ctx.full(leadLocal + spaceBefore)) {
							ctx.overflow();
						}
					}
					ctx.cursorY += spaceBefore;
					emitWrapped(ecs, cx, ctx, &measure, para.runs, prefix, vis, sizeLocal,
								leadLocal, indentLocal, defaultFont, placed, block);
					ctx.cursorY += spaceAfter;
				}
				// Contract: breakType is a break *after* this paragraph.
				if (!ctx.overset && para.breakType > 0) {
					if (para.breakType == 1) {
						ctx.overflow();
					} else if (para.breakType == 2) {
						ctx.advancePage();
					} else if (para.breakType == 3) {
						ctx.advanceToSide(true);
					} else if (para.breakType == 4) {
						ctx.advanceToSide(false);
					}
				}
			} else if (ecs.hasComponent<ecs::CStoryImage>(block)) {
				const auto& img = ecs.getComponent<ecs::CStoryImage>(block);
				if (img.path.empty()) {
					continue;
				}
				float w = img.width > 0.f ? img.width : ctx.contentW;
				float h = img.height > 0.f ? img.height : w * 0.75f;
				if (w > ctx.contentW && w > 0.f) {
					h *= ctx.contentW / w;
					w = ctx.contentW;
				}
				const float gap = std::max(ctx.spec.unit == "mm" ? 3.f : 0.12f, h * 0.02f);
				// A caption styled keep-previous travels with its image: the
				// image only fits if the whole caption fits below it.
				float captionNeed = 0.f;
				if (bi + 1 < blocks.size() && styleKeepWithPrevious(blocks[bi + 1])) {
					captionNeed = estimateParagraphHeight(
						ecs, cx, &measure, ctx.contentW, unit,
						ecs.getComponent<ecs::CStoryParagraph>(blocks[bi + 1]), blocks[bi + 1],
						defaultFont, listIndex + 1);
				}
				if (ctx.full(h + gap + captionNeed)) {
					ctx.overflow();
				}
				placeImage(ecs, cx, ctx.page, ctx.cursorX, ctx.cursorY, w, h, img.path, block,
						   ctx.pose);
				ctx.cursorY += h + gap;
				++placed;
			} else if (ecs.hasComponent<ecs::CStoryTable>(block)) {
				const auto& table = ecs.getComponent<ecs::CStoryTable>(block);
				const int cols = std::max(1, table.columnCount);
				std::vector<float> colWs(static_cast<size_t>(cols),
										 ctx.contentW / static_cast<float>(cols));
				if (!table.columnWidths.empty()) {
					float sum = 0.f;
					for (int i = 0; i < cols; ++i) {
						const float w = i < static_cast<int>(table.columnWidths.size())
											? table.columnWidths[static_cast<size_t>(i)]
											: 1.f;
						colWs[static_cast<size_t>(i)] = std::max(w, 0.f);
						sum += colWs[static_cast<size_t>(i)];
					}
					if (sum > 1e-5f) {
						for (int i = 0; i < cols; ++i) {
							colWs[static_cast<size_t>(i)] =
								colWs[static_cast<size_t>(i)] / sum * ctx.contentW;
						}
					}
				}
				auto colLeft = [&](int col) {
					float x = ctx.cursorX;
					for (int i = 0; i < col && i < cols; ++i) {
						x += colWs[static_cast<size_t>(i)];
					}
					return x;
				};
				auto colSpanW = [&](int col, int span) {
					float w = 0.f;
					for (int i = 0; i < span && col + i < cols; ++i) {
						w += colWs[static_cast<size_t>(col + i)];
					}
					return std::max(w, 0.001f);
				};
				ecs::CLayoutTableStyle tableStyle;
				if (table.style != entt::null &&
					ecs.hasComponent<ecs::CLayoutTableStyle>(table.style)) {
					tableStyle = ecs.getComponent<ecs::CLayoutTableStyle>(table.style);
				} else {
					for (auto e : ecs.view<ecs::CLayoutTableStyle>()) {
						tableStyle = ecs.getComponent<ecs::CLayoutTableStyle>(e);
						break;
					}
				}
				int maxRow = 0;
				for (const auto& cell : table.cells) {
					maxRow = std::max(maxRow, cell.row);
				}
				std::vector<std::vector<const ecs::StoryCell*>> byRow(
					static_cast<size_t>(maxRow + 1));
				for (const auto& cell : table.cells) {
					if (cell.row >= 0 && cell.row <= maxRow) {
						byRow[static_cast<size_t>(cell.row)].push_back(&cell);
					}
				}
				// Cell type comes from the document's table style (data, not code);
				// the POD defaults cover documents that say nothing.
				const int headerRows = std::max(0, table.headerRowCount);
				ecs::CLayoutParagraphStyle cellStyle;
				cellStyle.fontSize = tableStyle.cellSize > 0.f ? tableStyle.cellSize : 8.75f;
				cellStyle.leading = tableStyle.cellLeading > 0.f ? tableStyle.cellLeading : 13.f;
				// Header and body cells often carry different authored styles
				// (a compact head over larger body type). Resolve each group
				// from its own first styled cell, not the table's first cell.
				auto adoptCellStyle = [&](ecs::CLayoutParagraphStyle& out, bool headerGroup) {
					for (const auto& cell : table.cells) {
						if (cell.row < 0 || (cell.row < headerRows) != headerGroup) {
							continue;
						}
						for (auto b : cell.blocks) {
							if (!ecs.hasComponent<ecs::CStoryParagraph>(b)) {
								continue;
							}
							const auto vis = resolveParagraphVisual(
								ecs, ecs.getComponent<ecs::CStoryParagraph>(b).style);
							if (vis.fontSize <= 0.f) {
								continue;
							}
							out.fontSize = vis.fontSize;
							out.leading = vis.leading > 0.f ? vis.leading : vis.fontSize * 1.2f;
							if (vis.font != entt::null) {
								out.font = vis.font;
							}
							if (vis.paint != entt::null) {
								out.paint = vis.paint;
							}
							return;
						}
					}
				};
				adoptCellStyle(cellStyle, false);
				cellStyle.spaceBefore = 0.f;
				cellStyle.spaceAfter = 0.f;
				// Inks are paint entities; rgba is the resolved screen value and
				// the POD-default grey covers documents that say nothing.
				cellStyle.paint = tableStyle.cellInk;
				cellStyle.rgba = {0.07f, 0.07f, 0.09f, 1.f};
				applyPaintRgba(ecs, cellStyle.paint, cellStyle.rgba);
				cellStyle.font = defaultFont;
				ecs::CLayoutParagraphStyle headStyle = cellStyle;
				adoptCellStyle(headStyle, true);
				headStyle.spaceBefore = 0.f;
				headStyle.spaceAfter = 0.f;
				headStyle.paint = tableStyle.headerInk;
				headStyle.rgba = {0.22f, 0.22f, 0.26f, 1.f};
				applyPaintRgba(ecs, headStyle.paint, headStyle.rgba);
				headStyle.font = cx.boldFont != entt::null ? cx.boldFont : defaultFont;
				float sizeLocal = cellStyle.fontSize;
				float leadLocal = cellStyle.leading;
				float headSizeLocal = headStyle.fontSize;
				float headLeadLocal = headStyle.leading;
				float z0 = 0.f, z1 = 0.f;
				ptToPage(unit, sizeLocal, leadLocal, z0, z1);
				ptToPage(unit, headSizeLocal, headLeadLocal, z0, z1);
				const float inset = (tableStyle.cellInset > 0.f)
										? (unit == "mm" ? tableStyle.cellInset * 25.4f / 72.f
														: tableStyle.cellInset / 72.f)
										: 0.f;
				const float chip = std::max(sizeLocal * 0.85f, unit == "mm" ? 2.2f : 0.09f);
				const float chipGap = unit == "mm" ? 1.5f : 0.06f;

				auto isSwatchRun = [&](const ecs::StoryRun& run) {
					if (run.style == entt::null) {
						return false;
					}
					const auto ch = resolveCharacterVisual(ecs, run.style);
					if (ch.paint == entt::null && ch.rgba.a <= 0.f) {
						return false;
					}
					const std::string& name = ch.name;
					if (name.rfind("Swatch", 0) == 0) {
						return true;
					}
					return run.text == "■" || run.text == "█" || run.text == "▪";
				};

				auto cellPlain = [&](const ecs::StoryCell& cell) {
					std::string text;
					for (auto b : cell.blocks) {
						if (!ecs.hasComponent<ecs::CStoryParagraph>(b)) {
							continue;
						}
						for (const auto& run : ecs.getComponent<ecs::CStoryParagraph>(b).runs) {
							if (isSwatchRun(run)) {
								continue;
							}
							text += run.text;
						}
					}
					return text;
				};

				auto cellChipCount = [&](const ecs::StoryCell& cell) {
					int n = 0;
					for (auto b : cell.blocks) {
						if (!ecs.hasComponent<ecs::CStoryParagraph>(b)) {
							continue;
						}
						for (const auto& run : ecs.getComponent<ecs::CStoryParagraph>(b).runs) {
							if (isSwatchRun(run)) {
								++n;
							}
						}
					}
					return n;
				};

				auto cellLines = [&](const ecs::StoryCell& cell, int row) {
					// Same Knuth-Plass breaker as body text, bounded by the cell.
					// A long prose cell grows its row instead of bleeding past the
					// table edge.
					const bool header = row < headerRows;
					if (header && !table.rowHeights.empty()) {
						std::string text = cellPlain(cell);
						if (text.empty()) {
							text = " ";
						}
						return std::vector<std::string>{text};
					}
					const auto& style = header ? headStyle : cellStyle;
					const float wrapSize = header ? headSizeLocal : sizeLocal;
					const float wrapLead = header ? headLeadLocal : leadLocal;
					const auto face =
						header && cx.boldFont != entt::null ? cx.boldFont : defaultFont;
					float avail = colSpanW(cell.column, std::max(1, cell.columnSpan)) - inset * 2.f;
					avail -= static_cast<float>(cellChipCount(cell)) * (chip + chipGap);
					avail = std::max(avail, 0.001f);
					auto wrapStyle = style;
					wrapStyle.leftIndent = 0.f;
					wrapStyle.rightIndent = 0.f;
					wrapStyle.firstLineIndent = 0.f;
					std::vector<std::string> lines;
					cx.captured = &lines;
					cx.captureLines = true;
					PlaceCtx box = ctx;
					box.cursorX = 0.f;
					box.cursorY = 0.f;
					box.contentW = avail;
					box.contentBottom = 1.e8f;
					box.usingFrames = false;
					box.fixedChain = false;
					box.overflows = 0;
					int placedDummy = 0;
					for (auto b : cell.blocks) {
						if (!ecs.hasComponent<ecs::CStoryParagraph>(b)) {
							continue;
						}
						std::vector<ecs::StoryRun> runs;
						for (const auto& run : ecs.getComponent<ecs::CStoryParagraph>(b).runs) {
							if (!isSwatchRun(run) && !run.text.empty()) {
								runs.push_back(run);
							}
						}
						if (runs.empty()) {
							continue;
						}
						emitWrapped(ecs, cx, box, &measure, runs, "", wrapStyle, wrapSize, wrapLead,
									0.f, face, placedDummy, entt::null);
					}
					cx.captureLines = false;
					cx.captured = nullptr;
					if (lines.empty()) {
						lines.push_back(" ");
					}
					return lines;
				};

				// Numbers align on the decimal so 100.98 and 34 share a dot column.
				auto numericCell = [](const std::string& s) {
					bool digit = false;
					for (const char c : s) {
						if (std::isdigit(static_cast<unsigned char>(c))) {
							digit = true;
							continue;
						}
						if (c == '.' || c == ',' || c == '-' || c == '+' || c == '%' || c == ' ') {
							continue;
						}
						return false;
					}
					return digit;
				};
				auto decimalPrefix = [](const std::string& s) {
					const auto dot = s.find('.');
					return dot == std::string::npos ? s : s.substr(0, dot);
				};
				std::vector<float> colDecimal(static_cast<size_t>(cols), 0.f);
				for (int row = headerRows; row <= maxRow; ++row) {
					for (const auto* cell : byRow[static_cast<size_t>(row)]) {
						if (cell->column < 0 || cell->column >= cols) {
							continue;
						}
						for (auto b : cell->blocks) {
							if (!ecs.hasComponent<ecs::CStoryParagraph>(b)) {
								continue;
							}
							const std::string text =
								joinRuns(ecs.getComponent<ecs::CStoryParagraph>(b));
							if (!numericCell(text)) {
								continue;
							}
							const float w =
								measurePiece(ecs, cx, &measure, cellStyle, sizeLocal, defaultFont,
											 entt::null, decimalPrefix(text));
							auto& slot = colDecimal[static_cast<size_t>(cell->column)];
							slot = std::max(slot, w);
						}
					}
				}

				auto rowHasChip = [&](int row) {
					if (row < 0 || row > maxRow) {
						return false;
					}
					for (const auto* cell : byRow[static_cast<size_t>(row)]) {
						for (auto b : cell->blocks) {
							if (!ecs.hasComponent<ecs::CStoryParagraph>(b)) {
								continue;
							}
							for (const auto& run : ecs.getComponent<ecs::CStoryParagraph>(b).runs) {
								if (isSwatchRun(run)) {
									return true;
								}
							}
						}
					}
					return false;
				};

				// The cell paragraph's own alignment, when it carries a style:
				// authored data beats the compositor's house defaults below.
				auto cellAlign = [&](const ecs::StoryCell& cell, bool& authored) {
					authored = false;
					for (auto b : cell.blocks) {
						if (!ecs.hasComponent<ecs::CStoryParagraph>(b)) {
							continue;
						}
						const auto styleEnt = ecs.getComponent<ecs::CStoryParagraph>(b).style;
						if (styleEnt == entt::null) {
							continue;
						}
						authored = true;
						return resolveParagraphVisual(ecs, styleEnt).alignment;
					}
					return 0;
				};

				auto rowHeight = [&](int row) {
					if (row < 0 || row > maxRow) {
						return 0.f;
					}
					int lineCount = 1;
					for (const auto* cell : byRow[static_cast<size_t>(row)]) {
						lineCount =
							std::max(lineCount, static_cast<int>(cellLines(*cell, row).size()));
					}
					const float rowLead = row < headerRows ? headLeadLocal : leadLocal;
					float h = rowLead * static_cast<float>(lineCount) + inset * 2.f;
					if (rowHasChip(row)) {
						h = std::max(h, chip + inset * 2.f);
					}
					if (row < static_cast<int>(table.rowHeights.size()) &&
						table.rowHeights[static_cast<size_t>(row)] > 0.f) {
						// An authored height (IDML SingleRowHeight) already
						// includes the cell insets: it is the row's height,
						// not a leading. Wrapped extra lines may still grow it.
						float authored = table.rowHeights[static_cast<size_t>(row)];
						float dummy = 0.f;
						ptToPage(unit, authored, dummy, dummy, dummy);
						h = std::max(authored, rowLead * static_cast<float>(lineCount));
					}
					return h;
				};

				auto emitRow = [&](int row) {
					if (row < 0 || row > maxRow) {
						return 0.f;
					}
					const float h = rowHeight(row);
					for (const auto* cell : byRow[static_cast<size_t>(row)]) {
						cx.tableColumn = cell->column;
						cx.tableRow = row;
						float x = colLeft(cell->column);
						const float y0 = ctx.cursorY;
						const float cellW = colSpanW(cell->column, std::max(1, cell->columnSpan));
						glm::vec4 fill{0.f, 0.f, 0.f, 0.f};
						entt::entity fillPaint = entt::null;
						if (row < headerRows) {
							fillPaint = tableStyle.headerFill;
							fill = {0.90f, 0.90f, 0.92f, 1.f};
						} else if ((row - headerRows) % 2 == 1) {
							fillPaint = tableStyle.rowStripeFill;
							fill = {0.96f, 0.96f, 0.97f, 1.f};
						}
						applyPaintRgba(ecs, fillPaint, fill);
						if (fill.a > 0.01f) {
							placeSwatch(ecs, cx, ctx.page, x, y0, cellW, h, fill, block, fillPaint,
										ctx.pose);
							++placed;
						}
						x += inset;
						bool chips = false;
						for (auto b : cell->blocks) {
							if (!ecs.hasComponent<ecs::CStoryParagraph>(b)) {
								continue;
							}
							for (const auto& run : ecs.getComponent<ecs::CStoryParagraph>(b).runs) {
								if (!isSwatchRun(run)) {
									continue;
								}
								const auto ch = resolveCharacterVisual(ecs, run.style);
								glm::vec4 rgba = ch.rgba;
								applyPaintRgba(ecs, ch.paint, rgba);
								if (rgba.a <= 0.f) {
									rgba = {0.5f, 0.5f, 0.5f, 1.f};
								}
								const float cy = y0 + std::max(0.f, (h - chip) * 0.5f);
								placeSwatch(ecs, cx, ctx.page, x, cy, chip, chip, rgba, block,
											ch.paint, ctx.pose);
								x += chip + chipGap;
								++placed;
								chips = true;
							}
						}
						const auto lines = cellLines(*cell, row);
						const bool header = row < headerRows;
						const auto& style = header ? headStyle : cellStyle;
						const float rowSize = header ? headSizeLocal : sizeLocal;
						const float rowLead = header ? headLeadLocal : leadLocal;
						const auto face =
							header && cx.boldFont != entt::null ? cx.boldFont : defaultFont;
						bool authoredAlign = false;
						const int align = cellAlign(*cell, authoredAlign);
						// CText y is the baseline in PDF emit: center the wrapped
						// block of lines inside the row band.
						float textY = y0 + (h - (static_cast<float>(lines.size()) - 1.f) * rowLead +
											rowSize * 0.7f) *
											   0.5f;
						for (const auto& line : lines) {
							if (!line.empty()) {
								float tx = x;
								if (!chips && authoredAlign) {
									const float w = measurePiece(ecs, cx, &measure, style, rowSize,
																 face, entt::null, line);
									if (align == 1) {
										tx = colLeft(cell->column) +
											 std::max(inset, (cellW - w) * 0.5f);
									} else if (align == 2) {
										tx = colLeft(cell->column) +
											 std::max(inset, cellW - inset - w);
									}
								} else if (header && !chips) {
									const float w = measurePiece(ecs, cx, &measure, style, rowSize,
																 face, entt::null, line);
									tx =
										colLeft(cell->column) + std::max(inset, (cellW - w) * 0.5f);
								} else if (!header && !chips && numericCell(line)) {
									const float prefixW =
										measurePiece(ecs, cx, &measure, style, rowSize, face,
													 entt::null, decimalPrefix(line));
									const float dec =
										cell->column >= 0 &&
												cell->column < static_cast<int>(colDecimal.size())
											? colDecimal[static_cast<size_t>(cell->column)]
											: prefixW;
									tx = colLeft(cell->column) + inset +
										 std::max(0.f, dec - prefixW);
								}
								placeText(ecs, cx, ctx.page, tx, textY, line, style, rowSize, face,
										  &measure, entt::null, block, ctx.pose);
								++placed;
							} else if (!chips) {
								placeText(ecs, cx, ctx.page, x, textY, " ", style, rowSize, face,
										  &measure, entt::null, block, ctx.pose);
								++placed;
							}
							textY += rowLead;
						}
					}
					ctx.cursorY += h;
					cx.tableColumn = -1;
					cx.tableRow = -1;
					return h;
				};

				auto emitHeaders = [&]() {
					for (int h = 0; h < headerRows && h <= maxRow; ++h) {
						if (ctx.full(rowHeight(h))) {
							return false;
						}
						emitRow(h);
					}
					return true;
				};

				if (!emitHeaders()) {
					ctx.overflow();
					if (!emitHeaders()) {
						break;
					}
				}
				for (int row = headerRows; row <= maxRow; ++row) {
					const float h = rowHeight(row);
					if (ctx.full(h)) {
						ctx.overflow();
						emitHeaders();
					}
					emitRow(row);
				}
				if (!ctx.full(leadLocal)) {
					ctx.cursorY += leadLocal;
				}
			}
		}
		for (auto e : ecs.view<ecs::CLayoutFrameChain>()) {
			auto& c = ecs.getComponent<ecs::CLayoutFrameChain>(e);
			if (c.story == job.flow) {
				c.overset = ctx.overset;
			}
		}
		if (!ctx.chainFrames.empty()) {
			for (auto f : ctx.chainFrames) {
				if (ecs.hasComponent<ecs::CTextFrame>(f)) {
					ecs.getComponent<ecs::CTextFrame>(f).overset = false;
				}
			}
			if (ctx.overset) {
				const auto last = ctx.chainFrames.back();
				if (ecs.hasComponent<ecs::CTextFrame>(last)) {
					ecs.getComponent<ecs::CTextFrame>(last).overset = true;
				}
			}
		}
	}

	assignAppliedMasters(ecs);
	placed += instantiateMasters(ecs, &measure);
	bakeObjectStyles(ecs);

	const int pages = documentPageCount(ecs);
	spdlog::info("[rigLayout] composed {} text run(s) across {} page(s) from {} flow(s)", placed,
				 pages, jobs.size());
	(void)opts.streamCsvRegistry;
	(void)opts.csvRowsPerPage;
	return placed;
}

void hydrateStyleNames(MEcs& ecs) {
	fillStoryStyleNames(ecs);
}

} // namespace layout
} // namespace rigkit
