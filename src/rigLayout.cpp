#include "rigLayout.h"

#include <memory>
#include <spdlog/spdlog.h>

#include "core/RigKitEngine.h"
#include "ecs/MEcs.h"
#include "LayoutConditions.h"
#include "LayoutCompose.h"
#include "LayoutSerializers.h"
#include "StorySerializers.h"
namespace rigkit {

rigLayout::rigLayout() : IPack("rigLayout") {
	m_opts.defaultFontPath = "data/fonts/RobotoFlex.ttf";
}

bool rigLayout::init() {
	spdlog::info("[rigLayout] init");
	return true;
}

void rigLayout::setup() {
	auto* engine = getEngine();
	if (!engine) {
		return;
	}
	auto* ecs = engine->getECSManager();
	if (!ecs) {
		return;
	}
	// Bake markers (CLayoutBake / CLayoutOverflowPage / CLayoutMasterItem) are
	// transient engine state: component types only, never named in the catalog.
	ecs->registerComponent<layout::CLayoutTextVariable>("LayoutTextVariable", true);
	ecs->registerComponent<layout::CLayoutMasterSource>("LayoutMasterSource", true);
	layout::registerSerializers(ecs->serializers());
	story::registerSerializers(ecs->serializers());
	spdlog::info("[rigLayout] registered layout + story codecs");
	spdlog::info("[rigLayout] ready (call compose() after import)");
}

int rigLayout::compose() {
	auto* engine = getEngine();
	if (!engine) {
		return 0;
	}
	auto* ecs = engine->getECSManager();
	if (!ecs) {
		return 0;
	}
	layout::SolveOptions pre;
	pre.skipShrink = true;
	layout::solveDocumentConditions(*ecs, pre);
	const int placed = layout::composeDocument(*ecs, m_opts);
	if (layout::documentHasShrinkConditions(*ecs)) {
		layout::SolveOptions post;
		post.shrinkOnly = true;
		layout::solveDocumentConditions(*ecs, post);
	}
	return placed;
}

} // namespace rigkit

namespace {
struct rigLayoutRegistrar {
	rigLayoutRegistrar() {
		rigkit::PackRegistry::instance().addFactory("rigLayout", []() {
			return std::shared_ptr<rigkit::IPack>(std::make_shared<rigkit::rigLayout>());
		});
	}
};
static rigLayoutRegistrar rigLayout_auto_reg;
} // namespace
