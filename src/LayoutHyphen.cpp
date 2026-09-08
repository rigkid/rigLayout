#include "LayoutHyphen.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>

namespace rigkit {
namespace layout {

bool Hyphenator::load(const std::string& path) {
	std::ifstream in(path);
	if (!in) {
		return false;
	}
	std::string ln;
	bool first = true;
	while (std::getline(in, ln)) {
		while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ' || ln.back() == '\t')) {
			ln.pop_back();
		}
		if (ln.empty() || ln[0] == '%' || ln[0] == '#') {
			continue;
		}
		if (first) {
			first = false;
			// libhyphen .dic: the first line names the encoding, not a pattern.
			if (ln == "UTF-8" || ln.rfind("ISO", 0) == 0 || ln.rfind("microsoft", 0) == 0) {
				continue;
			}
		}
		if (ln == "NEXTLEVEL") {
			break; // compound-word level - not used
		}
		if (ln.find('/') != std::string::npos) {
			continue; // libhyphen non-standard replacement extension
		}
		if (ln.rfind("LEFTHYPHENMIN", 0) == 0) {
			m_leftMin = std::max(1, std::atoi(ln.c_str() + 13));
			continue;
		}
		if (ln.rfind("RIGHTHYPHENMIN", 0) == 0) {
			m_rightMin = std::max(1, std::atoi(ln.c_str() + 14));
			continue;
		}
		if (std::isupper(static_cast<unsigned char>(ln[0]))) {
			continue; // other directives (COMPOUND*, ...)
		}
		std::string key;
		std::vector<unsigned char> digits(1, 0);
		bool ok = true;
		for (char c : ln) {
			if (c >= '0' && c <= '9') {
				digits.back() = static_cast<unsigned char>(c - '0');
			} else {
				const auto uc = static_cast<unsigned char>(c);
				if (uc >= 0x80) {
					ok = false; // ASCII-only v1
					break;
				}
				key.push_back(static_cast<char>(std::tolower(uc)));
				digits.push_back(0);
			}
		}
		if (!ok || key.empty()) {
			continue;
		}
		m_maxLen = std::max(m_maxLen, key.size());
		m_patterns.emplace(std::move(key), std::move(digits));
	}
	return ready();
}

std::vector<size_t> Hyphenator::breaks(const std::string& word) const {
	std::vector<size_t> out;
	const size_t len = word.size();
	if (m_patterns.empty() ||
		len < static_cast<size_t>(m_leftMin) + static_cast<size_t>(m_rightMin)) {
		return out;
	}
	std::string low;
	low.reserve(len + 2);
	low.push_back('.');
	for (char c : word) {
		if (!std::isalpha(static_cast<unsigned char>(c))) {
			return out; // ASCII letters only - leave the word whole
		}
		low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
	}
	low.push_back('.');
	// Liang: overlay every matching pattern; the max digit wins per gap.
	std::vector<unsigned char> vals(low.size() + 1, 0);
	for (size_t i = 0; i < low.size(); ++i) {
		const size_t maxJ = std::min(low.size(), i + m_maxLen);
		for (size_t j = i + 1; j <= maxJ; ++j) {
			const auto it = m_patterns.find(low.substr(i, j - i));
			if (it == m_patterns.end()) {
				continue;
			}
			const auto& p = it->second;
			for (size_t k = 0; k < p.size(); ++k) {
				vals[i + k] = std::max(vals[i + k], p[k]);
			}
		}
	}
	// Gap g sits before low[g]; low[g] is word[g - 1]. Odd value = break.
	for (size_t g = 2; g + 1 < low.size(); ++g) {
		const size_t b = g - 1; // break before word[b]
		if (b < static_cast<size_t>(m_leftMin) || b + static_cast<size_t>(m_rightMin) > len) {
			continue;
		}
		if (vals[g] & 1u) {
			out.push_back(b);
		}
	}
	return out;
}

} // namespace layout
} // namespace rigkit
