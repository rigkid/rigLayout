#include "LayoutMeasure.h"

#include "core/util/AppPaths.h"
#include "ecs/MEcs.h"
#include "CAssetRef.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

#if RIGKIT_HAS_VARFONT
#include "varfont_core.h"
#endif

namespace rigkit {
namespace layout {
namespace {

size_t utf8Next(const std::string& s, size_t i) {
	if (i >= s.size()) {
		return s.size();
	}
	const unsigned char c = static_cast<unsigned char>(s[i]);
	size_t n = 1;
	if ((c & 0xE0) == 0xC0) {
		n = 2;
	} else if ((c & 0xF0) == 0xE0) {
		n = 3;
	} else if ((c & 0xF8) == 0xF0) {
		n = 4;
	}
	return std::min(s.size(), i + n);
}

bool isAsciiSpace(unsigned char c) {
	return c == ' ' || c == '\t' || c == '\r';
}

} // namespace

TextMeasure::TextMeasure(std::string packetRoot) : m_packetRoot(std::move(packetRoot)) {}

TextMeasure::~TextMeasure() {
#if RIGKIT_HAS_VARFONT
	for (auto& kv : m_faces) {
		VarFont::FreeFace(kv.second);
	}
#endif
	m_faces.clear();
}

std::string resolveFontFilePath(const std::string& path, const std::string& packetRoot) {
	if (path.empty()) {
		return {};
	}
	namespace fs = std::filesystem;
	const fs::path given(path);
	if (given.is_absolute() || fs::exists(given)) {
		return given.string();
	}
	if (!packetRoot.empty()) {
		const fs::path underPacket = fs::path(packetRoot) / given;
		if (fs::exists(underPacket)) {
			return underPacket.string();
		}
		const fs::path underData = fs::path(packetRoot) / "data" / given;
		if (fs::exists(underData)) {
			return underData.string();
		}
	}
	const fs::path fonts(AppPaths::getFontsDir());
	const fs::path underFonts = fonts / given;
	if (fs::exists(underFonts)) {
		return underFonts.string();
	}
	const fs::path withTtf = fonts / (given.string() + ".ttf");
	if (fs::exists(withTtf)) {
		return withTtf.string();
	}
	const fs::path named =
		fonts / (given.filename().string() + (given.has_extension() ? "" : ".ttf"));
	if (fs::exists(named)) {
		return named.string();
	}
	return path;
}

std::string TextMeasure::resolvePath(MEcs& ecs, entt::entity font) const {
	if (font == entt::null || !ecs.hasComponent<ecs::CAssetRef>(font)) {
		return {};
	}
	const auto& ref = ecs.getComponent<ecs::CAssetRef>(font);
	if (ref.path.empty()) {
		return {};
	}
	// Path resolution hits the filesystem; the page reader asks for the same
	// faces every frame, so cache the resolved path on the measure.
	auto it = m_resolvedPaths.find(ref.path);
	if (it != m_resolvedPaths.end()) {
		return it->second;
	}
	std::string resolved = resolveFontFilePath(ref.path, m_packetRoot);
	m_resolvedPaths.emplace(ref.path, resolved);
	return resolved;
}

VarFont::Face* TextMeasure::faceFor(const std::string& path) {
#if RIGKIT_HAS_VARFONT
	if (path.empty()) {
		return nullptr;
	}
	auto it = m_faces.find(path);
	if (it != m_faces.end()) {
		return it->second;
	}
	char err[256] = {};
	VarFont::Face* face = VarFont::LoadFace(path.c_str(), err, static_cast<int>(sizeof(err)));
	if (!face) {
		return nullptr;
	}
	m_faces[path] = face;
	return face;
#else
	(void)path;
	return nullptr;
#endif
}

void TextMeasure::sync(VarFont::Face* face, const ecs::CText& text) const {
#if RIGKIT_HAS_VARFONT
	if (!face) {
		return;
	}
	VarFont::SetUseKerning(face, text.useKerning);
	if (VarFont::UsesHarfBuzz(face) || VarFont::HasGpos(face)) {
		VarFont::SetUseHarfBuzz(face, text.useKerning);
	}
	if (!text.features.empty()) {
		VarFont::SetFeaturesString(face, text.features.c_str());
	} else {
		VarFont::ClearAllFeatures(face);
	}
	VarFont::Axis* axes = VarFont::GetAxes(face);
	const int n = VarFont::GetAxisCount(face);
	if (!axes || n <= 0) {
		return;
	}
	for (int i = 0; i < n; ++i) {
		float v = axes[i].Default;
		for (const ecs::FontAxisValue& av : text.axes) {
			if (av.tag == axes[i].Tag) {
				v = av.value;
				break;
			}
		}
		axes[i].Value = v;
	}
	if (!VarFont::MorphEnabled(face)) {
		VarFont::ApplyAxes(face, false);
	}
#else
	(void)face;
	(void)text;
#endif
}

float TextMeasure::fallbackWidth(const ecs::CText& text) const {
	const float em = std::max(text.fontSize, 0.001f);
	float w = static_cast<float>(text.text.size()) * em * 0.5f;
	if (text.tracking != 0.f && text.text.size() > 1) {
		w += static_cast<float>(text.text.size() - 1) * em * (text.tracking / 1000.f);
	}
	return w;
}

float TextMeasure::measured(VarFont::Face* face, const ecs::CText& text) {
#if RIGKIT_HAS_VARFONT
	if (!face || text.text.empty() || text.fontSize <= 0.f) {
		return 0.f;
	}
	sync(face, text);
	// CText.fontSize is page units (in/mm). FreeType snaps a sub-pixel em to
	// 1 px, so a 4 in column wraps every few letters. Measure at a real em
	// and scale - result stays in the same units as fontSize.
	constexpr float kRefEm = 64.f;
	float w = VarFont::CalcTextWidth(face, kRefEm, text.text.c_str()) * (text.fontSize / kRefEm);
	if (text.tracking != 0.f && !text.text.empty()) {
		int glyphs = 0;
		for (size_t i = 0; i < text.text.size();) {
			++glyphs;
			const unsigned char c = static_cast<unsigned char>(text.text[i]);
			if ((c & 0x80) == 0) {
				++i;
			} else if ((c & 0xE0) == 0xC0) {
				i += 2;
			} else if ((c & 0xF0) == 0xE0) {
				i += 3;
			} else {
				i += 4;
			}
		}
		if (glyphs > 1) {
			w += static_cast<float>(glyphs - 1) * text.fontSize * (text.tracking / 1000.f);
		}
	}
	return w;
#else
	(void)face;
	return fallbackWidth(text);
#endif
}

VarFont::Face* TextMeasure::faceForText(MEcs& ecs, const ecs::CText& text) {
#if RIGKIT_HAS_VARFONT
	if (auto* face = faceFor(resolvePath(ecs, text.font))) {
		sync(face, text);
		return face;
	}
#else
	(void)ecs;
	(void)text;
#endif
	return nullptr;
}

float TextMeasure::ascent(MEcs& ecs, const ecs::CText& text) {
#if RIGKIT_HAS_VARFONT
	if (auto* face = faceFor(resolvePath(ecs, text.font))) {
		const float a = VarFont::CalcAscenderPx(face, text.fontSize);
		if (a > 0.f) {
			return a;
		}
	}
#else
	(void)ecs;
#endif
	return text.fontSize * 0.8f;
}

float TextMeasure::width(MEcs& ecs, const ecs::CText& text) {
	if (text.text.empty()) {
		return 0.f;
	}
#if RIGKIT_HAS_VARFONT
	if (auto* face = faceFor(resolvePath(ecs, text.font))) {
		return measured(face, text);
	}
#endif
	return fallbackWidth(text);
}

std::vector<std::string> TextMeasure::wrapPlain(MEcs& ecs, const ecs::CText& probe,
												float maxWidth) {
	std::vector<std::string> lines;
	if (probe.text.empty()) {
		return lines;
	}
	const float limit = std::max(maxWidth, 0.001f);

	auto fits = [&](const std::string& s) {
		ecs::CText t = probe;
		t.text = s;
		return width(ecs, t) <= limit + 1e-5f;
	};

	auto takePrefix = [&](const std::string& word) {
		if (word.empty()) {
			return std::string{};
		}
		if (fits(word)) {
			return word;
		}
		std::string best;
		for (size_t i = 0; i < word.size();) {
			const size_t n = utf8Next(word, i);
			const std::string slice = word.substr(0, n);
			if (!best.empty() && !fits(slice)) {
				break;
			}
			best = slice;
			i = n;
			if (!fits(slice)) {
				break;
			}
		}
		return best.empty() ? word.substr(0, utf8Next(word, 0)) : best;
	};

	std::string line;
	auto flush = [&]() {
		if (!line.empty()) {
			lines.push_back(line);
			line.clear();
		}
	};

	std::string word;
	auto pushWord = [&]() {
		if (word.empty()) {
			return;
		}
		std::string rest = word;
		word.clear();
		while (!rest.empty()) {
			const std::string trial = line.empty() ? rest : line + " " + rest;
			if (fits(trial)) {
				line = trial;
				return;
			}
			if (!line.empty()) {
				flush();
				continue;
			}
			const std::string head = takePrefix(rest);
			if (head.empty()) {
				return;
			}
			lines.push_back(head);
			rest = rest.substr(head.size());
		}
	};

	for (size_t i = 0; i < probe.text.size();) {
		const unsigned char c = static_cast<unsigned char>(probe.text[i]);
		if (c == '\n') {
			pushWord();
			flush();
			++i;
			continue;
		}
		if (isAsciiSpace(c)) {
			pushWord();
			++i;
			continue;
		}
		const size_t n = utf8Next(probe.text, i);
		word.append(probe.text, i, n - i);
		i = n;
	}
	pushWord();
	flush();
	return lines;
}

} // namespace layout
} // namespace rigkit
