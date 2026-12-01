#include "app.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <spdlog/spdlog.h>

#include "core/RigKitEngine.h"
#include "core/pack/MPack.h"
#include "core/util/AppPaths.h"
#include "ecs/MEcs.h"
#include "ecs/PropertyReflection.h"
#include "packs/rigColorspace/src/rigColorspace.h"
#include "packs/rigComponent/src/rigComponent.h"
#include "packs/rigImGui/src/EntityPick.h"
#include "packs/rigImGui/src/Mui.h"
#include "packs/rigImGui/src/rigImGui.h"
#include "packs/rigLayout/src/rigLayout.h"
#include "packs/rigLayoutComponent/src/rigLayoutComponent.h"
#include "packs/rigPdfWrite/src/rigPdfWrite.h"
#include "packs/rigProject/src/rigProject.h"
#include "packs/rigProjectComponent/src/rigProjectComponent.h"
#include "packs/rigStoryComponent/src/rigStoryComponent.h"
#include "packs/rigSystems/src/rigSystems.h"
#include "CLayout.h"
#include "CPage.h"
#include "CProject.h"
#include "CRelationship.h"
#include "CStory.h"
#include "CText.h"
#include "CTransform.h"
#include "LayoutCompose.h"

namespace fs = std::filesystem;

namespace {

bool onPage(rigkit::MEcs& ecs, entt::entity e, entt::entity page) {
	if (!ecs.hasComponent<rigkit::ecs::CRelationship>(e)) {
		return false;
	}
	return ecs.getComponent<rigkit::ecs::CRelationship>(e).parent == page;
}

bool smokeTypography(rigkit::MEcs& ecs, rigkit::rigLayout& layout) {
	layout.setDefaultFontPath("Roboto-Regular.ttf");

	auto para = ecs.createEntity("Paragraph");
	rigkit::ecs::CStoryParagraphStyle ps;
	ps.name = "Paragraph";
	ecs.addComponent(para, ps);
	auto visEnt = ecs.createEntity("layout-Paragraph");
	rigkit::ecs::CLayoutParagraphStyle vis;
	vis.name = "Paragraph";
	vis.storyStyle = para;
	vis.fontSize = 12.f;
	vis.leading = 15.f;
	vis.alignment = 3;
	vis.lastLineAlignment = 0;
	vis.wordSpacingMin = 100.f;
	vis.wordSpacingDesired = 100.f;
	vis.wordSpacingMax = 100.f;
	vis.letterSpacingMin = 0.f;
	vis.letterSpacingMax = 400.f;
	vis.hyphenate = false;
	ecs.addComponent(visEnt, vis);

	auto note = ecs.createEntity("Note");
	rigkit::ecs::CStoryParagraphStyle ns;
	ns.name = "Note";
	ecs.addComponent(note, ns);
	auto noteVis = ecs.createEntity("layout-Note");
	rigkit::ecs::CLayoutParagraphStyle nv;
	nv.name = "Note";
	nv.storyStyle = note;
	nv.fontSize = 12.f;
	nv.leading = 15.f;
	nv.alignment = 0;
	nv.opticalMargin = true;
	nv.hyphenate = false;
	ecs.addComponent(noteVis, nv);

	auto justified = ecs.createEntity("p-justify");
	{
		rigkit::ecs::CStoryParagraph p;
		p.style = para;
		std::string words;
		for (int i = 0; i < 16; ++i) {
			if (i) {
				words += ' ';
			}
			words += "to";
		}
		p.runs.push_back({words, entt::null});
		ecs.addComponent(justified, p);
	}
	auto quoted = ecs.createEntity("p-quote");
	{
		rigkit::ecs::CStoryParagraph p;
		p.style = note;
		p.runs.push_back({"\"Hello.\"", entt::null});
		ecs.addComponent(quoted, p);
	}

	auto page = ecs.createEntity("page-typo");
	rigkit::ecs::CPage sheet;
	sheet.index = 0;
	sheet.unit = "in";
	sheet.width = 2.2f;
	sheet.height = 4.f;
	sheet.marginTop = sheet.marginRight = sheet.marginBottom = sheet.marginLeft = 0.4f;
	ecs.addComponent(page, sheet);

	auto flow = ecs.createEntity("flow-typo");
	rigkit::ecs::CStoryFlow f;
	f.blocks = {justified, quoted};
	ecs.addComponent(flow, f);
	ecs.addComponent(flow, rigkit::ecs::CRelationship{page});

	if (layout.compose() < 2) {
		spdlog::error("folio --smoke-layout: typography fixture placed nothing");
		return false;
	}
	bool tracked = false;
	bool hung = false;
	for (auto e : ecs.view<rigkit::ecs::CText>()) {
		const auto& t = ecs.getComponent<rigkit::ecs::CText>(e);
		if (t.tracking > 10.f) {
			tracked = true;
		}
		if (!t.text.empty() && t.text.front() == '"' &&
			ecs.hasComponent<rigkit::ecs::CTransform>(e)) {
			const float x = ecs.getComponent<rigkit::ecs::CTransform>(e).position.x;
			if (x < sheet.marginLeft - 0.005f) {
				hung = true;
			}
		}
	}
	if (!tracked) {
		spdlog::error("folio --smoke-layout: justify letter-spacing did not set tracking");
		return false;
	}
	if (!hung) {
		spdlog::error("folio --smoke-layout: optical margin did not hang the opening quote");
		return false;
	}
	spdlog::info("folio --smoke-layout: letter-spacing and optical margin ok");
	return true;
}

entt::entity pageEntity(rigkit::MEcs& ecs, int index) {
	for (auto e : ecs.view<rigkit::ecs::CPage>()) {
		if (ecs.hasComponent<rigkit::ecs::CLayoutMaster>(e)) {
			continue;
		}
		if (ecs.getComponent<rigkit::ecs::CPage>(e).index == index) {
			return e;
		}
	}
	return entt::null;
}

} // namespace

LayoutApp::LayoutApp() {
	window().width = 880;
	window().height = 720;
	window().title = "rigLayout - folio";
	settings().appName = "folio";
}

void LayoutApp::parseCommandLineArgs(const rigkit::CommandLineArgs& args) {
	rigkit::IApp::parseCommandLineArgs(args);
	if (args.hasFlag("smoke-layout")) {
		m_smoke = true;
	}
	if (args.hasFlag("help") || args.hasFlag("h")) {
		std::cout << "folio - rigLayout example\n\n"
				  << "  Compose a short trade-paperback story onto CPage + CText,\n"
				  << "  preview the spread, and write data/export/folio.pdf.\n\n"
				  << "  --smoke-layout    Compose + PDF + exit (CI)\n"
				  << "  --help\n";
		std::exit(0);
	}
}

void LayoutApp::setup() {
	m_engine->setClearColor(0.16f, 0.16f, 0.18f, 1.f);

	auto* packs = m_engine->getPackManager();
	if (!packs) {
		return;
	}
	packs->registerPack<rigkit::rigComponent>();
	packs->registerPack<rigkit::rigSystems>();
	packs->registerPack<rigkit::rigProjectComponent>();
	packs->registerPack<rigkit::rigProject>();
	packs->registerPack<rigkit::rigColorspace>();
	packs->registerPack<rigkit::rigStoryComponent>();
	packs->registerPack<rigkit::rigLayoutComponent>();
	packs->registerPack<rigkit::rigLayout>();
	packs->registerPack<rigkit::rigPdfWrite>();
	packs->registerPack<rigkit::rigImGui>();
	packs->initAll();
	packs->setupAll();

	buildFolio();
	writePdf();

	if (auto* ui = m_engine->getUiManager()) {
		ui->registerExportAction("PDF...", [this]() { writePdf(); });
		wireHostUi();
	}

	if (m_smoke) {
		if (m_placed < 8 || pageCount() < 2) {
			spdlog::error("folio --smoke-layout: expected 8+ runs and 2+ pages, got {} / {}",
						  m_placed, pageCount());
			std::exit(1);
		}
		std::error_code ec;
		const auto sz = fs::file_size(m_pdfPath, ec);
		if (ec || sz < 64) {
			spdlog::error("folio --smoke-layout: PDF missing or tiny");
			std::exit(1);
		}
		std::ifstream in(m_pdfPath, std::ios::binary);
		std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		if (bytes.find("%PDF") == std::string::npos) {
			spdlog::error("folio --smoke-layout: missing %PDF header");
			std::exit(1);
		}
		if (auto* win = m_engine->getWindow()) {
			glfwSetWindowShouldClose(win, GLFW_TRUE);
		}
	}
}

void LayoutApp::buildFolio() {
	auto* ecs = m_engine->getECSManager();
	auto layout = m_engine->getPackManager()
					  ? m_engine->getPackManager()->getPack<rigkit::rigLayout>()
					  : nullptr;
	if (!ecs || !layout) {
		return;
	}

	if (m_smoke) {
		if (!smokeTypography(*ecs, *layout)) {
			std::exit(1);
		}
		ecs->clear();
	}

	auto project = ecs->createEntity("project");
	rigkit::ecs::CProject meta;
	meta.title = "Folio";
	meta.author = "Rigkid";
	meta.defaultUnit = "in";
	ecs->addComponent(project, meta);

	auto para = ecs->createEntity("Paragraph");
	rigkit::ecs::CStoryParagraphStyle ps;
	ps.name = "Paragraph";
	ecs->addComponent(para, ps);

	auto title = ecs->createEntity("Title");
	rigkit::ecs::CStoryParagraphStyle ts;
	ts.name = "Title";
	ts.basedOn = para;
	ecs->addComponent(title, ts);

	auto heading = ecs->createEntity("Heading");
	rigkit::ecs::CStoryParagraphStyle hs;
	hs.name = "Heading";
	hs.basedOn = para;
	ecs->addComponent(heading, hs);

	auto italic = ecs->createEntity("Italic");
	rigkit::ecs::CStoryCharacterStyle ic;
	ic.name = "Italic";
	ecs->addComponent(italic, ic);

	auto bold = ecs->createEntity("Bold");
	rigkit::ecs::CStoryCharacterStyle bc;
	bc.name = "Bold";
	ecs->addComponent(bold, bc);

	auto makePara = [&](const char* id, entt::entity style,
						std::vector<rigkit::ecs::StoryRun> runs) {
		auto e = ecs->createEntity(id);
		rigkit::ecs::CStoryParagraph p;
		p.style = style;
		p.runs = std::move(runs);
		ecs->addComponent(e, p);
		return e;
	};

	std::vector<entt::entity> blocks;
	blocks.push_back(makePara("p-title", title, {{"Folio"}}));
	blocks.push_back(
		makePara("p-lede", para,
				 {{"rigLayout maps a semantic story onto pages. This window is the composed sheet: "
				   "styles become measure, wrap, and placed "},
				  {"CText", bold},
				  {" on "},
				  {"CPage", bold},
				  {". Relay is a host. The pack is the bake."}}));
	blocks.push_back(makePara("p-measure", heading, {{"Measure, then place"}}));
	blocks.push_back(makePara(
		"p-body1", para,
		{{"Compose does not guess an average character. It measures the same FreeType and "
		  "HarfBuzz face the PDF will embed, so a four-inch column wraps on real advances. "
		  "First-line indent, alignment, and overflow pages are host fulfillment on top of "
		  "that bake - not a new schema."}}));
	blocks.push_back(
		makePara("p-body2", para,
				 {{"A paragraph can carry more than one run. This sentence has "},
				  {"italic", italic},
				  {" for emphasis and "},
				  {"bold", bold},
				  {" for the type names. Character styles stay on the story; the layout "
				   "stylesheet dresses the face, size, and colour."}}));
	blocks.push_back(makePara(
		"p-body3", para,
		{{"When the story no longer fits the first sheet, compose clones a page and "
		  "continues the flow. That is how a novel becomes a stack of pages without the "
		  "reader allocating a book-sized bitmap. Pixels are a view. The document is boxes "
		  "and text."}}));
	blocks.push_back(makePara("p-table-h", heading, {{"Trade sizes"}}));

	auto cell = [&](const char* id, const char* text) { return makePara(id, para, {{text}}); };
	auto table = ecs->createEntity("table");
	rigkit::ecs::CStoryTable t;
	t.columnCount = 3;
	t.headerRowCount = 1;
	t.cells = {
		{0, 0, 1, 1, {cell("th0", "Name")}},		 {1, 0, 1, 1, {cell("th1", "Page")}},
		{2, 0, 1, 1, {cell("th2", "Type")}},		 {0, 1, 1, 1, {cell("td0", "Trade")}},
		{1, 1, 1, 1, {cell("td1", "5.5 x 8.5 in")}}, {2, 1, 1, 1, {cell("td2", "10 / 13")}},
		{0, 2, 1, 1, {cell("td3", "A5")}},			 {1, 2, 1, 1, {cell("td4", "148 x 210 mm")}},
		{2, 2, 1, 1, {cell("td5", "10 / 13")}}};
	ecs->addComponent(table, t);
	blocks.push_back(table);

	blocks.push_back(
		makePara("p-close", para,
				 {{"Export is a leaf. rigPdf walks the placed runs and writes a PDF. Open "
				   "data/export/folio.pdf next to this preview - the wrap should match."}}));
	blocks.push_back(makePara("p-fold", heading, {{"After the fold"}}));
	blocks.push_back(makePara(
		"p-body4", para,
		{{"This paragraph is here so the story leaves the first sheet. Compose clones "
		  "the page, keeps the flow, and places the next runs on page two. Use the "
		  "status-bar arrows, Left/Right, or the bracket keys. The PDF has the same pages."}}));
	blocks.push_back(
		makePara("p-body5", para,
				 {{"Hosts can after-touch the placed type. Relay is one such host. This "
				   "example only shows the bake: semantic story in, measured runs out, PDF as "
				   "the leaf. Nothing here invents a new document schema."}}));
	blocks.push_back(
		makePara("p-body6", para,
				 {{"If you are packing this for a pin, run --smoke-layout in CI. It checks that "
				   "compose produced enough runs, that folio.pdf exists, and that the file "
				   "starts with %PDF. The window is optional. The bake is the product."}}));

	auto page = ecs->createEntity("page-0");
	rigkit::ecs::CPage sheet;
	sheet.name = "One";
	sheet.index = 0;
	sheet.unit = "in";
	sheet.width = 5.5f;
	sheet.height = 8.5f;
	sheet.marginTop = sheet.marginRight = sheet.marginBottom = sheet.marginLeft = 0.75f;
	ecs->addComponent(page, sheet);

	auto flow = ecs->createEntity("flow");
	rigkit::ecs::CStoryFlow f;
	f.name = "Main";
	f.blocks = std::move(blocks);
	ecs->addComponent(flow, f);
	ecs->addComponent(flow, rigkit::ecs::CRelationship{page});

	layout->setDefaultFontPath("Roboto-Regular.ttf");
	m_placed = layout->compose();
	spdlog::info("folio: placed {} runs on {} page(s)", m_placed, pageCount());
}

void LayoutApp::writePdf() {
	auto* packs = m_engine->getPackManager();
	auto pdf = packs ? packs->getPack<rigkit::rigPdfWrite>() : nullptr;
	if (!pdf) {
		return;
	}
	m_pdfPath = (fs::path(AppPaths::getDataDir()) / "export" / "folio.pdf").string();
	const auto written = pdf->writeFile(m_pdfPath);
	if (!written.ok) {
		spdlog::error("folio: PDF emit failed");
		if (m_smoke) {
			std::exit(1);
		}
		return;
	}
	spdlog::info("folio wrote {}", m_pdfPath);
}

void LayoutApp::wireHostUi() {
	auto* ui = m_engine ? m_engine->getUiManager() : nullptr;
	auto* mui = ui ? dynamic_cast<rigkit::Mui*>(ui) : nullptr;
	if (!mui) {
		return;
	}

	mui->setUndoStack(&m_undo);
	mui->addHostPanel(rigkit::HostPanel::Properties);
	if (auto* wm = mui->getWindowManager()) {
		wm->hideWindow("Log");
	}
	mui->setDockPassthroughCentral(true);
	mui->uiPrefs().showStatusBar = true;
	mui->uiPrefs().rulerUnit = static_cast<int>(rigkit::RulerUnit::In);
	mui->setRulersVisible(true);
	mui->setHandles2DVisible(true);
	mui->setAboutIntro("folio - rigLayout pack example.\n"
					   "Wheel zoom, middle / Alt / Space-drag pan, Ctrl+0 fit.\n"
					   "Status-bar arrows, Left/Right, or [ ] change page.\n"
					   "Tools: Select V, Move W, Rotate E, Scale R. Edit Undo/Redo is live.\n"
					   "PDF is written to data/export/folio.pdf.");
	mui->setGizmoDrawer([this](float x, float y, float w, float h, rigkit::IMui::GizmoOp) {
		if (auto* uiNow = m_engine ? m_engine->getUiManager() : nullptr) {
			if (auto* muiNow = dynamic_cast<rigkit::Mui*>(uiNow)) {
				if (auto* wm = muiNow->getWindowManager()) {
					wm->hideWindow("Log");
				}
			}
		}
		drawSpread(x, y, w, h);
	});
	mui->statusBar().setLeft(std::to_string(m_placed) + " runs");
	mui->statusBar().setSlot({"page", {}, 176.f, [this] {
								  const int n = pageCount();
								  ImGui::BeginDisabled(m_page <= 0);
								  if (ImGui::SmallButton("<##folioPagePrev")) {
									  showPage(m_page - 1);
								  }
								  ImGui::EndDisabled();
								  ImGui::SameLine(0.f, 6.f);
								  ImGui::Text("Page %d of %d", n > 0 ? m_page + 1 : 0, n);
								  ImGui::SameLine(0.f, 6.f);
								  ImGui::BeginDisabled(n <= 0 || m_page + 1 >= n);
								  if (ImGui::SmallButton(">##folioPageNext")) {
									  showPage(m_page + 1);
								  }
								  ImGui::EndDisabled();
							  }});
	mui->setDockLayoutBuilder([mui](ImGuiID dockspaceId) {
		ImGuiDockNode* node = ImGui::DockBuilderGetNode(dockspaceId);
		if (!node) {
			return;
		}
		const ImGuiViewport* vp = ImGui::GetMainViewport();
		ImGui::DockBuilderRemoveNode(dockspaceId);
		ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
		ImGui::DockBuilderSetNodeSize(dockspaceId, vp->WorkSize);

		ImGuiID right = 0;
		ImGuiID center = 0;
		ImGui::DockBuilderSplitNode(dockspaceId, ImGuiDir_Right, 0.26f, &right, &center);
		ImGui::DockBuilderDockWindow("Properties", right);
		ImGui::DockBuilderFinish(dockspaceId);
		if (auto* wm = mui->getWindowManager()) {
			wm->hideWindow("Log");
		}
		mui->setDockLayoutBuilder(nullptr);
	});
}

int LayoutApp::pageCount() const {
	auto* ecs = m_engine ? m_engine->getECSManager() : nullptr;
	if (!ecs) {
		return 0;
	}
	int n = 0;
	for (auto e : ecs->view<rigkit::ecs::CPage>()) {
		if (!ecs->hasComponent<rigkit::ecs::CLayoutMaster>(e)) {
			++n;
		}
	}
	return n;
}

void LayoutApp::showPage(int index) {
	const int n = pageCount();
	if (n <= 0) {
		m_page = 0;
		return;
	}
	m_page = std::clamp(index, 0, n - 1);
}

void LayoutApp::handleViewInput(float holeX, float holeY, float holeW, float holeH, float strip) {
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	const bool overHole = mouse.x >= holeX && mouse.x <= holeX + holeW && mouse.y >= holeY &&
						  mouse.y <= holeY + holeH;
	const bool onStrip =
		rigkit::rulerHitStrip(ImVec2(holeX, holeY), ImVec2(holeW, holeH), mouse, 1.f);
	const bool uiBlocks = ImGui::GetIO().WantCaptureMouse;
	const bool keysBusy = ImGui::GetIO().WantCaptureKeyboard;
	const bool spacePan = !keysBusy && ImGui::IsKeyDown(ImGuiKey_Space);

	if (overHole && !uiBlocks && !onStrip) {
		const float wheel = ImGui::GetIO().MouseWheel;
		if (std::abs(wheel) > 0.1f) {
			m_view.applyScrollZoom(wheel, mouse.x, mouse.y);
		}
		if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
			(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && (ImGui::GetIO().KeyAlt || spacePan))) {
			m_panning = true;
		}
		if (!keysBusy && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_0)) {
			m_view.fitToCanvas();
		}
		if (!keysBusy && ImGui::GetIO().KeyCtrl &&
			(ImGui::IsKeyPressed(ImGuiKey_Equal) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd))) {
			m_view.applyScrollZoom(1.f, holeX + holeW * 0.5f, holeY + holeH * 0.5f);
		}
		if (!keysBusy && ImGui::GetIO().KeyCtrl &&
			(ImGui::IsKeyPressed(ImGuiKey_Minus) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract))) {
			m_view.applyScrollZoom(-1.f, holeX + holeW * 0.5f, holeY + holeH * 0.5f);
		}
	}
	if (m_panning) {
		if (ImGui::IsMouseDown(ImGuiMouseButton_Middle) ||
			(ImGui::IsMouseDown(ImGuiMouseButton_Left) && (ImGui::GetIO().KeyAlt || spacePan))) {
			m_view.applyPanDelta(ImGui::GetIO().MouseDelta.x, ImGui::GetIO().MouseDelta.y);
			ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
		} else {
			m_panning = false;
		}
	} else if (spacePan && overHole) {
		ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
	}
	(void)strip;
}

void LayoutApp::handlePick(rigkit::MEcs& ecs, entt::entity page, float strip) {
	(void)strip;
	if (m_panning || ImGui::GetIO().WantCaptureMouse || ImGui::GetIO().KeyAlt ||
		ImGui::IsKeyDown(ImGuiKey_Space)) {
		return;
	}
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	if (rigkit::rulerHitStrip(ImVec2(m_view.canvasOrigin.x - 1.f, m_view.canvasOrigin.y - 1.f),
							  ImVec2(m_view.canvasW + 8.f, m_view.canvasH + 8.f), mouse, 1.f)) {
		return;
	}
	if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
		return;
	}
	const glm::vec2 content = m_view.toContent(mouse.x, mouse.y);
	entt::entity hit = entt::null;
	for (auto e : ecs.view<rigkit::ecs::CText, rigkit::ecs::CTransform>()) {
		if (!onPage(ecs, e, page)) {
			continue;
		}
		const auto& xf = ecs.getComponent<rigkit::ecs::CTransform>(e);
		const auto& run = ecs.getComponent<rigkit::ecs::CText>(e);
		float w = run.fontSize * 0.5f * static_cast<float>(std::max<size_t>(1, run.text.size()));
		float h = run.fontSize;
		if (ecs.hasComponent<rigkit::layout::CLayoutBake>(e)) {
			const float bakeW = ecs.getComponent<rigkit::layout::CLayoutBake>(e).width;
			if (bakeW > 0.f) {
				w = bakeW;
			}
		}
		if (content.x >= xf.position.x && content.x <= xf.position.x + w &&
			content.y >= xf.position.y && content.y <= xf.position.y + h) {
			hit = e;
		}
	}
	rigkit::selectEntityOnly(ecs, hit);
}

void LayoutApp::drawSpread(float holeX, float holeY, float holeW, float holeH) {
	if (!m_smoke) {
		if (!ImGui::GetIO().WantCaptureKeyboard) {
			if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ||
				ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) {
				showPage(m_page - 1);
			}
			if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) ||
				ImGui::IsKeyPressed(ImGuiKey_RightBracket)) {
				showPage(m_page + 1);
			}
		}
	}
	auto* ecs = m_engine ? m_engine->getECSManager() : nullptr;
	ImDrawList* dl = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());
	ImFont* font = ImGui::GetFont();
	if (!ecs || !dl || !font || holeW < 80.f || holeH < 80.f) {
		return;
	}

	showPage(m_page);
	const auto page = pageEntity(*ecs, m_page);
	if (page == entt::null) {
		return;
	}
	const auto& sheet = ecs->getComponent<rigkit::ecs::CPage>(page);
	const float pageW = std::max(0.1f, sheet.width);
	const float pageH = std::max(0.1f, sheet.height);
	const float dpi = (m_engine && m_engine->getUiManager())
						  ? (dynamic_cast<rigkit::Mui*>(m_engine->getUiManager())
								 ? dynamic_cast<rigkit::Mui*>(m_engine->getUiManager())->dpiScale()
								 : 1.f)
						  : 1.f;
	const bool rulersOn = [&]() {
		auto* ui = m_engine->getUiManager();
		auto* mui = ui ? dynamic_cast<rigkit::Mui*>(ui) : nullptr;
		return mui && mui->rulersVisible();
	}();
	const float strip = rulersOn ? rigkit::rulerStripThickness(dpi) : 0.f;

	m_view.contentSize = {pageW, pageH};
	m_view.canvasOrigin = {holeX + strip, holeY + strip};
	m_view.canvasW = std::max(80.f, holeW - strip);
	m_view.canvasH = std::max(80.f, holeH - strip - 28.f);
	m_view.zoomMin = 0.2f;
	m_view.zoomMax = 16.f;
	m_view.updateDerived();

	if (auto* ui = m_engine->getUiManager()) {
		if (auto* mui = dynamic_cast<rigkit::Mui*>(ui)) {
			mui->setContentView(&m_view, sheet.unit.c_str());
		}
	}

	if (!m_smoke) {
		handleViewInput(holeX, holeY, holeW, holeH, strip);
		handlePick(*ecs, page, strip);
	}

	const float scale = m_view.zoomAbs;
	const float paperX = m_view.ox;
	const float paperY = m_view.oy;
	const float pw = pageW * scale;
	const float ph = pageH * scale;

	dl->PushClipRect(ImVec2(holeX, holeY), ImVec2(holeX + holeW, holeY + holeH), true);
	dl->AddRectFilled(ImVec2(paperX, paperY), ImVec2(paperX + pw, paperY + ph),
					  IM_COL32(247, 245, 237, 255));
	dl->AddRect(ImVec2(paperX, paperY), ImVec2(paperX + pw, paperY + ph), IM_COL32(40, 42, 48, 180),
				0.f, 0, 1.2f);

	for (auto e : ecs->view<rigkit::ecs::CText, rigkit::ecs::CTransform>()) {
		if (!onPage(*ecs, e, page)) {
			continue;
		}
		const auto& run = ecs->getComponent<rigkit::ecs::CText>(e);
		if (run.text.empty()) {
			continue;
		}
		const auto& xf = ecs->getComponent<rigkit::ecs::CTransform>(e);
		const float px = std::max(1.f, run.fontSize * scale * xf.scale.x);
		const ImU32 col = IM_COL32(static_cast<int>(std::clamp(run.rgba.r, 0.f, 1.f) * 255.f),
								   static_cast<int>(std::clamp(run.rgba.g, 0.f, 1.f) * 255.f),
								   static_cast<int>(std::clamp(run.rgba.b, 0.f, 1.f) * 255.f), 255);
		dl->AddText(font, px,
					ImVec2(paperX + xf.position.x * scale, paperY + xf.position.y * scale), col,
					run.text.c_str());
	}

	const char* hint = "wheel zoom · middle/Alt/Space pan · Ctrl+0 fit";
	const ImVec2 sz = ImGui::CalcTextSize(hint);
	dl->AddText(ImVec2(holeX + strip + (holeW - strip - sz.x) * 0.5f, holeY + holeH - 22.f),
				IM_COL32(190, 190, 196, 255), hint);
	dl->PopClipRect();
}
