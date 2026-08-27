#pragma once

#include "core/IApp.h"
#include "core/util/UndoStack.h"
#include "core/util/View2D.h"
#include "ecs/MEcs.h"

#include <entt/entt.hpp>
#include <string>

class LayoutApp : public rigkit::IApp {
  public:
	LayoutApp();
	void parseCommandLineArgs(const rigkit::CommandLineArgs& args) override;
	void setup() override;

  private:
	void buildFolio();
	void writePdf();
	void drawSpread(float holeX, float holeY, float holeW, float holeH);
	void handleViewInput(float holeX, float holeY, float holeW, float holeH, float strip);
	void handlePick(rigkit::MEcs& ecs, entt::entity page, float strip);
	void wireHostUi();
	int pageCount() const;
	void showPage(int index);

	bool m_smoke = false;
	bool m_panning = false;
	int m_page = 0;
	int m_placed = 0;
	std::string m_pdfPath;
	rigkit::View2D m_view;
	rigkit::UndoStack m_undo;
};
