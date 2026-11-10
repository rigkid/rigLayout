#include "rigLayout.h"

#include <memory>
#include <spdlog/spdlog.h>

#include "core/RigKitEngine.h"
#include "ecs/MEcs.h"
#include "LayoutSerializers.h"
#include "StorySerializers.h"
#include "rigProject.h"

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
	ecs->registerComponent<layout::CLayoutBake>("LayoutBake", false);
	ecs->registerComponent<layout::CLayoutOverflowPage>("LayoutOverflowPage", false);
	ecs->registerComponent<layout::CLayoutMasterItem>("LayoutMasterItem", false);
	ecs->registerComponent<layout::CLayoutTextVariable>("LayoutTextVariable", true);
	if (auto* doc = getPack<rigProject>("rigProject")) {
		layout::registerSerializers(doc->serializer().registry());
		story::registerSerializers(doc->serializer().registry());
		spdlog::info("[rigLayout] registered layout + story codecs on rigProject");
	} else {
		spdlog::warn("[rigLayout] rigProject not loaded - layout/story .rig codecs skipped");
	}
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
	return layout::composeDocument(*ecs, m_opts);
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
