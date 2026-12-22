#include "LayoutCompose.h"
#include "LayoutComposeInternal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

#include "ecs/MEcs.h"
#include "CAssetRef.h"
#include "CColor.h"
#include "CDrawStyle.h"
#include "CImageFit.h"
#include "CLayer.h"
#include "CLayout.h"
#include "CRectangle.h"
#include "CRelationship.h"
#include "CStory.h"
#include "CText.h"
#include "CTransform.h"
#include "LayoutLayers.h"
#include "LayoutMeasure.h"

namespace rigkit {
namespace layout {
namespace {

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

} // namespace

namespace detail {

void Pose2::apply(ecs::CTransform& xf, float x, float y) const {
	const auto p = map(x, y);
	xf.position = {p.x, p.y, 0.f};
	if (std::abs(rot.x) + std::abs(rot.y) + std::abs(rot.z) > 1e-7f) {
		xf.setRotationQuat(rot);
	}
}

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

float snappedBaselineY(const PlaceCtx& ctx, float y, const ecs::CLayoutParagraphStyle& vis) {
	if (!vis.alignToBaselineGrid) {
		return y;
	}
	auto* grid = documentGrid(*ctx.ecs);
	if (!grid || !grid->baselineEnabled || grid->baselineIncrement <= 1e-4f) {
		return y;
	}
	const float inc = baselineIncrementPage(*grid, ctx.spec.unit);
	const float start =
		ctx.spec.marginTop +
		(ctx.spec.unit == "in"
			 ? grid->baselineStart / 72.f
			 : (ctx.spec.unit == "mm" ? grid->baselineStart * 25.4f / 72.f : grid->baselineStart));
	if (y <= start) {
		return start;
	}
	const float k = std::ceil((y - start) / inc - 1e-4f);
	return start + k * inc;
}

void snapCursorToBaseline(PlaceCtx& ctx, const ecs::CLayoutParagraphStyle& vis) {
	ctx.cursorY = snappedBaselineY(ctx, ctx.cursorY, vis);
}

const WrapObstacles* ComposeContext::wrapFor(MEcs& ecs, entt::entity frame,
											 const glm::mat4& toPage) {
	auto it = wrapCache.find(frame);
	if (it == wrapCache.end()) {
		it = wrapCache.emplace(frame, WrapObstacles::forFrame(ecs, frame, toPage)).first;
	}
	return it->second.empty() ? nullptr : &it->second;
}

void PlaceCtx::bindPageBox() {
	cursorX = spec.marginLeft;
	cursorY = spec.marginTop;
	contentW = spec.width - spec.marginLeft - spec.marginRight;
	contentBottom = spec.height - spec.marginBottom;
	pose = Pose2{};
	wrap = nullptr;
	holdBaseline = false;
	if (cx) {
		cx->bakeFrame = entt::null;
	}
}

void PlaceCtx::bind(entt::entity e) {
	page = e;
	spec = ecs->getComponent<ecs::CPage>(e);
	usingFrames = false;
	bindPageBox();
}

// Chains can thread frames across pages. Track the active frame's page so
// baked items parent to the sheet they sit on - not the flow's start page.
void PlaceCtx::rebindPageFrom(entt::entity frame) {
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

void PlaceCtx::bindColumn() {
	const float innerW = std::max(0.f, frameW - insetL - insetR);
	const float gutters = columnGutter * static_cast<float>(std::max(0, columnCount - 1));
	const float colW = std::max(0.001f, (innerW - gutters) / static_cast<float>(columnCount));
	cursorX = frameX + insetL + (colW + columnGutter) * static_cast<float>(columnIndex);
	cursorY = frameY + insetT;
	topSeated = false;
	contentW = colW;
	contentBottom = frameY + frameH - insetB;
}

bool PlaceCtx::applyFrame(entt::entity f) {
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
	holdBaseline = false;
	wrap = cx->wrapFor(*ecs, f, pose.toPage);
	bindColumn();
	return true;
}

bool PlaceCtx::bindChain(entt::entity flow) {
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

entt::entity PlaceCtx::stampMasterFrames(entt::entity ontoPage) {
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

void PlaceCtx::markOverset() {
	overflows = 500;
	overset = true;
}

void PlaceCtx::overflow() {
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

void PlaceCtx::advancePage() {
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

void PlaceCtx::advanceToSide(bool wantOdd) {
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

entt::entity placeText(MEcs& ecs, ComposeContext& cx, entt::entity page, float x, float y,
					   const std::string& text, const ecs::CLayoutParagraphStyle& style,
					   float fontSizePage, entt::entity defaultFont, TextMeasure* measure,
					   entt::entity charStyle, entt::entity storyBlock, const Pose2& pose,
					   float justifyTracking) {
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
						 float w, float h, const glm::vec4& rgba, entt::entity storyBlock,
						 entt::entity paint, const Pose2& pose) {
	auto e = ecs.createEntity("bake-swatch");
	ecs::CRectangle rect;
	rect.x = 0.f;
	rect.y = 0.f;
	rect.width = w;
	rect.height = h;
	ecs.addComponent(e, rect);
	ecs::CDrawStyle style;
	style.setFillColor(rgba.r, rgba.g, rgba.b, rgba.a);
	// Fill only - default strokeWidth is 1 page unit (1in / 1mm), which PDF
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
						float h, const std::string& path, entt::entity storyBlock,
						const Pose2& pose) {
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

void placeImageBlock(MEcs& ecs, ComposeContext& cx, PlaceCtx& ctx, TextMeasure* measure,
					 const std::string& unit, const std::vector<entt::entity>& blocks, size_t bi,
					 entt::entity defaultFont, int listIndex, int& placed) {
	const auto block = blocks[bi];
	const auto& img = ecs.getComponent<ecs::CStoryImage>(block);
	if (img.path.empty()) {
		return;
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
	if (bi + 1 < blocks.size() && styleKeepWithPrevious(ecs, blocks[bi + 1])) {
		captionNeed =
			estimateParagraphHeight(ecs, cx, measure, ctx.contentW, unit,
									ecs.getComponent<ecs::CStoryParagraph>(blocks[bi + 1]),
									blocks[bi + 1], defaultFont, listIndex + 1, &ctx,
									ctx.cursorY + h + gap);
	}
	if (ctx.full(h + gap + captionNeed)) {
		ctx.overflow();
	}
	placeImage(ecs, cx, ctx.page, ctx.cursorX, ctx.cursorY, w, h, img.path, block, ctx.pose);
	ctx.cursorY += h + gap;
	++placed;
}

bool placeTableBlock(MEcs& ecs, ComposeContext& cx, PlaceCtx& ctx, TextMeasure* measure,
					 const std::string& unit, entt::entity block, entt::entity defaultFont,
					 int& placed) {
	const auto& table = ecs.getComponent<ecs::CStoryTable>(block);
	const int cols = std::max(1, table.columnCount);
	std::vector<float> colWs(static_cast<size_t>(cols), ctx.contentW / static_cast<float>(cols));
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
				colWs[static_cast<size_t>(i)] = colWs[static_cast<size_t>(i)] / sum * ctx.contentW;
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
	if (table.style != entt::null && ecs.hasComponent<ecs::CLayoutTableStyle>(table.style)) {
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
	std::vector<std::vector<const ecs::StoryCell*>> byRow(static_cast<size_t>(maxRow + 1));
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
				const auto vis =
					resolveParagraphVisual(ecs, ecs.getComponent<ecs::CStoryParagraph>(b).style);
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
	const float inset =
		(tableStyle.cellInset > 0.f)
			? (unit == "mm" ? tableStyle.cellInset * 25.4f / 72.f : tableStyle.cellInset / 72.f)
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
		const auto face = header && cx.boldFont != entt::null ? cx.boldFont : defaultFont;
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
			emitWrapped(ecs, cx, box, measure, runs, "", wrapStyle, wrapSize, wrapLead, 0.f, face,
						placedDummy, entt::null);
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
				const std::string text = joinRuns(ecs.getComponent<ecs::CStoryParagraph>(b));
				if (!numericCell(text)) {
					continue;
				}
				const float w = measurePiece(ecs, cx, measure, cellStyle, sizeLocal, defaultFont,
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
			lineCount = std::max(lineCount, static_cast<int>(cellLines(*cell, row).size()));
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
				placeSwatch(ecs, cx, ctx.page, x, y0, cellW, h, fill, block, fillPaint, ctx.pose);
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
					placeSwatch(ecs, cx, ctx.page, x, cy, chip, chip, rgba, block, ch.paint,
								ctx.pose);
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
			const auto face = header && cx.boldFont != entt::null ? cx.boldFont : defaultFont;
			bool authoredAlign = false;
			const int align = cellAlign(*cell, authoredAlign);
			// CText y is the baseline in PDF emit: center the wrapped
			// block of lines inside the row band.
			float textY =
				y0 +
				(h - (static_cast<float>(lines.size()) - 1.f) * rowLead + rowSize * 0.7f) * 0.5f;
			for (const auto& line : lines) {
				if (!line.empty()) {
					float tx = x;
					if (!chips && authoredAlign) {
						const float w =
							measurePiece(ecs, cx, measure, style, rowSize, face, entt::null, line);
						if (align == 1) {
							tx = colLeft(cell->column) + std::max(inset, (cellW - w) * 0.5f);
						} else if (align == 2) {
							tx = colLeft(cell->column) + std::max(inset, cellW - inset - w);
						}
					} else if (header && !chips) {
						const float w =
							measurePiece(ecs, cx, measure, style, rowSize, face, entt::null, line);
						tx = colLeft(cell->column) + std::max(inset, (cellW - w) * 0.5f);
					} else if (!header && !chips && numericCell(line)) {
						const float prefixW = measurePiece(ecs, cx, measure, style, rowSize, face,
														   entt::null, decimalPrefix(line));
						const float dec =
							cell->column >= 0 && cell->column < static_cast<int>(colDecimal.size())
								? colDecimal[static_cast<size_t>(cell->column)]
								: prefixW;
						tx = colLeft(cell->column) + inset + std::max(0.f, dec - prefixW);
					}
					placeText(ecs, cx, ctx.page, tx, textY, line, style, rowSize, face, measure,
							  entt::null, block, ctx.pose);
					++placed;
				} else if (!chips) {
					placeText(ecs, cx, ctx.page, x, textY, " ", style, rowSize, face, measure,
							  entt::null, block, ctx.pose);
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
			return false;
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
	return true;
}

} // namespace detail
} // namespace layout
} // namespace rigkit
