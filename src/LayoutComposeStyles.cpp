#include "LayoutCompose.h"
#include "LayoutComposeInternal.h"

#include <cctype>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "ecs/MEcs.h"
#include "CAssetRef.h"
#include "CColor.h"
#include "CDrawStyle.h"
#include "CLayout.h"
#include "CStory.h"
#include "CText.h"
#include "LayoutOps.h"

namespace rigkit {
namespace layout {
namespace {

entt::entity findStoryStyleByName(MEcs& ecs, const std::string& want) {
	const std::string key = detail::lower(want);
	for (auto e : ecs.view<ecs::CStoryParagraphStyle>()) {
		const auto& s = ecs.getComponent<ecs::CStoryParagraphStyle>(e);
		if (detail::lower(s.name) == key || detail::lower(ecs.entityName(e)) == key) {
			return e;
		}
	}
	for (auto e : ecs.view<ecs::CStoryCharacterStyle>()) {
		const auto& s = ecs.getComponent<ecs::CStoryCharacterStyle>(e);
		if (detail::lower(s.name) == key || detail::lower(ecs.entityName(e)) == key) {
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

std::string stripLayoutPrefix(const std::string& name) {
	static constexpr const char kPrefix[] = "layout-";
	constexpr size_t kLen = sizeof(kPrefix) - 1;
	if (name.size() > kLen && name.compare(0, kLen, kPrefix) == 0) {
		return name.substr(kLen);
	}
	return name;
}

struct StyleSpec {
	const char* storyName;
	float fontSize;
	float leading;
	float spaceBefore;
	float spaceAfter;
	int alignment;
};

} // namespace

namespace detail {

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

ecs::CLayoutParagraphStyle resolveParagraphVisual(MEcs& ecs, entt::entity storyStyle,
												  entt::entity block) {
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

bool styleKeepWithNext(MEcs& ecs, entt::entity blockEnt) {
	if (!ecs.hasComponent<ecs::CStoryParagraph>(blockEnt)) {
		return false;
	}
	const auto st = ecs.getComponent<ecs::CStoryParagraph>(blockEnt).style;
	return st != entt::null && ecs.hasComponent<ecs::CStoryParagraphStyle>(st) &&
		   ecs.getComponent<ecs::CStoryParagraphStyle>(st).keepWithNext;
}

bool styleKeepWithPrevious(MEcs& ecs, entt::entity blockEnt) {
	if (!ecs.hasComponent<ecs::CStoryParagraph>(blockEnt)) {
		return false;
	}
	const auto st = ecs.getComponent<ecs::CStoryParagraph>(blockEnt).style;
	return st != entt::null && ecs.hasComponent<ecs::CStoryParagraphStyle>(st) &&
		   ecs.getComponent<ecs::CStoryParagraphStyle>(st).keepWithPrevious;
}

} // namespace detail

ecs::CLayoutParagraphStyle paragraphVisual(MEcs& ecs, entt::entity storyStyle, entt::entity block) {
	return detail::resolveParagraphVisual(ecs, storyStyle, block);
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
	detail::fillStoryStyleNames(ecs);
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
		const std::string key = detail::lower(ident.name);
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
		const std::string key = detail::lower(ident.name);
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

void hydrateStyleNames(MEcs& ecs) {
	detail::fillStoryStyleNames(ecs);
}

} // namespace layout
} // namespace rigkit
