#pragma once

#include <string>

#include "LayoutCompose.h"
#include "core/pack/IPack.h"
#include "core/pack/PackRegistry.h"

namespace rigkit {

/**
 * @brief Layout engine - Setup bake of story to placed CText on pages.
 */
class rigLayout : public IPack {
  public:
	rigLayout();
	bool init() override;
	void setup() override;

	/** @brief Packet directory (parent of the opened .rig). */
	void setPacketRoot(std::string root) { m_opts.packetRoot = std::move(root); }
	void setDefaultFontPath(std::string path) { m_opts.defaultFontPath = std::move(path); }

	/** @brief Apply default stylesheet + compose. @return placed run count. */
	int compose();

	layout::ComposeOptions& options() { return m_opts; }
	const layout::ComposeOptions& options() const { return m_opts; }

  private:
	layout::ComposeOptions m_opts;
};

} // namespace rigkit
