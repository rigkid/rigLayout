#pragma once

/**
 * @file
 * @brief Internal shared structs, UTF-8 / hang / unit helpers, and stage seams for layout compose.
 * @details Included only by `LayoutCompose*.cpp`. Not a public pack header.
 */

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <entt/entt.hpp>
#include <string>
#include <vector>

#include <unordered_map>

#include "CPage.h"
#include "LayoutWrapObstacles.h"

namespace rigkit {

class MEcs;

namespace ecs {
struct CLayoutCharacterStyle;
struct CLayoutGrid;
struct CLayoutParagraphStyle;
struct CStoryParagraph;
struct CText;
struct CTransform;
struct StoryRun;
} // namespace ecs

namespace layout {

class Hyphenator;
class TextMeasure;

namespace detail {

inline std::string lower(std::string s) {
	for (char& c : s) {
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return s;
}

inline size_t utf8NextAt(const std::string& s, size_t i) {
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

inline int utf8Glyphs(const std::string& s) {
	int n = 0;
	for (size_t i = 0; i < s.size(); i = utf8NextAt(s, i)) {
		++n;
	}
	return n;
}

inline uint32_t utf8CpAt(const std::string& s, size_t i, size_t& next) {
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
inline float hangOpenFactor(uint32_t cp) {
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
inline float hangCloseFactor(uint32_t cp) {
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

inline void ptToPage(const std::string& unit, float& size, float& lead, float& before,
					 float& after) {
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

/// State one compose / master-stamp call threads through every place helper.
/// Lives on the caller's stack; nothing survives the call.
struct ComposeContext {
	/// Pattern set for this compose; null when unloaded or not ready.
	const Hyphenator* hyphen = nullptr;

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

	/// Wrap obstacles per text frame, built on first use and kept for this compose.
	std::unordered_map<entt::entity, WrapObstacles> wrapCache;
	/// Obstacles for @p frame (null when nothing wraps it).
	const WrapObstacles* wrapFor(MEcs& ecs, entt::entity frame, const glm::mat4& toPage);
};

/// Frame-local (x, y) to page. Identity when the flow is not in a frame.
struct Pose2 {
	glm::mat4 toPage{1.f};
	glm::quat rot{1.f, 0.f, 0.f, 0.f};

	glm::vec2 map(float x, float y) const {
		const glm::vec4 p = toPage * glm::vec4(x, y, 0.f, 1.f);
		return {p.x, p.y};
	}

	void apply(ecs::CTransform& xf, float x, float y) const;
};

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
	Pose2 pose; ///< frame-local to page; identity on a page-box flow
	/// Items that text in the bound frame wraps around; null on a page-box flow.
	const WrapObstacles* wrap = nullptr;
	/// Set while a line is one of several on a band: it must not advance the baseline.
	bool holdBaseline = false;

	void bindPageBox();
	void bind(entt::entity e);
	void rebindPageFrom(entt::entity frame);
	void bindColumn();
	bool applyFrame(entt::entity f);
	bool bindChain(entt::entity flow);
	entt::entity stampMasterFrames(entt::entity ontoPage);
	void markOverset();
	void overflow();
	/// Skip remaining columns/frames on this page and move to the next page's first frame.
	void advancePage();
	/// After this paragraph, following content starts on an odd (recto) or even (verso) page.
	void advanceToSide(bool wantOdd);

	bool full(float lead) const { return cursorY + lead > contentBottom; }
};

// ---- Styles stage (LayoutComposeStyles.cpp) ----

glm::vec4 paintRgba(MEcs& ecs, entt::entity paint);
bool applyPaintRgba(MEcs& ecs, entt::entity paint, glm::vec4& rgba);
ecs::CLayoutParagraphStyle resolveParagraphVisual(MEcs& ecs, entt::entity storyStyle,
												  entt::entity block = entt::null);
ecs::CLayoutCharacterStyle resolveCharacterVisual(MEcs& ecs, entt::entity storyStyle);
void dressText(MEcs& ecs, ComposeContext& cx, ecs::CText& t,
			   const ecs::CLayoutParagraphStyle& style, float fontSizePage,
			   entt::entity defaultFont, entt::entity charStyle);
void fillStoryStyleNames(MEcs& ecs);
bool styleKeepWithNext(MEcs& ecs, entt::entity blockEnt);
bool styleKeepWithPrevious(MEcs& ecs, entt::entity blockEnt);

// ---- Masters stage (LayoutComposeMasters.cpp) ----

bool isMasterPage(MEcs& ecs, entt::entity e);
int folioNumber(const ecs::CPage& page);
int documentPageCount(MEcs& ecs);
void assignAppliedMasters(MEcs& ecs);

// ---- Wrap stage (LayoutComposeWrap.cpp) ----

std::string joinRuns(const ecs::CStoryParagraph& p);
float measurePiece(MEcs& ecs, ComposeContext& cx, TextMeasure* measure,
				   const ecs::CLayoutParagraphStyle& vis, float sizeLocal, entt::entity defaultFont,
				   entt::entity charStyle, const std::string& text);
/// One line position inside a region where items wrap: text `y` (baseline), the span `x`..`x + w`.
/// `cursor` is what the cursor holds when the line is placed (before a frame's first-line seat).
struct WrapSlot {
	float y = 0.f;
	float x = 0.f;
	float w = 0.f;
	float cursor = 0.f;
};

/**
 * @brief Line slots for the bound region, top to bottom, one per free interval of each band.
 * @details The single place that turns obstacles into line geometry: placement, the line
 * counter and the estimators all take their widths from here. Bands with no interval of
 * at least @p minSpan are skipped; an obstacle that ends the column stops the list.
 * Empty when nothing wraps the region.
 */
std::vector<WrapSlot> planWrapSlots(MEcs& ecs, ComposeContext& cx, const PlaceCtx& ctx,
									TextMeasure* measure, const ecs::CLayoutParagraphStyle& vis,
									float sizeLocal, float leadLocal, entt::entity defaultFont,
									float startY, bool firstLine, float minSpan);
void emitWrapped(MEcs& ecs, ComposeContext& cx, PlaceCtx& ctx, TextMeasure* measure,
				 const std::vector<ecs::StoryRun>& runsIn, const std::string& prefix,
				 ecs::CLayoutParagraphStyle vis, float sizeLocal, float leadLocal,
				 float indentLocal, entt::entity defaultFont, int& placed,
				 entt::entity storyBlock = entt::null);
int countWrappedLines(MEcs& ecs, ComposeContext& cx, TextMeasure* measure, float contentW,
					  const std::vector<ecs::StoryRun>& runsIn, const std::string& prefix,
					  const ecs::CLayoutParagraphStyle& vis, float sizeLocal, float indentLocal,
					  entt::entity defaultFont, const std::vector<WrapSlot>* slots = nullptr);
float estimateParagraphHeight(MEcs& ecs, ComposeContext& cx, TextMeasure* measure, float contentW,
							  const std::string& unit, const ecs::CStoryParagraph& para,
							  entt::entity block, entt::entity defaultFont, int listIndexHint,
							  const PlaceCtx* at = nullptr, float startY = 0.f);
float estimateSectionHeight(MEcs& ecs, ComposeContext& cx, TextMeasure* measure,
							const PlaceCtx& ctx, const std::string& unit,
							const std::vector<entt::entity>& blocks, size_t start,
							entt::entity defaultFont);

// ---- Place stage (LayoutComposePlace.cpp) ----

int nextLayerOrder(MEcs& ecs, entt::entity page);
void attachLayer(MEcs& ecs, ComposeContext& cx, entt::entity e, entt::entity page);
ecs::CLayoutGrid* documentGrid(MEcs& ecs);
float baselineIncrementPage(const ecs::CLayoutGrid& grid, const std::string& unit);
void ensureDefaultGrid(MEcs& ecs);
void snapCursorToBaseline(PlaceCtx& ctx, const ecs::CLayoutParagraphStyle& vis);
/// Where `snapCursorToBaseline` would put a baseline now at @p y.
float snappedBaselineY(const PlaceCtx& ctx, float y, const ecs::CLayoutParagraphStyle& vis);
entt::entity placeText(MEcs& ecs, ComposeContext& cx, entt::entity page, float x, float y,
					   const std::string& text, const ecs::CLayoutParagraphStyle& style,
					   float fontSizePage, entt::entity defaultFont, TextMeasure* measure,
					   entt::entity charStyle = entt::null, entt::entity storyBlock = entt::null,
					   const Pose2& pose = Pose2{}, float justifyTracking = 0.f);
entt::entity placeSwatch(MEcs& ecs, ComposeContext& cx, entt::entity page, float x, float y,
						 float w, float h, const glm::vec4& rgba,
						 entt::entity storyBlock = entt::null, entt::entity paint = entt::null,
						 const Pose2& pose = Pose2{});
entt::entity placeImage(MEcs& ecs, ComposeContext& cx, entt::entity page, float x, float y, float w,
						float h, const std::string& path, entt::entity storyBlock = entt::null,
						const Pose2& pose = Pose2{});
void placeImageBlock(MEcs& ecs, ComposeContext& cx, PlaceCtx& ctx, TextMeasure* measure,
					 const std::string& unit, const std::vector<entt::entity>& blocks, size_t bi,
					 entt::entity defaultFont, int listIndex, int& placed);
bool placeTableBlock(MEcs& ecs, ComposeContext& cx, PlaceCtx& ctx, TextMeasure* measure,
					 const std::string& unit, entt::entity block, entt::entity defaultFont,
					 int& placed);

} // namespace detail
} // namespace layout
} // namespace rigkit
