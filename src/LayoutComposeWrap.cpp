#include "LayoutComposeInternal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <optional>
#include <regex>
#include <spdlog/spdlog.h>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ecs/MEcs.h"
#include "CLayout.h"
#include "CStory.h"
#include "CText.h"
#include "LayoutHyphen.h"
#include "LayoutMeasure.h"

namespace rigkit {
namespace layout {
namespace {

struct StyledWord {
	std::string text;
	entt::entity style{entt::null};
	bool newline = false;
};

/// Number gutter: right-align "1." / "20." on the same edge, then hang the text.
float listHang(MEcs& ecs, detail::ComposeContext& cx, TextMeasure* measure,
			   const ecs::CLayoutParagraphStyle& vis, float sizeLocal, entt::entity defaultFont,
			   const std::string& prefix) {
	if (prefix.empty()) {
		return 0.f;
	}
	const float spaceW =
		detail::measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, entt::null, " ");
	const float twoDigit =
		detail::measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, entt::null, "20.");
	const float thisW =
		detail::measurePiece(ecs, cx, measure, vis, sizeLocal, defaultFont, entt::null, prefix);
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

} // namespace

namespace detail {

std::string joinRuns(const ecs::CStoryParagraph& p) {
	std::string out;
	for (const auto& r : p.runs) {
		out += r.text;
	}
	return out;
}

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

std::vector<WrapSlot> planWrapSlots(MEcs& ecs, ComposeContext& cx, const PlaceCtx& ctx,
									TextMeasure* measure, const ecs::CLayoutParagraphStyle& vis,
									float sizeLocal, float leadLocal, entt::entity defaultFont,
									float startY, bool firstLine, float minSpan) {
	std::vector<WrapSlot> slots;
	if (!ctx.wrap || ctx.contentW <= 0.f) {
		return slots;
	}
	// A band covers the line's ink: ascent above the baseline, descender below.
	float asc = sizeLocal * 0.8f;
	if (measure) {
		ecs::CText probe;
		probe.text = "H";
		dressText(ecs, cx, probe, vis, sizeLocal, defaultFont, entt::null);
		asc = std::max(measure->ascent(ecs, probe), 0.f);
		if (asc <= 0.f) {
			asc = sizeLocal * 0.8f;
		}
	}
	const float desc = sizeLocal * 0.28f;
	const float colX0 = ctx.cursorX;
	const float colX1 = ctx.cursorX + ctx.contentW;
	const bool seatPending = ctx.usingFrames && !ctx.topSeated;
	const bool firstAscentSeat = seatPending && startY <= ctx.frameY + ctx.insetT + 1e-4f &&
								 ctx.contentBottom - startY >= sizeLocal * 0.7f;
	float y = startY;
	bool first = true;
	for (int guard = 0; guard < 4000; ++guard) {
		if (!(y + leadLocal <= ctx.contentBottom + 1e-4f) && !(first && firstAscentSeat)) {
			break;
		}
		float by = y;
		if (first && seatPending) {
			by = std::max(by, ctx.frameY + ctx.insetT + asc);
		}
		if (!vis.baselineGridFirstLineOnly || (first && firstLine)) {
			by = snappedBaselineY(ctx, by, vis);
		}
		bool columnEnds = false;
		const auto spans = ctx.wrap->freeSpans(colX0, colX1, by - asc, by + desc, &columnEnds);
		if (columnEnds) {
			break;
		}
		for (const auto& span : spans) {
			if (span.x1 - span.x0 >= minSpan) {
				// The first band of a frame is seated by the line itself.
				slots.push_back({by, span.x0, span.x1 - span.x0, first ? startY : by});
			}
		}
		y = by + leadLocal;
		first = false;
	}
	return slots;
}
void emitWrapped(MEcs& ecs, ComposeContext& cx, PlaceCtx& ctx, TextMeasure* measure,
				 const std::vector<ecs::StoryRun>& runsIn, const std::string& prefix,
				 ecs::CLayoutParagraphStyle vis, float sizeLocal, float leadLocal,
				 float indentLocal, entt::entity defaultFont, int& placed,
				 entt::entity storyBlock) {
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
			if (!ctx.holdBaseline) {
				ctx.cursorY += leadLocal;
			}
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
			float tabX = ctx.cursorX + indent - hangL;
			size_t i = 0;
			while (i < line.size()) {
				if (line[i].tab) {
					const float from = tabX - ctx.cursorX;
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
					tabX = tx + chunkW;
					continue;
				}
				placeText(ecs, cx, ctx.page, tabX, ctx.cursorY, line[i].text, vis, sizeLocal,
						  defaultFont, measure, line[i].style, storyBlock, ctx.pose);
				tabX += line[i].width + (line[i].spaceAfter ? spaceW : 0.f);
				++placed;
				++i;
			}
			if (!ctx.holdBaseline) {
				ctx.cursorY += leadLocal;
			}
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
		if (!ctx.holdBaseline) {
			ctx.cursorY += leadLocal;
		}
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

	// One line's feasible breaks starting at atom @p i. The single-width breaker
	// and the slot breaker below both score lines through this, so a line costs
	// the same wherever it sits. @p take(j, demerits, hyphenated) is called for
	// every break the line can end on.
	auto kpExpand = [&](size_t begin, size_t n, size_t i, float avail, bool paraFirst,
						bool prevHyphen, auto&& take) {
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
				const float lineIndent = (paraFirst ? indentLocal : 0.f) + vis.leftIndent + hang;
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
				const float r = (diff >= 0.f) ? diff / stretch : diff / std::max(shrink, 0.001f);
				const float ar = std::min(std::fabs(r), 4.f);
				badness = 100.f * ar * ar * ar;
			}
			float dem = (10.f + badness) * (10.f + badness);
			if (hyph) {
				dem += 4900.f;
				if (prevHyphen) {
					dem += 3000.f; // consecutive hyphenated lines
				}
			}
			take(j, dem, hyph);
			relaxed = true;
			if (overfull) {
				break;
			}
		}
	};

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
			const bool paraFirst = (i == 0 && paraStart);
			const float avail = paraFirst ? availFirst : availBody;
			kpExpand(begin, n, i, avail, paraFirst, nodes[i].hyphen,
					 [&](size_t j, float dem, bool hyph) {
						 if (nodes[i].dem + dem < nodes[j + 1].dem) {
							 nodes[j + 1].dem = nodes[i].dem + dem;
							 nodes[j + 1].prev = static_cast<int>(i);
							 nodes[j + 1].hyphen = hyph;
						 }
					 });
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

	// Total-fit over lines whose width depends on where they sit: the k-th line
	// of the region takes slot k. The state is (line, atom), so a break set is
	// scored against the slot each of its lines actually lands in. Lines past
	// the last slot use the column's body width (they re-break in the next
	// region, as with the single-width breaker).
	auto kpBreakSlots = [&](size_t begin, size_t end, const std::vector<WrapSlot>& slots,
							float tailBody, bool paraStart) {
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
		const size_t S = slots.size();
		std::vector<std::vector<Node>> layer(S + 1);
		layer[0].assign(n + 1, Node{});
		layer[0][0].dem = 0.f;
		for (size_t k = 0; k < S; ++k) {
			layer[k + 1].assign(n + 1, Node{});
			for (size_t i = 0; i < n; ++i) {
				const Node from = layer[k][i];
				if (from.dem >= kInf) {
					continue;
				}
				const bool paraFirst = (k == 0 && i == 0 && paraStart);
				const float cw = slots[k].w;
				const float avail =
					paraFirst ? std::max(cw - indentLocal - vis.leftIndent - hang - vis.rightIndent,
										 0.001f)
							  : std::max(cw - vis.leftIndent - hang - vis.rightIndent, 0.001f);
				kpExpand(begin, n, i, avail, paraFirst, from.hyphen,
						 [&](size_t j, float dem, bool hyph) {
							 auto& to = layer[k + 1][j + 1];
							 if (from.dem + dem < to.dem) {
								 to.dem = from.dem + dem;
								 to.prev = static_cast<int>(i);
								 to.hyphen = hyph;
							 }
						 });
			}
		}
		// Past the slots every line has the same width: one-dimensional from here.
		std::vector<Node> tail = layer[S];
		std::vector<char> tailFromLayer(n + 1, 1);
		for (size_t i = 0; i < n; ++i) {
			if (tail[i].dem >= kInf) {
				continue;
			}
			kpExpand(begin, n, i, tailBody, false, tail[i].hyphen,
					 [&](size_t j, float dem, bool hyph) {
						 if (tail[i].dem + dem < tail[j + 1].dem) {
							 tail[j + 1].dem = tail[i].dem + dem;
							 tail[j + 1].prev = static_cast<int>(i);
							 tail[j + 1].hyphen = hyph;
							 tailFromLayer[j + 1] = 0;
						 }
					 });
		}
		// Best finish: after any line count, or through the tail.
		size_t bestK = S + 1;
		float best = tail[n].dem;
		for (size_t k = 1; k < S; ++k) {
			if (layer[k][n].dem < best) {
				best = layer[k][n].dem;
				bestK = k;
			}
		}
		std::vector<Chosen> rev;
		int guard = 0;
		const int cap = static_cast<int>(n) * 2 + static_cast<int>(S) + 4;
		if (bestK == S + 1) {
			int cur = static_cast<int>(n);
			while (cur > 0 && !tailFromLayer[static_cast<size_t>(cur)] && guard++ < cap) {
				rev.push_back({begin + static_cast<size_t>(cur),
							   tail[static_cast<size_t>(cur)].hyphen});
				cur = tail[static_cast<size_t>(cur)].prev;
			}
			bestK = S;
			// cur is a node of layer S now; walk down the layers from there.
			int at = cur;
			for (size_t k = bestK; k > 0 && at > 0 && guard++ < cap; --k) {
				const auto& node = layer[k][static_cast<size_t>(at)];
				rev.push_back({begin + static_cast<size_t>(at), node.hyphen});
				at = node.prev;
			}
		} else {
			int at = static_cast<int>(n);
			for (size_t k = bestK; k > 0 && at > 0 && guard++ < cap; --k) {
				const auto& node = layer[k][static_cast<size_t>(at)];
				rev.push_back({begin + static_cast<size_t>(at), node.hyphen});
				at = node.prev;
			}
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
			// Items that wrap: lines take the free slots of the region, not one width.
			std::vector<WrapSlot> slots;
			if (ctx.wrap) {
				float widest = 0.f;
				for (size_t k = pos; k < segEnd; ++k) {
					widest = std::max(widest, atoms[k].width);
				}
				const float minSpan =
					std::min(std::max(widest, sizeLocal * 3.f), std::max(ctx.contentW, 0.001f));
				slots = planWrapSlots(ecs, cx, ctx, measure, vis, sizeLocal, leadLocal,
									  defaultFont, ctx.cursorY, paraStart, minSpan);
			}
			const bool wrapped = ctx.wrap != nullptr;
			const auto lines = wrapped ? kpBreakSlots(pos, segEnd, slots, availBody, paraStart)
									   : kpBreak(pos, segEnd, availFirst, availBody, paraStart);
			if (lines.empty()) {
				break;
			}
			const int total = static_cast<int>(lines.size());
			int fitNow = wrapped ? static_cast<int>(slots.size())
								 : static_cast<int>(std::floor(
									   (ctx.contentBottom - ctx.cursorY) /
										   std::max(leadLocal, 0.0001f) +
									   1e-4f));
			fitNow = std::max(fitNow, 0);
			if (!wrapped && fitNow == 0 && ctx.usingFrames && !ctx.topSeated &&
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
			const float planX = ctx.cursorX;
			const auto regionKey = [&]() {
				return std::make_tuple(ctx.page, ctx.frameIndex, ctx.columnIndex);
			};
			const auto planRegion = regionKey();
			bool regionMoved = false;
			for (int li = 0; li < emitN; ++li) {
				const size_t le = lines[static_cast<size_t>(li)].end;
				const bool lastOfPara = (si + 1 == segments.size()) && (le == segEnd);
				if (wrapped) {
					// Seat the line in its slot; a band that holds several lines keeps
					// one baseline until its last line is placed.
					const auto& slot = slots[static_cast<size_t>(li)];
					ctx.cursorX = slot.x;
					ctx.contentW = slot.w;
					ctx.cursorY = std::max(ctx.cursorY, slot.cursor);
					ctx.holdBaseline = li + 1 < emitN &&
									   std::fabs(slots[static_cast<size_t>(li) + 1].y - slot.y) < 1e-5f;
				}
				emitLine(pos, le, lines[static_cast<size_t>(li)].hyphen, lastOfPara);
				pos = le;
				if (wrapped) {
					ctx.holdBaseline = false;
					if (regionKey() != planRegion) {
						regionMoved = true; // overflow rebound the column: re-plan the rest
						break;
					}
					ctx.cursorX = planX;
					ctx.contentW = planW;
				}
				if (ctx.contentW != planW) {
					break; // region changed under us - re-break the rest
				}
			}
			if (splitHere && pos < segEnd && ctx.contentW == planW && !regionMoved) {
				ctx.overflow(); // widow keep: push the tail to the next region
			}
		}
	}
}

/** @brief Count wrapped lines for a paragraph without placing text. */
int countWrappedLines(MEcs& ecs, ComposeContext& cx, TextMeasure* measure, float contentW,
					  const std::vector<ecs::StoryRun>& runsIn, const std::string& prefix,
					  const ecs::CLayoutParagraphStyle& vis, float sizeLocal, float indentLocal,
					  entt::entity defaultFont, const std::vector<WrapSlot>* slots) {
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
		// Where items wrap, line k sits in slot k; past the slots the column's width applies.
		const float lineW = (slots && static_cast<size_t>(lines) < slots->size())
								? (*slots)[static_cast<size_t>(lines)].w
								: contentW;
		const float avail = std::max(lineW - indent - vis.rightIndent, 0.001f);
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
							  entt::entity block, entt::entity defaultFont, int listIndexHint,
							  const PlaceCtx* at, float startY) {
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
	if (at && at->wrap) {
		// Same slots placement will use, so the count and the height agree with it.
		float widest = 0.f;
		for (const auto& run : para.runs) {
			std::string word;
			for (size_t i = 0; i <= run.text.size(); ++i) {
				if (i == run.text.size() || std::isspace(static_cast<unsigned char>(run.text[i]))) {
					if (!word.empty()) {
						widest = std::max(widest, measurePiece(ecs, cx, measure, vis, sizeLocal,
															   defaultFont, run.style, word));
						word.clear();
					}
				} else {
					word.push_back(run.text[i]);
				}
			}
		}
		const float minSpan = std::min(std::max(widest, sizeLocal * 3.f), std::max(contentW, 0.001f));
		const auto slots = planWrapSlots(ecs, cx, *at, measure, vis, sizeLocal, leadLocal,
										 defaultFont, startY + spaceBefore, true, minSpan);
		if (!slots.empty()) {
			const int wrappedLines = countWrappedLines(ecs, cx, measure, contentW, para.runs,
													   prefix, vis, sizeLocal, indentLocal,
													   defaultFont, &slots);
			const size_t used = static_cast<size_t>(wrappedLines);
			const float lastY = used <= slots.size()
									? slots[used - 1].y
									: slots.back().y + static_cast<float>(used - slots.size()) * leadLocal;
			return spaceBefore + (lastY - (startY + spaceBefore)) + leadLocal + spaceAfter;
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
											 defaultFont, static_cast<int>(i) + 1, &ctx,
											 ctx.cursorY + total);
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

} // namespace detail
} // namespace layout
} // namespace rigkit
