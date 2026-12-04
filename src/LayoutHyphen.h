#pragma once

/**
 * @file
 * @brief Knuth-Liang pattern hyphenation for compose-time discretionary breaks.
 * @details Loads libhyphen / TeX pattern files (e.g. LibreOffice
 * `hyph_en_US.dic`). Compose asks for break offsets per word; the breaker
 * treats them exactly like authored soft hyphens (U+00AD). Content stays
 * clean - hyphens are a bake decision, never story text.
 */

#include <string>
#include <unordered_map>
#include <vector>

namespace rigkit {
namespace layout {

class Hyphenator {
  public:
	/**
	 * @brief Load a pattern file. Returns false when missing or empty.
	 * @details Accepts libhyphen `.dic` (first line = encoding,
	 * LEFTHYPHENMIN / RIGHTHYPHENMIN honored, `NEXTLEVEL` and `/` extension
	 * lines skipped) and plain TeX-style pattern lists. ASCII patterns only.
	 */
	bool load(const std::string& path);

	bool ready() const { return !m_patterns.empty(); }

	/**
	 * @brief Byte offsets inside @p word where a hyphen break may occur.
	 * @details Ascending; empty when the word has non-ASCII-letter bytes or
	 * is shorter than the prefix + suffix minimums.
	 */
	std::vector<size_t> breaks(const std::string& word) const;

  private:
	/// key = pattern letters (with '.' boundaries); value = digit per gap (size = key length + 1)
	std::unordered_map<std::string, std::vector<unsigned char>> m_patterns;
	size_t m_maxLen = 0;
	int m_leftMin = 2;	///< min letters before the first break
	int m_rightMin = 3; ///< min letters after the last break
};

} // namespace layout
} // namespace rigkit
