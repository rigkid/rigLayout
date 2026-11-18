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
void collectSnapTargets(MEcs& ecs, entt::entity page, std::vector<float>& xs, std::vector<float>& ys);
float snapScalar(float v, const std::vector<float>& targets, float radius);

entt::entity createTextFrame(MEcs& ecs, entt::entity page, float x, float y, float w, float h,
							 float fontSize, entt::entity documentLayer);
void ensureFrameOnChain(MEcs& ecs, entt::entity frame);
void linkFramesOnChain(MEcs& ecs, entt::entity from, entt::entity to);

void beginSectionOnPage(MEcs& ecs, entt::entity page, const std::string& name, int style,
						int startAt, const std::string& prefix, int startSide = 0);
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

} // namespace layout
} // namespace rigkit
