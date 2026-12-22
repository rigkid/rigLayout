#include "LayoutCompose.h"

#include <algorithm>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

#include "ecs/MEcs.h"
#include "CLayout.h"
#include "CRelationship.h"
#include "CStory.h"
#include "LayoutComposeInternal.h"
#include "LayoutHyphen.h"
#include "LayoutLayers.h"
#include "LayoutMeasure.h"
#include "LayoutOps.h"

namespace rigkit {
namespace layout {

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
	detail::ensureDefaultGrid(ecs);
	ensureDocumentLayers(ecs);
	detail::ComposeContext cx;
	cx.bakeLayer = defaultTextLayer(ecs);
	const auto defaultFont = ensureFontAsset(ecs, opts.defaultFontPath);
	cx.boldFont = ensureFontAsset(ecs, opts.boldFontPath);
	cx.italicFont = ensureFontAsset(ecs, opts.italicFontPath);
	cx.boldItalicFont = ensureFontAsset(ecs, opts.boldItalicFontPath);
	TextMeasure measure(opts.packetRoot);
	int placed = 0;

	// Hyphenation patterns load for this compose and die with it.
	Hyphenator hyphenator;
	{
		const std::string dic =
			opts.hyphenationDic.empty() ? "data/hyph/hyph_en_US.dic" : opts.hyphenationDic;
		if (hyphenator.load(dic)) {
			spdlog::debug("[rigLayout] hyphenation patterns: {}", dic);
		}
		cx.hyphen = hyphenator.ready() ? &hyphenator : nullptr;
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
			detail::isMasterPage(ecs, rel.parent)) {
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
				!detail::isMasterPage(ecs, parent)) {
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

	detail::PlaceCtx ctx;
	ctx.ecs = &ecs;
	ctx.cx = &cx;

	for (const auto& job : jobs) {
		cx.bakeLayer = defaultTextLayer(ecs);
		cx.bakeOrder = -1;
		ctx.bind(job.page);
		ctx.bindChain(job.flow);
		const std::string unit = ctx.spec.unit.empty() ? "in" : ctx.spec.unit;
		int listIndex = 0;
		if (!ctx.usingFrames) {
			const std::string pageName = detail::lower(ctx.spec.name);
			if (ctx.spec.index == 0 || pageName.find("cover") != std::string::npos) {
				const float need = detail::estimateSectionHeight(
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
				auto vis = detail::resolveParagraphVisual(ecs, para.style, block);
				float sizeLocal = vis.fontSize;
				float leadLocal = vis.leading;
				float spaceBefore = vis.spaceBefore;
				float spaceAfter = vis.spaceAfter;
				float indentLocal = vis.firstLineIndent;
				detail::ptToPage(unit, sizeLocal, leadLocal, spaceBefore, spaceAfter);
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

				const bool emptyRuns =
					para.runs.empty() || (para.runs.size() == 1 && para.runs.front().text.empty());
				if (!emptyRuns) {
					// Keep pairs and fit look-ahead before placing. A fixed chain
					// never invents a region, so look-ahead does not apply there.
					if (!ctx.fixedChain) {
						const float remaining = ctx.contentBottom - ctx.cursorY;
						const float pageBody =
							std::max(0.f, ctx.contentBottom - ctx.spec.marginTop);
						float need = detail::estimateParagraphHeight(
							ecs, cx, &measure, ctx.contentW, unit, para, block, defaultFont,
							listIndex + 1, &ctx, ctx.cursorY);
						const bool keepPair = bi + 1 < blocks.size() &&
											  (detail::styleKeepWithNext(ecs, block) ||
											   detail::styleKeepWithPrevious(ecs, blocks[bi + 1]));
						if (keepPair && bi + 1 < blocks.size()) {
							float nextNeed = leadLocal * 3.f;
							const auto next = blocks[bi + 1];
							if (ecs.hasComponent<ecs::CStoryParagraph>(next)) {
								nextNeed = std::min(
									nextNeed, detail::estimateParagraphHeight(
												  ecs, cx, &measure, ctx.contentW, unit,
												  ecs.getComponent<ecs::CStoryParagraph>(next),
												  next, defaultFont, listIndex + 1, &ctx,
												  ctx.cursorY + need));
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
					detail::emitWrapped(ecs, cx, ctx, &measure, para.runs, prefix, vis, sizeLocal,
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
				detail::placeImageBlock(ecs, cx, ctx, &measure, unit, blocks, bi, defaultFont,
										listIndex, placed);
			} else if (ecs.hasComponent<ecs::CStoryTable>(block)) {
				if (!detail::placeTableBlock(ecs, cx, ctx, &measure, unit, block, defaultFont,
											 placed)) {
					break;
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

	detail::assignAppliedMasters(ecs);
	placed += instantiateMasters(ecs, &measure);
	bakeObjectStyles(ecs);

	const int pages = detail::documentPageCount(ecs);
	spdlog::info("[rigLayout] composed {} text run(s) across {} page(s) from {} flow(s)", placed,
				 pages, jobs.size());
	(void)opts.streamCsvRegistry;
	(void)opts.csvRowsPerPage;
	return placed;
}

} // namespace layout
} // namespace rigkit
