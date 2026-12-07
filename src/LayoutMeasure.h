#pragma once

/**
 * @file
 * @brief Measure text with the same FreeType / HarfBuzz face the PDF path uses.
 * @details Host fulfillment - not a RigWorks schema. Falls back to 0.5 em per
 * byte when ImVarFont is not linked.
 */

#include <entt/entt.hpp>
#include <string>
#include <unordered_map>
#include <vector>

#include "CText.h"

namespace VarFont {
struct Face;
}

namespace rigkit {

class MEcs;

namespace layout {

/**
 * @brief Resolve a font path or filename against packet root and AppPaths fonts.
 * @details Absolute / already-existing paths pass through. Tries
 * `packetRoot/<path>`, then the host fonts directory (with optional `.ttf`).
 */
std::string resolveFontFilePath(const std::string& path, const std::string& packetRoot = {});

class TextMeasure {
  public:
	explicit TextMeasure(std::string packetRoot = {});
	~TextMeasure();

	TextMeasure(const TextMeasure&) = delete;
	TextMeasure& operator=(const TextMeasure&) = delete;

	/** @brief Advance width of @p text in the same units as `CText::fontSize`. */
	float width(MEcs& ecs, const ecs::CText& text);

	/** @brief Height of the face's ascender above the baseline, in `CText::fontSize` units. */
	float ascent(MEcs& ecs, const ecs::CText& text);

	/** @brief Wrap a single run to @p maxWidth (page units). */
	std::vector<std::string> wrapPlain(MEcs& ecs, const ecs::CText& probe, float maxWidth);

	/** @brief Load and sync the face for this run. Null if unavailable. */
	VarFont::Face* faceForText(MEcs& ecs, const ecs::CText& text);

  private:
	std::string resolvePath(MEcs& ecs, entt::entity font) const;
	VarFont::Face* faceFor(const std::string& path);
	void sync(VarFont::Face* face, const ecs::CText& text) const;
	float fallbackWidth(const ecs::CText& text) const;
	float measured(VarFont::Face* face, const ecs::CText& text);

	std::string m_packetRoot;
	std::unordered_map<std::string, VarFont::Face*> m_faces;
	mutable std::unordered_map<std::string, std::string> m_resolvedPaths;
};

} // namespace layout
} // namespace rigkit
