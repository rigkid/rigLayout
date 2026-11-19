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

namespace rigkit {

class MEcs;

namespace layout {

const ecs::CLayoutGrid* findLayoutGrid(MEcs& ecs);
void collectSnapTargets(MEcs& ecs, entt::entity page, std::vector<float>& xs,
						std::vector<float>& ys);
float snapScalar(float v, const std::vector<float>& targets, float radius);

entt::entity createTextFrame(MEcs& ecs, entt::entity page, float x, float y, float w, float h,
							 float fontSize, entt::entity documentLayer);
void ensureFrameOnChain(MEcs& ecs, entt::entity frame);
void linkFramesOnChain(MEcs& ecs, entt::entity from, entt::entity to);

void beginSectionOnPage(MEcs& ecs, entt::entity page, const std::string& name, int style,
						int startAt, const std::string& prefix, int startSide = 0);
/**
 * @brief Assign @p master to pages in [fromIdx, toIdx] (0-based document indices).
 * @details Pass `entt::null` for explicit [None] — no master chrome; stamps clear
 * on the next `instantiateMasters`.
 */
void applyMasterToPageRange(MEcs& ecs, entt::entity master, int fromIdx, int toIdx);
entt::entity firstStoryFlow(MEcs& ecs);
entt::entity insertStoryTable(MEcs& ecs, int rows, int cols, int headerRows,
							  entt::entity afterBlock, entt::entity page);

void applyFacingMargins(ecs::CPage& page, float top, float outside, float bottom, float inside,
						bool verso);
void readFacingMargins(const ecs::CPage& page, bool verso, float& top, float& outside,
					   float& bottom, float& inside);

/** @brief Copy object styles onto CDrawStyle (and overprint paints) so page and PDF match. */
void bakeObjectStyles(MEcs& ecs);
/** @brief Point a shape at an object style and bake it. False when @p object is not a shape. */
bool assignObjectStyle(MEcs& ecs, entt::entity object, entt::entity style);
/** @brief Drop the style link. The baked fill and stroke stay on the shape. */
void clearObjectStyle(MEcs& ecs, entt::entity object);

/** @brief True when the entity is an image frame (rectangle + image asset). */
bool isImageFrame(MEcs& ecs, entt::entity e);

/** @brief Ensure `CImageFit` and set the CSS object-fit mode. */
void setImageFit(MEcs& ecs, entt::entity e, ecs::CImageFit::Fit fit);

/** @brief Centre content in the frame (position 0.5 / 0.5, zero offsets). */
void centerImageContent(MEcs& ecs, entt::entity e);

/**
 * @brief Resize the frame rectangle to the current content size at 72 ppi.
 * @details Leaves fit as `none` so the texture fills the new frame without letterboxing.
 */
void fitFrameToImageContent(MEcs& ecs, entt::entity e, float imagePxW, float imagePxH,
							float pxPerLocal);

/**
 * @brief Size @p frame to the page trim plus bleed and move it so it covers that box.
 * @details Writes `CRectangle` width / height and the origin (transform position when the
 * frame has one, else the rectangle x / y) in page units, and clears rotation. Does not
 * change image fit, and does not account for the inside edge of a facing spread. No-op when
 * @p frame has no rectangle or @p page is not a page.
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
 * @brief Move one document page from @p fromIndex to @p toIndex (0-based).
 */
void moveDocumentPage(MEcs& ecs, int fromIndex, int toIndex);

} // namespace layout
} // namespace rigkit
