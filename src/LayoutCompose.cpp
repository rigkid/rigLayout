#include "LayoutCompose.h"
#include "LayoutMeasure.h"

#include "CAssetRef.h"
#include "CLayout.h"
#include "CLine.h"
#include "CPage.h"
#include "CProject.h"
#include "CRelationship.h"
#include "CStory.h"
#include "CText.h"
#include "CTransform.h"
#include "ecs/MEcs.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>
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
	out.rgba = s.rgba;
}

ecs::CLayoutParagraphStyle resolveParagraphVisual(MEcs& ecs, entt::entity storyStyle) {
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
		applyParagraphVisual(out, ecs.getComponent<ecs::CLayoutParagraphStyle>(chain[static_cast<size_t>(i)]));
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
		out.rgba = s.rgba;
	}
	return out;
}

void dressText(MEcs& ecs, ecs::CText& t, const ecs::CLayoutParagraphStyle& style,
			   float fontSizePage, entt::entity defaultFont, entt::entity charStyle) {
	t.fontSize = fontSizePage;
	t.rgba = style.rgba;
	t.font = (style.font != entt::null) ? style.font : defaultFont;
	t.useKerning = true;
	if (charStyle == entt::null) {
		return;
	}
	const auto ch = resolveCharacterVisual(ecs, charStyle);
	if (ch.font != entt::null) {
		t.font = ch.font;
	}
	if (ch.fontSize > 0.f) {
		t.fontSize = (style.fontSize > 0.f) ? (fontSizePage * (ch.fontSize / style.fontSize))
											: fontSizePage;
	}
	if (ch.italic) {
		t.axes.push_back({0x6974616c, 1.f}); // 'ital'
		t.features = t.features.empty() ? "ital" : t.features + ",ital";
	}
	if (ch.bold) {
		t.axes.push_back({0x77676874, 700.f}); // 'wght'
	}
}

entt::entity placeText(MEcs& ecs, entt::entity page, float x, float y, const std::string& text,
					   const ecs::CLayoutParagraphStyle& style, float fontSizePage,
					   entt::entity defaultFont, TextMeasure* measure,
					   entt::entity charStyle = entt::null) {
	auto e = ecs.createEntity("bake-text");
	ecs::CText t;
	t.text = text;
	// Page units â€” rigPdf multiplies by unitâ†’pt (same convention as path geometry).
	dressText(ecs, t, style, fontSizePage, defaultFont, charStyle);
	CLayoutBake bake;
	if (measure) {
		bake.width = measure->width(ecs, t);
	}
	ecs.addComponent(e, t);
	ecs::CTransform xf;
	xf.position = {x, y, 0.f};
	ecs.addComponent(e, xf);
	ecs::CRelationship rel;
	rel.parent = page;
	ecs.addComponent(e, rel);
	ecs.addComponent(e, bake);
	return e;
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
	for (auto e : ecs.view<ecs::CProject>()) {
		const auto& p = ecs.getComponent<ecs::CProject>(e);
		if (!p.title.empty()) {
			return p.title;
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
		if (m != entt::null && ecs.registry().valid(m)) {
			return m;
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

std::string resolveTokens(std::string text, int page, int pages, const std::string& title) {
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
	entt::entity page{entt::null};
	ecs::CPage spec;
	float cursorX = 0.f;
	float cursorY = 0.f;
	float contentW = 0.f;
	float contentBottom = 0.f;
	int overflows = 0;

	void bind(entt::entity e) {
		page = e;
		spec = ecs->getComponent<ecs::CPage>(e);
		cursorX = spec.marginLeft;
		cursorY = spec.marginTop;
		contentW = spec.width - spec.marginLeft - spec.marginRight;
		contentBottom = spec.height - spec.marginBottom;
	}

	void overflow() {
		if (overflows >= 500) {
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
		cursorX = spec.marginLeft;
		cursorY = spec.marginTop;
		contentW = spec.width - spec.marginLeft - spec.marginRight;
		contentBottom = spec.height - spec.marginBottom;
	}

	bool full(float lead) const { return cursorY + lead > contentBottom; }
};

struct StyledWord {
	std::string text;
	entt::entity style{entt::null};
	bool newline = false;
};

float measurePiece(MEcs& ecs, TextMeasure* measure, const ecs::CLayoutParagraphStyle& vis,
				   float sizeLocal, entt::entity defaultFont, entt::entity charStyle,
				   const std::string& text) {
	ecs::CText probe;
	probe.text = text;
	dressText(ecs, probe, vis, sizeLocal, defaultFont, charStyle);
	if (measure) {
		return measure->width(ecs, probe);
	}
	return static_cast<float>(text.size()) * std::max(sizeLocal, 0.001f) * 0.5f;
}

void emitWrapped(MEcs& ecs, PlaceCtx& ctx, TextMeasure* measure,
				 const std::vector<ecs::StoryRun>& runs, const std::string& prefix,
				 ecs::CLayoutParagraphStyle vis, float sizeLocal, float leadLocal,
				 float indentLocal, entt::entity defaultFont, int& placed) {
	std::vector<StyledWord> words;
	auto pushWord = [&](std::string w, entt::entity style) {
		if (!w.empty()) {
			words.push_back({std::move(w), style, false});
		}
	};
	if (!prefix.empty()) {
		pushWord(prefix, entt::null);
	}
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

	struct LineItem {
		std::string text;
		entt::entity style{entt::null};
		float width = 0.f;
	};
	std::vector<LineItem> line;
	bool firstLine = true;
	const float spaceW =
		measurePiece(ecs, measure, vis, sizeLocal, defaultFont, entt::null, " ");

	auto lineWidth = [&]() {
		float w = 0.f;
		for (size_t i = 0; i < line.size(); ++i) {
			if (i > 0) {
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
		if (ctx.full(leadLocal)) {
			ctx.overflow();
		}
		if (ctx.full(leadLocal)) {
			line.clear();
			return;
		}
		const float indent = firstLine ? indentLocal : 0.f;
		const float avail = std::max(ctx.contentW - indent, 0.001f);
		const float used = lineWidth();
		float x = ctx.cursorX + indent;
		float extraGap = 0.f;
		if (vis.alignment == 1) {
			x += (avail - used) * 0.5f;
		} else if (vis.alignment == 2) {
			x += avail - used;
		} else if (vis.alignment == 3 && !lastOfPara && line.size() > 1) {
			extraGap = std::max(0.f, (avail - used) / static_cast<float>(line.size() - 1));
		}
		if (extraGap > 0.f) {
			for (size_t i = 0; i < line.size(); ++i) {
				placeText(ecs, ctx.page, x, ctx.cursorY, line[i].text, vis, sizeLocal, defaultFont,
						  measure, line[i].style);
				x += line[i].width + spaceW + extraGap;
				++placed;
			}
		} else {
			std::string acc;
			entt::entity accStyle = line.front().style;
			auto emitAcc = [&]() {
				if (acc.empty()) {
					return;
				}
				const float w =
					measurePiece(ecs, measure, vis, sizeLocal, defaultFont, accStyle, acc);
				placeText(ecs, ctx.page, x, ctx.cursorY, acc, vis, sizeLocal, defaultFont, measure,
						  accStyle);
				x += w;
				++placed;
				acc.clear();
			};
			for (size_t i = 0; i < line.size(); ++i) {
				if (line[i].style != accStyle) {
					emitAcc();
					accStyle = line[i].style;
				}
				if (!acc.empty()) {
					acc += ' ';
				}
				acc += line[i].text;
			}
			emitAcc();
		}
		ctx.cursorY += leadLocal;
		line.clear();
		firstLine = false;
	};

	auto appendWord = [&](const StyledWord& w) {
		const float indent = firstLine && line.empty() ? indentLocal : 0.f;
		const float avail = std::max(ctx.contentW - indent, 0.001f);
		float wordW = measurePiece(ecs, measure, vis, sizeLocal, defaultFont, w.style, w.text);
		if (!line.empty() && lineWidth() + spaceW + wordW > avail) {
			flushLine(false);
		}
		if (line.empty() && wordW > avail) {
			ecs::CText probe;
			probe.text = w.text;
			dressText(ecs, probe, vis, sizeLocal, defaultFont, w.style);
			const auto parts =
				measure ? measure->wrapPlain(ecs, probe, avail)
						: std::vector<std::string>{w.text};
			for (size_t i = 0; i < parts.size(); ++i) {
				LineItem item;
				item.text = parts[i];
				item.style = w.style;
				item.width = measurePiece(ecs, measure, vis, sizeLocal, defaultFont, w.style,
										  item.text);
				line.push_back(item);
				if (i + 1 < parts.size()) {
					flushLine(false);
				}
			}
			return;
		}
		LineItem item;
		item.text = w.text;
		item.style = w.style;
		item.width = wordW;
		line.push_back(item);
	};

	for (const auto& w : words) {
		if (w.newline) {
			flushLine(false);
			if (line.empty()) {
				ctx.cursorY += leadLocal * 0.5f;
			}
			continue;
		}
		appendWord(w);
	}
	flushLine(true);
}

} // namespace

void ensureDefaultStylesheet(MEcs& ecs, const ComposeOptions& opts) {
	fillStoryStyleNames(ecs);
	const auto font = ensureFontAsset(ecs, opts.defaultFontPath);

	static const StyleSpec kSpecs[] = {
		{"Paragraph", 10.f, 13.f, 0.f, 6.f, 0},
		{"Title", 22.f, 26.f, 0.f, 10.f, 1},
		{"Subtitle", 12.f, 16.f, 0.f, 8.f, 1},
		{"Heading", 14.f, 18.f, 10.f, 6.f, 0},
		{"Numbered List", 10.f, 13.f, 0.f, 4.f, 0},
		{"Note", 11.f, 15.f, 0.f, 8.f, 0},
	};

	for (const auto& spec : kSpecs) {
		const auto story = findStoryStyleByName(ecs, spec.storyName);
		if (story == entt::null || layoutStyleForStory(ecs, story) != entt::null) {
			continue;
		}
		auto e = ecs.createEntity(std::string("layout-") + spec.storyName);
		ecs::CLayoutParagraphStyle s;
		s.name = spec.storyName;
		s.storyStyle = story;
		s.font = font;
		s.fontSize = spec.fontSize;
		s.leading = spec.leading;
		s.spaceBefore = spec.spaceBefore;
		s.spaceAfter = spec.spaceAfter;
		s.alignment = spec.alignment;
		s.rgba = {0.05f, 0.05f, 0.08f, 1.f};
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
	for (auto story : ecs.view<ecs::CStoryParagraphStyle>()) {
		if (layoutStyleForStory(ecs, story) != entt::null) {
			continue;
		}
		const auto& ident = ecs.getComponent<ecs::CStoryParagraphStyle>(story);
		auto e = ecs.createEntity(std::string("layout-") + ident.name);
		ecs::CLayoutParagraphStyle s;
		s.name = ident.name;
		s.storyStyle = story;
		s.basedOn = paraLayout;
		s.font = font;
		s.fontSize = 10.f;
		s.leading = 13.f;
		s.spaceAfter = 6.f;
		s.rgba = {0.05f, 0.05f, 0.08f, 1.f};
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
		s.font = font;
		s.italic = key.find("italic") != std::string::npos || key.find("emphasis") != std::string::npos;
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
}

int instantiateMasters(MEcs& ecs, TextMeasure* measure) {
	assignAppliedMasters(ecs);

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
	int stamped = 0;

	for (auto page : ecs.view<ecs::CPage>()) {
		if (isMasterPage(ecs, page)) {
			continue;
		}
		const auto master = masterForPage(ecs, page);
		if (master == entt::null) {
			continue;
		}
		const auto& sheet = ecs.getComponent<ecs::CPage>(page);
		const int printed = folioNumber(sheet);

		for (auto child : ecs.view<ecs::CRelationship>()) {
			if (ecs.getComponent<ecs::CRelationship>(child).parent != master) {
				continue;
			}
			if (isMasterPage(ecs, child) || ecs.hasComponent<ecs::CPage>(child) ||
				ecs.hasComponent<ecs::CStoryFlow>(child)) {
				continue;
			}

			auto stamp = ecs.createEntity("master-stamp");
			ecs.addComponent(stamp, ecs::CRelationship{page});
			ecs.addComponent(stamp, CLayoutBake{});
			ecs.addComponent(stamp, CLayoutMasterItem{});

			if (ecs.hasComponent<ecs::CTransform>(child)) {
				ecs.addComponent(stamp, ecs.getComponent<ecs::CTransform>(child));
			}
			if (ecs.hasComponent<ecs::CLine>(child)) {
				ecs.addComponent(stamp, ecs.getComponent<ecs::CLine>(child));
			}
			if (ecs.hasComponent<ecs::CText>(child)) {
				auto text = ecs.getComponent<ecs::CText>(child);
				int align = 0;
				if (ecs.hasComponent<CLayoutTextVariable>(child)) {
					const auto& var = ecs.getComponent<CLayoutTextVariable>(child);
					align = var.align;
					if (var.kind == 0) {
						text.text = std::to_string(printed);
					} else if (var.kind == 1) {
						text.text = std::to_string(pages);
					} else if (var.kind == 2) {
						text.text = title.empty() ? text.text : title;
					}
				}
				text.text = resolveTokens(std::move(text.text), printed, pages, title);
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
						xf.position.x = (sheet.width - bake.width) * 0.5f;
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
	const auto defaultFont = ensureFontAsset(ecs, opts.defaultFontPath);
	TextMeasure measure(opts.packetRoot);
	int placed = 0;

	struct PageFlow {
		entt::entity page{entt::null};
		entt::entity flow{entt::null};
	};
	std::vector<PageFlow> jobs;
	for (auto flow : ecs.view<ecs::CStoryFlow, ecs::CRelationship>()) {
		const auto& rel = ecs.getComponent<ecs::CRelationship>(flow);
		if (rel.parent == entt::null || !ecs.hasComponent<ecs::CPage>(rel.parent) ||
			isMasterPage(ecs, rel.parent)) {
			continue;
		}
		jobs.push_back({rel.parent, flow});
	}
	std::sort(jobs.begin(), jobs.end(), [&](const PageFlow& a, const PageFlow& b) {
		return ecs.getComponent<ecs::CPage>(a.page).index <
			   ecs.getComponent<ecs::CPage>(b.page).index;
	});

	PlaceCtx ctx;
	ctx.ecs = &ecs;

	for (const auto& job : jobs) {
		ctx.bind(job.page);
		const std::string unit = ctx.spec.unit.empty() ? "in" : ctx.spec.unit;
		int listIndex = 0;

		const auto& flow = ecs.getComponent<ecs::CStoryFlow>(job.flow);
		for (auto block : flow.blocks) {
			if (ecs.hasComponent<ecs::CStoryParagraph>(block)) {
				const auto& para = ecs.getComponent<ecs::CStoryParagraph>(block);
				auto vis = resolveParagraphVisual(ecs, para.style);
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

				if (ctx.full(leadLocal + spaceBefore)) {
					ctx.overflow();
				}
				ctx.cursorY += spaceBefore;
				emitWrapped(ecs, ctx, &measure, para.runs, prefix, vis, sizeLocal, leadLocal,
							indentLocal, defaultFont, placed);
				ctx.cursorY += spaceAfter;
			} else if (ecs.hasComponent<ecs::CStoryTable>(block)) {
				const auto& table = ecs.getComponent<ecs::CStoryTable>(block);
				const int cols = std::max(1, table.columnCount);
				const float colW = ctx.contentW / static_cast<float>(cols);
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
				ecs::CLayoutParagraphStyle cellStyle;
				cellStyle.fontSize = 8.f;
				cellStyle.leading = 10.f;
				cellStyle.rgba = {0.1f, 0.1f, 0.12f, 1.f};
				cellStyle.font = defaultFont;
				float sizeLocal = cellStyle.fontSize;
				float leadLocal = cellStyle.leading;
				float z0 = 0.f, z1 = 0.f;
				ptToPage(unit, sizeLocal, leadLocal, z0, z1);
				const int headerRows = std::max(0, table.headerRowCount);

				auto cellLines = [&](const ecs::StoryCell& cell) {
					std::string text;
					for (auto b : cell.blocks) {
						if (ecs.hasComponent<ecs::CStoryParagraph>(b)) {
							if (!text.empty()) {
								text += '\n';
							}
							text += joinRuns(ecs.getComponent<ecs::CStoryParagraph>(b));
						}
					}
					ecs::CText probe;
					probe.text = text;
					dressText(ecs, probe, cellStyle, sizeLocal, defaultFont, entt::null);
					const int span = std::max(1, cell.columnSpan);
					const float width = colW * static_cast<float>(span);
					return measure.wrapPlain(ecs, probe, width);
				};

				auto rowHeight = [&](int row) {
					if (row < 0 || row > maxRow) {
						return 0.f;
					}
					int lines = 1;
					for (const auto* cell : byRow[static_cast<size_t>(row)]) {
						lines = std::max(lines, std::max(1, static_cast<int>(cellLines(*cell).size())));
					}
					return leadLocal * static_cast<float>(lines);
				};

				auto emitRow = [&](int row) {
					if (row < 0 || row > maxRow) {
						return 0.f;
					}
					const float h = rowHeight(row);
					for (const auto* cell : byRow[static_cast<size_t>(row)]) {
						const auto lines = cellLines(*cell);
						const float x = ctx.cursorX + colW * static_cast<float>(cell->column);
						float y = ctx.cursorY;
						for (const auto& line : lines) {
							placeText(ecs, ctx.page, x, y, line, cellStyle, sizeLocal, defaultFont,
									  &measure);
							++placed;
							y += leadLocal;
						}
					}
					ctx.cursorY += h;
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
	}

	assignAppliedMasters(ecs);
	placed += instantiateMasters(ecs, &measure);

	const int pages = documentPageCount(ecs);
	spdlog::info("[rigLayout] composed {} text run(s) across {} page(s) from {} flow(s)", placed,
				 pages, jobs.size());
	(void)opts.streamCsvRegistry;
	(void)opts.csvRowsPerPage;
	return placed;
}

} // namespace layout
} // namespace rigkit
