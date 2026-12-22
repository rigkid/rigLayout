#pragma once

/**
 * @file
 * @brief Text wrap obstacles for one text frame: outlines and the free-span query.
 * @details Every entity with `CLayoutTextWrap` on the frame's page (or on a facing page of
 * its spread, when the art crosses the spine) becomes an outline in the frame's local
 * coordinates. `freeSpans` answers the one question compose asks: for a horizontal band
 * of a column, which x intervals can hold text. Compose, the line counter and the
 * estimators all call it, so they agree on where lines sit.
 */

#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <vector>

namespace rigkit {

class MEcs;

namespace layout {

/// A free x interval, frame-local.
struct WrapInterval {
	float x0 = 0.f;
	float x1 = 0.f;
};

class WrapObstacles {
public:
	/// How an obstacle limits the text beside it (`CLayoutTextWrap::sides`, spine resolved).
	enum class Beside { Both, Left, Right, Largest, Jump, NextColumn };

	struct Obstacle {
		std::vector<glm::vec2> outline; ///< closed polygon, frame-local
		float offTop = 0.f;
		float offRight = 0.f;
		float offBottom = 0.f;
		float offLeft = 0.f;
		Beside beside = Beside::Both;
		bool invert = false;
		float minY = 0.f;
		float maxY = 0.f;
	};

	/**
	 * @brief Obstacles that wrap text in @p frame.
	 * @param toPage The frame's local-to-page matrix (the compose pose).
	 * @details Empty when the frame has `ignoreWrap`. `affects below` keeps only obstacles
	 * painted after (above) the frame; `all` keeps every other wrapping item.
	 */
	static WrapObstacles forFrame(MEcs& ecs, entt::entity frame, const glm::mat4& toPage);

	bool empty() const { return m_items.empty(); }
	size_t size() const { return m_items.size(); }
	const std::vector<Obstacle>& items() const { return m_items; }

	/// Add an outline directly (frame-local). For hosts and smokes that own the geometry.
	void add(Obstacle o);

	/**
	 * @brief Free intervals of [@p x0, @p x1] for the band [@p top, @p bottom].
	 * @param columnEnds Set when an obstacle with `next-column` touches the band: no text may
	 * sit at or below this band in the column.
	 * @details Intervals are in increasing x. An obstacle's offsets grow it outward; `left` and
	 * `right` also block everything on the far side, `jump` blocks the whole band.
	 */
	std::vector<WrapInterval> freeSpans(float x0, float x1, float top, float bottom,
										bool* columnEnds = nullptr) const;

	/// Cross-sections of a polygon over a band: x intervals where any y in [a, b] is inside.
	static std::vector<WrapInterval> bandSpans(const std::vector<glm::vec2>& outline, float a,
											   float b);

private:
	std::vector<Obstacle> m_items;
};

} // namespace layout
} // namespace rigkit
