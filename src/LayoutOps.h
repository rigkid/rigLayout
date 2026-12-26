#pragma once

/**
 * @file
 * @brief Editor operations over layout / story components (no UI).
 */

#include <entt/entt.hpp>
#include <string>
#include <vector>

#include "CImageFit.h"
#include "CLayout.h"
#include "CPage.h"
#include "CPath.h"
#include "LayoutCompose.h"

namespace rigkit {

class MEcs;

namespace layout {

/**
 * @brief Resolved paragraph visuals, including local overrides on @p block.
 * @details @p block may be null. The style chain is `storyStyle`; a
 * `CParagraphOverride` on the paragraph replaces the fields it names.
 */
ecs::CLayoutParagraphStyle paragraphVisual(MEcs& ecs, entt::entity storyStyle,
										   entt::entity block = entt::null);

const ecs::CLayoutGrid* findLayoutGrid(MEcs& ecs);
void collectSnapTargets(MEcs& ecs, entt::entity page, std::vector<float>& xs,
						std::vector<float>& ys);
float snapScalar(float v, const std::vector<float>& targets, float radius);

/** @brief One ephemeral smart-guide line in page units (trim-local). */
struct SmartGuideLine {
	bool vertical = true;
	float pos = 0.f;
};

/** @brief Result of bounds-based smart snap for a proposed rect. */
struct SmartSnapResult {
	float dx = 0.f; ///< Add to proposed x (or move delta) so an edge/center hits.
	float dy = 0.f;
	std::vector<SmartGuideLine> lines;
};

/**
 * @brief Snap a proposed axis-aligned rect to page/margin centers and other items.
 * @details Targets: trim center, margin-box center, and L/C/R + T/C/B of other
 * page items (skips @p exclude, hidden/locked, guide/proof-tagged layers).
 * Returns translation corrections and the guide lines that fired.
 */
SmartSnapResult smartSnapRect(MEcs& ecs, entt::entity page, float x, float y, float w, float h,
							  float radius, entt::entity exclude);

/**
 * @brief Snap a single edge/center coordinate against smart-guide targets.
 * @param vertical True when @p v is an X (vertical guide); false for Y.
 * @param[out] lines Appended when a snap fires (at most one).
 */
float smartSnapScalar(MEcs& ecs, entt::entity page, float v, bool vertical, float radius,
					  entt::entity exclude, std::vector<SmartGuideLine>* lines = nullptr);

entt::entity createTextFrame(MEcs& ecs, entt::entity page, float x, float y, float w, float h,
							 float fontSize, entt::entity documentLayer);
void ensureFrameOnChain(MEcs& ecs, entt::entity frame);
/**
 * @brief Chain entity that lists @p frame, or `entt::null`.
 * @details Previous/next frames are this chain's `frames` array, not fields on the frame.
 */
entt::entity frameChainOf(MEcs& ecs, entt::entity frame);
/** @brief Frame before @p frame on its chain, or `entt::null`. */
entt::entity prevFrameOnChain(MEcs& ecs, entt::entity frame);
/** @brief Frame after @p frame on its chain, or `entt::null`. */
entt::entity nextFrameOnChain(MEcs& ecs, entt::entity frame);
/**
 * @brief Insert @p to immediately after @p from on @p from's story chain (creates the chain).
 * @details Marks the chain fixed so compose will not invent pages for overflow.
 */
void linkFramesOnChain(MEcs& ecs, entt::entity from, entt::entity to);
/**
 * @brief Insert @p frame immediately before @p before on @p before's story chain.
 * @details Unlinks @p frame from every chain first. Marks the chain fixed.
 */
void insertFrameBeforeOnChain(MEcs& ecs, entt::entity before, entt::entity frame);
/**
 * @brief Unthread after @p frame: later frames leave onto a new chain and story.
 * @details Blocks whose first composed ink is on a tail frame move to the new
 * story. A paragraph that started on a head frame stays on the original story;
 * leftover continuation may overset. Does not recompose.
 * @return The new chain, or `entt::null` when @p frame has no following frame.
 */
entt::entity breakFrameChainAfter(MEcs& ecs, entt::entity frame);

/**
 * @brief Margin-box text frame on @p page, linked after @p from on its story chain.
 * @return The new frame, or null on bad input.
 */
entt::entity placeThreadedFrameOnPage(MEcs& ecs, entt::entity from, entt::entity page,
									  entt::entity documentLayer = entt::null);

/**
 * @brief InDesign place-gun fill: thread frames for overset text.
 * @param addPages true = Shift (add pages until the story fits); false = Shift+Alt
 *                 (existing document pages only).
 * @return Last frame placed; null when nothing was added.
 */
entt::entity autoflowThreadedFrames(MEcs& ecs, entt::entity from, bool addPages,
									const ComposeOptions& opts,
									entt::entity documentLayer = entt::null);

/** @brief True when @p frame is the last frame of an overset chain. */
bool frameChainOverset(MEcs& ecs, entt::entity frame);

void beginSectionOnPage(MEcs& ecs, entt::entity page, const std::string& name, int style,
						int startAt, const std::string& prefix, int startSide = 0);
/**
 * @brief Assign @p master to pages in [fromIdx, toIdx] (0-based document indices).
 * @details Pass `entt::null` for explicit [None] — no master chrome; stamps clear
 * on the next `instantiateMasters`. Re-apply clears local overrides on the range.
 */
void applyMasterToPageRange(MEcs& ecs, entt::entity master, int fromIdx, int toIdx);

/** @brief Destroy overridden master items on @p page (before restamp). */
void clearMasterOverridesOnPage(MEcs& ecs, entt::entity page);

/**
 * @brief InDesign Ctrl+Shift+click: detach a regenerable stamp into an authored override.
 * @return false when @p stamp is not a master stamp.
 */
bool overrideMasterStamp(MEcs& ecs, entt::entity stamp);

/** @brief True for regenerable bake+master-item stamps (not overrides). */
bool isRegenerableMasterStamp(MEcs& ecs, entt::entity e);
entt::entity firstStoryFlow(MEcs& ecs);
entt::entity insertStoryTable(MEcs& ecs, int rows, int cols, int headerRows,
							  entt::entity afterBlock, entt::entity page);

void applyFacingMargins(ecs::CPage& page, float top, float outside, float bottom, float inside,
						bool verso);
void readFacingMargins(const ecs::CPage& page, bool verso, float& top, float& outside,
					   float& bottom, float& inside);

/**
 * @brief Document facing preference: @p enabled and @p binding (0 left, 1 right).
 * @details Absent `CLayoutFacing` → enabled false, left binding (singles).
 */
void documentFacing(MEcs& ecs, bool& enabled, int& binding);

/**
 * @brief Document facing start side: 1 recto (default), 2 verso.
 * @details Absent facing → 1 (recto).
 */
int documentFacingStartSide(MEcs& ecs);

/**
 * @brief Partition document pages into spread runs (same rules as `spreadPages`).
 * @details Facing off → one page per run. `allPagesSpread` → one run of every page.
 * Otherwise: honour `CPage::keepWithNext` chains, then pair by `startSide`.
 */
std::vector<std::vector<entt::entity>> documentSpreads(MEcs& ecs);

/**
 * @brief Ordered pages of the spread that contains @p page (left→right under left binding).
 * @details Default when facing is on: follows `startSide` and `keepWithNext`. Length may
 * be one or more. Facing off → `{page}`. Unknown / non-page → empty.
 */
std::vector<entt::entity> spreadPages(MEcs& ecs, entt::entity page);

/**
 * @brief True when @p page is a verso leaf under current facing (left binding: left leaf).
 * @details Facing off → folio parity (even = verso). Singleton follows `startSide`.
 */
bool pageIsVersoLeaf(MEcs& ecs, entt::entity page);

/**
 * @brief Place board page transforms for Spread layout: 0 X-gap within a run.
 * @details Registered as the `rig::` spread board layout hook from pack setup.
 */
void applySpreadBoardLayout(MEcs& ecs);

/**
 * @brief Page @p delta steps along the default spread from @p page (−1 previous, +1 next).
 * @return `entt::null` when there is no neighbour at that step.
 */
entt::entity spreadNeighbour(MEcs& ecs, entt::entity page, int delta = 1);

/**
 * @brief X origin of @p page in spread space (first spread page at 0; sum of prior widths).
 * @details Works for any length of @p spread. Returns 0 when @p page is not in the list.
 */
float spreadPageOffsetX(MEcs& ecs, const std::vector<entt::entity>& spread, entt::entity page);

/**
 * @brief Axis-aligned footprint of @p item in its parent page's local units (x, y, w, h).
 * @details Same box as `framePageBounds`. Spanning art that crosses gutters keeps this
 * parent-local box; hosts map it onto other spread pages with `spreadPageOffsetX`.
 */
bool itemFootprint(MEcs& ecs, entt::entity item, float& x, float& y, float& w, float& h);

/**
 * @brief True when @p item on @p parent intersects @p target trim+bleed in spread space.
 * @details Shared by the page reader and PDF emit so a gutter-crossing frame paints on
 * the same leaves in both walkers.
 */
bool itemFootprintCrossesPage(MEcs& ecs, entt::entity item, entt::entity parent,
							  entt::entity target, const std::vector<entt::entity>& spread);

/**
 * @brief One entry in a page's paint list: own item or borrowed from a facing neighbour.
 * @details `shiftX` maps parent-local X onto the target page as `x - shiftX`
 * (same convention the reader and PDF emitter already share).
 */
struct SpreadPaintItem {
	entt::entity entity{entt::null};
	entt::entity parent{entt::null};
	float shiftX = 0.f;
};

/**
 * @brief Ordered paint list for @p page: own `pageLayerStack` plus borrowed footprints.
 * @details Screen and PDF walk this once. Callers still apply host filters (hidden,
 * omit-by-tag, skip guides when borrowed). `frontFirst` matches `pageLayerStack`.
 */
std::vector<SpreadPaintItem> spreadPaintsForPage(MEcs& ecs, entt::entity page, bool frontFirst);

/** @brief Copy object styles onto CDrawStyle (and overprint paints) so page and PDF match. */
void bakeObjectStyles(MEcs& ecs);
/** @brief Point a shape at an object style and bake it. False when @p object is not a shape. */
bool assignObjectStyle(MEcs& ecs, entt::entity object, entt::entity style);
/** @brief Drop the style link. The baked fill and stroke stay on the shape. */
void clearObjectStyle(MEcs& ecs, entt::entity object);

/**
 * @brief True when the entity is an image frame.
 * @details Rectangle or non-empty path geometry plus a non-empty image `CAssetRef`.
 */
bool isImageFrame(MEcs& ecs, entt::entity e);

/**
 * @brief Axis-aligned local bounds of @p path command endpoints.
 * @return False when the path has no usable points or the box is empty.
 */
bool pathLocalBounds(const ecs::CPath& path, float& x, float& y, float& w, float& h);

/**
 * @brief Convert a rectangle image frame to a closed 4-point local `CPath`.
 * @details Removes `CRectangle`. No-op when already a path frame. Returns false when
 * @p e is not an image frame.
 */
bool ensureImageFramePath(MEcs& ecs, entt::entity e);

/** @brief Ensure `CImageFit` and set the CSS object-fit mode. */
void setImageFit(MEcs& ecs, entt::entity e, ecs::CImageFit::Fit fit);

/** @brief Centre content in the frame (position 0.5 / 0.5, zero offsets). */
void centerImageContent(MEcs& ecs, entt::entity e);

/**
 * @brief Resize the frame geometry to the current content size at 72 ppi.
 * @details Leaves fit as `none` so the texture fills the new frame without letterboxing.
 * Scales a path frame's vertices about the local origin when the frame has no rectangle.
 */
void fitFrameToImageContent(MEcs& ecs, entt::entity e, float imagePxW, float imagePxH,
							float pxPerLocal);

/**
 * @brief Size @p frame to the page trim plus bleed and move it so it covers that box.
 * @details Writes rectangle or closed-path contour and the origin (transform position when
 * the frame has one) in page units, and clears rotation. Does not change image fit, and
 * does not account for the inside edge of a facing spread. No-op when @p frame has neither
 * rectangle nor path, or @p page is not a page.
 */
void fillFrameToBleed(MEcs& ecs, entt::entity frame, entt::entity page);

/** @brief Non-master document pages sorted by `CPage::index`. */
std::vector<entt::entity> documentPagesSorted(MEcs& ecs);

/**
 * @brief Printed folio for a page: positive integer `name`, else `index + 1`.
 */
int documentPageFolio(const ecs::CPage& page);

/**
 * @brief Insert a blank document page at @p atIndex (0-based among document pages).
 * @details Bumps later indices and auto folio names; flips facing margins on parity
 * change. @p shell supplies trim/bleed/margins (index/name overwritten). Optional
 * @p appliedMaster attaches `CLayoutAppliedMaster` when non-null.
 */
entt::entity insertBlankDocumentPage(MEcs& ecs, int atIndex, const ecs::CPage& shell,
									 entt::entity appliedMaster = entt::null);

/**
 * @brief Destroy @p page and its non-bake children (master stamps stay regenerable).
 */
void destroyDocumentPage(MEcs& ecs, entt::entity page);

/**
 * @brief Reparent authored (non-bake) children of @p page onto a `CTransient` hold.
 * @details Used so Delete Page undo can restore items. Returns `entt::null` when
 * the page had nothing to park. The hold is skipped by project save.
 */
entt::entity parkAuthoredPageItems(MEcs& ecs, entt::entity page);

/**
 * @brief Move every child of @p hold onto @p page and destroy the hold entity.
 */
void restoreParkedPageItems(MEcs& ecs, entt::entity hold, entt::entity page);

/**
 * @brief Delete document pages by sorted index; renumbers survivors.
 * @return Number of pages removed.
 */
int deleteDocumentPages(MEcs& ecs, const std::vector<int>& indices);

/**
 * @brief Deep-copy page @p srcIndex to @p destIndex (blank insert + item clone).
 * @details Skips bake/master-stamp children; call `instantiateMasters` after.
 */
entt::entity duplicateDocumentPage(MEcs& ecs, int srcIndex, int destIndex);

/**
 * @brief Copy one page item onto the same page, in front of the original.
 * @details Copies geometry, style, text, image link, and layer. Skips master
 * stamps and composed bakes. The copy is not selected and not in a frame chain.
 * @return The new entity, or `entt::null` when @p src cannot be copied.
 */
entt::entity duplicatePageItem(MEcs& ecs, entt::entity src);

/**
 * @brief Duplicate @p src and every authored item on it, stacked above @p src.
 * @return The new layer, or entt::null.
 */
entt::entity duplicateDocumentLayer(MEcs& ecs, entt::entity src);

/**
 * @brief Move one document page from @p fromIndex to @p toIndex (0-based).
 */
void moveDocumentPage(MEcs& ecs, int fromIndex, int toIndex);

// ---- Frames, guides, images, relink, merge (model only; apps own undo and selection) ----

/** @brief The `CPage` that owns @p e (walks `CRelationship` parents), or `entt::null`. */
entt::entity pageOf(MEcs& ecs, entt::entity e);

/**
 * @brief Frame box in page units as (x, y, w, h).
 * @return False when the entity has no rectangle, ellipse, or path box.
 */
bool framePageBounds(MEcs& ecs, entt::entity e, float& x, float& y, float& w, float& h);

/** @brief Remove @p e from every `CLayoutFrameChain` (call before destroying a frame). */
void unlinkFrameFromChains(MEcs& ecs, entt::entity e);

/** @brief Unlink @p e from its chains, then destroy it. Safe on a dead entity. */
void destroyPlacedFrame(MEcs& ecs, entt::entity e);

/** @brief Add a ruler guide to @p page on @p documentLayer's page layer. */
entt::entity createGuide(MEcs& ecs, entt::entity page, bool vertical, float position,
						 entt::entity documentLayer);

/** @brief Lower-case extensions (with dot) a placed image may have. */
const std::vector<std::string>& placeableImageExtensions();
bool isPlaceableImagePath(const std::string& path);
/** @brief Sort by file name, reading digit runs as numbers (img2 before img10). */
void sortImagePathsByName(std::vector<std::string>& paths);

/** @brief Resolve an image link against the open project folders; empty when none is set. */
std::string resolvePlacedImagePath(MEcs& ecs, const std::string& path);

/** @brief Frame size for dropping @p path on @p page: margin width, aspect from the file.
 *  @details Reads the file header on each call. */
void imageFrameSize(const ecs::CPage& page, const std::string& path, float& w, float& h);

/** @brief Image frame on @p page at (x, y) in page units, fit `contain`. Null on bad input. */
entt::entity createImageFrame(MEcs& ecs, entt::entity page, float x, float y, float w, float h,
							  const std::string& path, entt::entity documentLayer);

/**
 * @brief Polygon (or path) image frame from @p path geometry.
 * @details Normalizes the path so its local min sits at (0,0) and places that origin at the
 * previous local min in page space via `CTransform`. Empty @p assetPath creates a closed
 * empty frame (path + light stroke) ready for Place / drop.
 */
entt::entity createImageFrameFromPath(MEcs& ecs, entt::entity page, ecs::CPath path,
									  const std::string& assetPath, entt::entity documentLayer);

/** @brief Image frame centred on (px, py), sized by `imageFrameSize` and kept on the page. */
entt::entity createImageFrameAtPoint(MEcs& ecs, entt::entity page, float px, float py,
									 const std::string& path, entt::entity documentLayer);

/** @brief One image per page for a batch placement. */
struct PageFillSlot {
	entt::entity page{entt::null};
	std::string path;
};

/** @brief Image frame that covers trim plus bleed, content filling it (CSS cover). */
entt::entity createPageFillFrame(MEcs& ecs, const PageFillSlot& slot, entt::entity documentLayer);

/**
 * @brief Pair name-sorted @p paths with document pages from @p firstPageIndex.
 * @param leftOver Receives the count of paths with no page left.
 */
std::vector<PageFillSlot> planPageFillSlots(MEcs& ecs, std::vector<std::string> paths,
											int firstPageIndex, int* leftOver);

/**
 * @brief Pair name-sorted @p paths with `documentSpreads` runs from @p firstPageIndex.
 * @details Starts at the run that contains that page (recto or verso). Each slot's
 * `page` is the left leaf of a run of two or more; singleton leaves are skipped.
 * @p leftOver receives paths with no run left.
 */
std::vector<PageFillSlot> planSpreadFillSlots(MEcs& ecs, std::vector<std::string> paths,
											  int firstPageIndex, int* leftOver);

/**
 * @brief Full-bleed image across the spread that contains @p slot.page (one spanning frame).
 * @details Parented to the left leaf; covers every leaf's trim plus outer bleeds; fit cover.
 */
entt::entity createSpreadFillFrame(MEcs& ecs, const PageFillSlot& slot, entt::entity documentLayer);

/**
 * @brief Full-bleed image across every leaf of the spread that contains @p slot.page.
 * @details Cover wrap (Back|Spine|Front) and longer allPagesSpread runs. Parented to the
 * left-most leaf; width sums trims plus outer bleeds.
 */
entt::entity createCoverFillFrame(MEcs& ecs, const PageFillSlot& slot, entt::entity documentLayer);

/** @brief True when the document is a cover wrap (allPagesSpread with 3+ leaves). */
bool isCoverSpreadDocument(MEcs& ecs);

/**
 * @brief One slot for the first path on the cover's left-most page; extras in @p leftOver.
 */
std::vector<PageFillSlot> planCoverFillSlots(MEcs& ecs, std::vector<std::string> paths,
											 int* leftOver);

/**
 * @brief Vertical gutter keep-out guides on each leaf of every facing pair.
 * @details Default keep-out is 0.375 in (converted to the page unit). Guides live on a
 * document layer tagged `guide`. Idempotent when guides already sit at those positions.
 */
void ensureGutterKeepOutGuides(MEcs& ecs, float keepOutInches = 0.375f);

/**
 * @brief True when a text frame's footprint enters the gutter keep-out on a facing spread.
 * @details Uses the same default keep-out as `ensureGutterKeepOutGuides` when @p keepOutInches
 * is negative.
 */
bool textFrameInGutterKeepOut(MEcs& ecs, entt::entity frame, float keepOutInches = -1.f);

/** @brief Page length unit for @p e (walks to `CPage`, then `CProject::defaultUnit`). */
std::string pageUnitOf(MEcs& ecs, entt::entity e);

/** @brief Layout pixels per page-local unit for the page that owns @p e. */
float imagePxPerLocal(MEcs& ecs, entt::entity e);

/** @brief Effective ppi of the placed image in @p e (the lower of x and y).
 *  @details Pixel size is kept on the frame for that resolved path. A new path reads the file
 *  again. The same path is not watched for edits on disk. */
bool imageFrameEffectivePpi(MEcs& ecs, entt::entity e, float& ppi, int* pixelWidth = nullptr);

/** @brief Print-resolution bands. */
enum class ImagePpiGrade { Ok, Warn, Error };
ImagePpiGrade gradeImagePpi(float ppi);

/** @brief True when the link is empty or the file does not exist. */
bool imageLinkMissing(MEcs& ecs, const std::string& path);

/** @brief Where the content sits inside the frame. Uses the pixel size kept on the frame. */
bool imageContentPlacement(MEcs& ecs, entt::entity e, ecs::ImageContentPlacement& out);

/** @brief Point image @p e at @p path. False when it has no `CAssetRef`. */
bool setImageLinkPath(MEcs& ecs, entt::entity e, const std::string& path);

/** @brief One changed link. */
struct ImageRelink {
	entt::entity e{entt::null};
	std::string before;
	std::string after;
};

/** @brief Apply (entity, new path) pairs; returns the links that actually changed. */
std::vector<ImageRelink> relinkImageFrames(
	MEcs& ecs, const std::vector<std::pair<entt::entity, std::string>>& assignments);

/** @brief Match missing image links to same-named files under @p folder. Changes nothing. */
std::vector<std::pair<entt::entity, std::string>> planRelinkFromFolder(MEcs& ecs,
																	   const std::string& folder);

/** @brief True for a story text frame or a rectangle carrying `CText`. */
bool isTextFrameEntity(MEcs& ecs, entt::entity e);

/**
 * @brief Composed ink (`CLayoutBake`) that belongs to @p frame.
 * @details Prefers `CLayoutBake::frame`. When that is unset (legacy compose),
 * falls back to bake runs whose midpoint sits in the frame's page box.
 */
std::vector<entt::entity> collectTextFrameInk(MEcs& ecs, entt::entity frame);

/** @brief Translate collected bake ink by page units (transform only). */
void translateTextFrameInk(MEcs& ecs, const std::vector<entt::entity>& ink, float dx, float dy);

/** @brief What a text frame merge will do. */
struct TextFrameMergePlan {
	entt::entity keep{entt::null};
	std::vector<entt::entity> drop;
	std::string beforeText;
	std::string mergedText;
};

/**
 * @brief Order @p frames by page then reading position and plan folding them into the first.
 * @return False when fewer than two are text frames. Changes nothing.
 */
bool planTextFrameMerge(MEcs& ecs, std::vector<entt::entity> frames, TextFrameMergePlan& out);

/** @brief Write the merged text into `keep` and destroy `drop` (unlinking chains). */
void applyTextFrameMerge(MEcs& ecs, const TextFrameMergePlan& plan);

} // namespace layout
} // namespace rigkit
