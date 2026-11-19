#include "LayoutOps.h"

#include "ecs/MEcs.h"
#include "CAssetRef.h"
#include "CGuide.h"
#include "CImageFit.h"
#include "CLayout.h"
#include "CProject.h"
#include "CRectangle.h"
#include "CRelationship.h"
#include "CStory.h"
#include "CText.h"
#include "CTransform.h"
#include "Image.h"
#include "LayoutLayers.h"
#include "Rigz.h"
#include "rig/pages.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <unordered_map>

namespace rigkit {
namespace layout {

namespace fs = std::filesystem;

namespace {

std::string lowerAscii(std::string s) {
	for (char& c : s) {
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return s;
}

/// Filename compare that reads digit runs as numbers: img2 sorts before img10.
bool naturalLess(const std::string& a, const std::string& b) {
	size_t i = 0;
	size_t j = 0;
	while (i < a.size() && j < b.size()) {
		const unsigned char ca = static_cast<unsigned char>(a[i]);
		const unsigned char cb = static_cast<unsigned char>(b[j]);
		if (std::isdigit(ca) && std::isdigit(cb)) {
			size_t ie = i;
			size_t je = j;
			while (ie < a.size() && std::isdigit(static_cast<unsigned char>(a[ie]))) {
				++ie;
			}
			while (je < b.size() && std::isdigit(static_cast<unsigned char>(b[je]))) {
				++je;
			}
			size_t is = i;
			size_t js = j;
			while (is + 1 < ie && a[is] == '0') {
				++is;
			}
			while (js + 1 < je && b[js] == '0') {
				++js;
			}
			const size_t la = ie - is;
			const size_t lb = je - js;
			if (la != lb) {
				return la < lb;
			}
			const int c = a.compare(is, la, b, js, lb);
			if (c != 0) {
				return c < 0;
			}
			i = ie;
			j = je;
			continue;
		}
		if (ca != cb) {
			return ca < cb;
		}
		++i;
		++j;
	}
	return (a.size() - i) < (b.size() - j);
}

int pageOrderIndex(entt::entity page) {
	const int n = rig::pageCount();
	for (int i = 0; i < n; ++i) {
		if (rig::pageEntity(i) == page) {
			return i;
		}
	}
	return 0;
}

} // namespace

entt::entity pageOf(MEcs& ecs, entt::entity e) {
	auto cur = e;
	int guard = 0;
	while (cur != entt::null && guard++ < 64) {
		if (ecs.hasComponent<ecs::CPage>(cur)) {
			return cur;
		}
		if (!ecs.hasComponent<ecs::CRelationship>(cur)) {
			break;
		}
		cur = ecs.getComponent<ecs::CRelationship>(cur).parent;
	}
	return entt::null;
}

bool framePageBounds(MEcs& ecs, entt::entity e, float& x, float& y, float& w, float& h) {
	if (!ecs.hasComponent<ecs::CRectangle>(e)) {
		return false;
	}
	const auto& rect = ecs.getComponent<ecs::CRectangle>(e);
	w = rect.width;
	h = rect.height;
	x = rect.x;
	y = rect.y;
	if (ecs.hasComponent<ecs::CTransform>(e)) {
		const auto& xf = ecs.getComponent<ecs::CTransform>(e);
		if (rect.x == 0.f && rect.y == 0.f) {
			x = xf.position.x;
			y = xf.position.y;
		} else if (std::abs(rect.x - xf.position.x) < 1e-5f &&
				   std::abs(rect.y - xf.position.y) < 1e-5f) {
			x = rect.x;
			y = rect.y;
		} else {
			x = xf.position.x + rect.x;
			y = xf.position.y + rect.y;
		}
	}
	return w > 0.f && h > 0.f;
}

bool itemFootprint(MEcs& ecs, entt::entity item, float& x, float& y, float& w, float& h) {
	return framePageBounds(ecs, item, x, y, w, h);
}

void unlinkFrameFromChains(MEcs& ecs, entt::entity e) {
	for (auto chain : ecs.view<ecs::CLayoutFrameChain>()) {
		auto& frames = ecs.getComponent<ecs::CLayoutFrameChain>(chain).frames;
		frames.erase(std::remove(frames.begin(), frames.end(), e), frames.end());
	}
}

void destroyPlacedFrame(MEcs& ecs, entt::entity e) {
	if (e == entt::null || !ecs.registry().valid(e)) {
		return;
	}
	unlinkFrameFromChains(ecs, e);
	ecs.destroyEntity(e);
}

entt::entity createGuide(MEcs& ecs, entt::entity page, bool vertical, float position,
						 entt::entity documentLayer) {
	if (page == entt::null) {
		return entt::null;
	}
	auto e = ecs.createEntity(vertical ? "guide-v" : "guide-h");
	ecs::CGuide guide;
	guide.vertical = vertical;
	guide.position = position;
	ecs.addComponent(e, guide);
	ecs.addComponent(e, ecs::CRelationship{page});
	attachItemToPageLayer(ecs, e, page, documentLayer);
	return e;
}

// ---- Image frames --------------------------------------------------------------------

bool isPlaceableImagePath(const std::string& path) {
	const std::string ext = lowerAscii(fs::path(path).extension().string());
	for (const auto& known : placeableImageExtensions()) {
		if (ext == known) {
			return true;
		}
	}
	return false;
}

const std::vector<std::string>& placeableImageExtensions() {
	static const std::vector<std::string> exts = {".png",  ".jpg",  ".jpeg", ".tif",
												  ".tiff", ".webp", ".gif",  ".bmp"};
	return exts;
}

void sortImagePathsByName(std::vector<std::string>& paths) {
	std::stable_sort(paths.begin(), paths.end(), [](const std::string& a, const std::string& b) {
		return naturalLess(lowerAscii(fs::path(a).filename().string()),
						   lowerAscii(fs::path(b).filename().string()));
	});
}

std::string resolvePlacedImagePath(MEcs& ecs, const std::string& path) {
	if (path.empty()) {
		return {};
	}
	std::vector<std::string> roots;
	for (auto e : ecs.view<ecs::CProject>()) {
		const auto& meta = ecs.getComponent<ecs::CProject>(e);
		if (meta.path.empty()) {
			continue;
		}
		roots.push_back(fs::path(meta.path).parent_path().string());
	}
	return project::resolvePacketAssetPath(roots, path);
}

void imageFrameSize(const ecs::CPage& page, const std::string& path, float& w, float& h) {
	const float defaultW = (page.unit == "mm") ? 50.f : 2.f;
	w = std::max(page.width - page.marginLeft - page.marginRight, defaultW);
	int pw = 0;
	int ph = 0;
	if (rig::image::sizeCached(path, pw, ph) && pw > 0 && ph > 0) {
		h = w * (static_cast<float>(ph) / static_cast<float>(pw));
		const float maxH = std::max(page.height - page.marginTop - page.marginBottom, h);
		if (h > maxH) {
			w *= maxH / h;
			h = maxH;
		}
		return;
	}
	h = w * 0.75f;
}

entt::entity createImageFrame(MEcs& ecs, entt::entity page, float x, float y, float w, float h,
							  const std::string& path, entt::entity documentLayer) {
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page) || path.empty()) {
		return entt::null;
	}
	auto e = ecs.createEntity("image-frame");
	ecs::CRectangle rect;
	rect.x = 0.f;
	rect.y = 0.f;
	rect.width = w;
	rect.height = h;
	ecs.addComponent(e, rect);
	ecs::CAssetRef ref;
	ref.kind = ecs::CAssetRef::Kind::Image;
	ref.path = path;
	ecs.addComponent(e, ref);
	ecs::CImageFit fit;
	fit.fit = ecs::CImageFit::Fit::Contain;
	ecs.addComponent(e, fit);
	ecs::CTransform xf;
	xf.position = {x, y, 0.f};
	ecs.addComponent(e, xf);
	ecs.addComponent(e, ecs::CRelationship{page});
	attachItemToPageLayer(ecs, e, page, documentLayer);
	return e;
}

entt::entity createImageFrameAtPoint(MEcs& ecs, entt::entity page, float px, float py,
									 const std::string& path, entt::entity documentLayer) {
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return entt::null;
	}
	const auto& sheet = ecs.getComponent<ecs::CPage>(page);
	float w = 0.f;
	float h = 0.f;
	imageFrameSize(sheet, path, w, h);
	float x = px - w * 0.5f;
	float y = py - h * 0.5f;
	x = std::max(0.f, std::min(x, sheet.width - w));
	y = std::max(0.f, std::min(y, sheet.height - h));
	return createImageFrame(ecs, page, x, y, w, h, path, documentLayer);
}

entt::entity createPageFillFrame(MEcs& ecs, const PageFillSlot& slot, entt::entity documentLayer) {
	const auto e = createImageFrame(ecs, slot.page, 0.f, 0.f, 1.f, 1.f, slot.path, documentLayer);
	if (e == entt::null) {
		return e;
	}
	fillFrameToBleed(ecs, e, slot.page);
	setImageFit(ecs, e, ecs::CImageFit::Fit::Cover);
	return e;
}

std::vector<PageFillSlot> planPageFillSlots(MEcs& ecs, std::vector<std::string> paths,
											int firstPageIndex, int* leftOver) {
	sortImagePathsByName(paths);
	std::vector<PageFillSlot> slots;
	const int pageTotal = rig::pageCount();
	int idx = std::max(0, firstPageIndex);
	size_t used = 0;
	for (; used < paths.size() && idx < pageTotal; ++idx) {
		const auto page = rig::pageEntity(idx);
		if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
			continue;
		}
		slots.push_back({page, paths[used]});
		++used;
	}
	if (leftOver) {
		*leftOver = static_cast<int>(paths.size() - used);
	}
	return slots;
}

float imagePxPerLocal(MEcs& ecs, entt::entity e) {
	const auto page = pageOf(ecs, e);
	if (page != entt::null && ecs.hasComponent<ecs::CPage>(page)) {
		const auto& pg = ecs.getComponent<ecs::CPage>(page);
		if (pg.unit == "mm") {
			return static_cast<float>(72.0 / 25.4);
		}
		if (pg.unit == "in") {
			return 72.f;
		}
	}
	return 1.f;
}

bool imageFrameEffectivePpi(MEcs& ecs, entt::entity e, float& ppi, int* pixelWidth) {
	ppi = 0.f;
	if (!isImageFrame(ecs, e)) {
		return false;
	}
	const auto& ref = ecs.getComponent<ecs::CAssetRef>(e);
	int iw = 0;
	int ih = 0;
	if (!rig::image::sizeCached(resolvePlacedImagePath(ecs, ref.path), iw, ih)) {
		return false;
	}
	if (pixelWidth) {
		*pixelWidth = iw;
	}
	ecs::CImageFit fit;
	if (ecs.hasComponent<ecs::CImageFit>(e)) {
		fit = ecs.getComponent<ecs::CImageFit>(e);
	}
	const auto& rect = ecs.getComponent<ecs::CRectangle>(e);
	const float pxPerLocal = imagePxPerLocal(ecs, e);
	const auto place = ecs::resolveImageContent(rect.width, rect.height, static_cast<float>(iw),
												static_cast<float>(ih), fit, pxPerLocal);
	const float unitsPerInch = 72.f / pxPerLocal;
	const float ppiX = ecs::effectiveImagePpi(static_cast<float>(iw), place.width, unitsPerInch);
	const float ppiY = ecs::effectiveImagePpi(static_cast<float>(ih), place.height, unitsPerInch);
	ppi = std::min(ppiX, ppiY);
	return ppi > 0.f;
}

ImagePpiGrade gradeImagePpi(float ppi) {
	if (ppi >= 300.f) {
		return ImagePpiGrade::Ok;
	}
	if (ppi >= 200.f) {
		return ImagePpiGrade::Warn;
	}
	return ImagePpiGrade::Error;
}

bool imageLinkMissing(MEcs& ecs, const std::string& path) {
	if (path.empty()) {
		return true;
	}
	std::error_code ec;
	return !fs::exists(resolvePlacedImagePath(ecs, path), ec);
}

bool imageContentPlacement(MEcs& ecs, entt::entity e, ecs::ImageContentPlacement& out) {
	if (!isImageFrame(ecs, e)) {
		return false;
	}
	const auto& ref = ecs.getComponent<ecs::CAssetRef>(e);
	int iw = 0;
	int ih = 0;
	if (!rig::image::sizeCached(resolvePlacedImagePath(ecs, ref.path), iw, ih)) {
		return false;
	}
	ecs::CImageFit fit;
	if (ecs.hasComponent<ecs::CImageFit>(e)) {
		fit = ecs.getComponent<ecs::CImageFit>(e);
	}
	const auto& rect = ecs.getComponent<ecs::CRectangle>(e);
	out = ecs::resolveImageContent(rect.width, rect.height, static_cast<float>(iw),
								   static_cast<float>(ih), fit, imagePxPerLocal(ecs, e));
	return true;
}

// ---- Relink --------------------------------------------------------------------------

bool setImageLinkPath(MEcs& ecs, entt::entity e, const std::string& path) {
	if (e == entt::null || !ecs.registry().valid(e) || !ecs.hasComponent<ecs::CAssetRef>(e)) {
		return false;
	}
	ecs.getComponent<ecs::CAssetRef>(e).path = path;
	return true;
}

std::vector<ImageRelink> relinkImageFrames(
	MEcs& ecs, const std::vector<std::pair<entt::entity, std::string>>& assignments) {
	std::vector<ImageRelink> changed;
	for (const auto& [e, path] : assignments) {
		if (path.empty() || e == entt::null || !ecs.registry().valid(e) ||
			!ecs.hasComponent<ecs::CAssetRef>(e)) {
			continue;
		}
		auto& ref = ecs.getComponent<ecs::CAssetRef>(e);
		if (ref.kind != ecs::CAssetRef::Kind::Image || ref.path == path) {
			continue;
		}
		changed.push_back({e, ref.path, path});
		ref.path = path;
	}
	return changed;
}

std::vector<std::pair<entt::entity, std::string>> planRelinkFromFolder(MEcs& ecs,
																		const std::string& folder) {
	std::vector<std::pair<entt::entity, std::string>> assignments;
	std::error_code ec;
	if (folder.empty() || !fs::is_directory(fs::path(folder), ec)) {
		return assignments;
	}
	std::unordered_map<std::string, std::string> byName;
	for (fs::recursive_directory_iterator it(
			 fs::path(folder), fs::directory_options::skip_permission_denied, ec),
		 end;
		 !ec && it != end; it.increment(ec)) {
		std::error_code fileEc;
		if (!it->is_regular_file(fileEc) || fileEc) {
			continue;
		}
		// First hit wins, so a file beside the folder root beats one buried deeper.
		byName.emplace(lowerAscii(it->path().filename().string()), it->path().string());
	}
	for (auto e : ecs.view<ecs::CAssetRef>()) {
		const auto& ref = ecs.getComponent<ecs::CAssetRef>(e);
		if (ref.kind != ecs::CAssetRef::Kind::Image || ref.path.empty() ||
			!imageLinkMissing(ecs, ref.path)) {
			continue;
		}
		const auto hit = byName.find(lowerAscii(fs::path(ref.path).filename().string()));
		if (hit != byName.end()) {
			assignments.emplace_back(e, hit->second);
		}
	}
	return assignments;
}

// ---- Text frame merge ----------------------------------------------------------------

bool isTextFrameEntity(MEcs& ecs, entt::entity e) {
	return e != entt::null && ecs.registry().valid(e) &&
		   (ecs.hasComponent<ecs::CTextFrame>(e) ||
			(ecs.hasComponent<ecs::CText>(e) && ecs.hasComponent<ecs::CRectangle>(e)));
}

bool planTextFrameMerge(MEcs& ecs, std::vector<entt::entity> frames, TextFrameMergePlan& out) {
	out = {};
	frames.erase(std::remove_if(frames.begin(), frames.end(),
								[&](entt::entity e) { return !isTextFrameEntity(ecs, e); }),
				 frames.end());
	if (frames.size() < 2) {
		return false;
	}
	std::sort(frames.begin(), frames.end(), [&](entt::entity a, entt::entity b) {
		const int pa = pageOrderIndex(pageOf(ecs, a));
		const int pb = pageOrderIndex(pageOf(ecs, b));
		if (pa != pb) {
			return pa < pb;
		}
		float ax = 0.f, ay = 0.f, aw = 0.f, ah = 0.f;
		float bx = 0.f, by = 0.f, bw = 0.f, bh = 0.f;
		framePageBounds(ecs, a, ax, ay, aw, ah);
		framePageBounds(ecs, b, bx, by, bw, bh);
		if (std::abs(ay - by) > 1e-3f) {
			return ay < by;
		}
		return ax < bx;
	});
	out.keep = frames.front();
	if (ecs.hasComponent<ecs::CText>(out.keep)) {
		out.beforeText = ecs.getComponent<ecs::CText>(out.keep).text;
	}
	out.mergedText = out.beforeText;
	for (size_t i = 1; i < frames.size(); ++i) {
		const auto e = frames[i];
		std::string extra;
		if (ecs.hasComponent<ecs::CText>(e)) {
			extra = ecs.getComponent<ecs::CText>(e).text;
		}
		if (!extra.empty()) {
			if (!out.mergedText.empty() && out.mergedText.back() != '\n') {
				out.mergedText += "\n";
			}
			out.mergedText += extra;
		}
		out.drop.push_back(e);
	}
	return true;
}

void applyTextFrameMerge(MEcs& ecs, const TextFrameMergePlan& plan) {
	if (plan.keep != entt::null && ecs.registry().valid(plan.keep) &&
		ecs.hasComponent<ecs::CText>(plan.keep)) {
		ecs.getComponent<ecs::CText>(plan.keep).text = plan.mergedText;
	}
	for (auto e : plan.drop) {
		destroyPlacedFrame(ecs, e);
	}
}

} // namespace layout
} // namespace rigkit
