#include "LayoutOps.h"

#include "ecs/MEcs.h"
#include "CAssetRef.h"
#include "CDrawStyle.h"
#include "CEllipse.h"
#include "CGuide.h"
#include "CImageFit.h"
#include "CLayout.h"
#include "CPath.h"
#include "CProject.h"
#include "CRectangle.h"
#include "CRelationship.h"
#include "CStory.h"
#include "CText.h"
#include "CTransform.h"
#include "DocumentEnvelope.h"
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
	if (ecs.hasComponent<ecs::CPath>(e) && !ecs.hasComponent<ecs::CRectangle>(e)) {
		const auto& path = ecs.getComponent<ecs::CPath>(e);
		float lx = 0.f;
		float ly = 0.f;
		float lw = 0.f;
		float lh = 0.f;
		if (!pathLocalBounds(path, lx, ly, lw, lh)) {
			return false;
		}
		float ox = 0.f;
		float oy = 0.f;
		float ang = 0.f;
		if (ecs.hasComponent<ecs::CTransform>(e)) {
			const auto& xf = ecs.getComponent<ecs::CTransform>(e);
			ox = xf.position.x;
			oy = xf.position.y;
			ang = xf.euler.z;
		}
		if (std::fabs(ang) < 1e-6f) {
			x = ox + lx;
			y = oy + ly;
			w = lw;
			h = lh;
			return w > 0.f && h > 0.f;
		}
		const float ca = std::cos(ang);
		const float sa = std::sin(ang);
		auto map = [&](float px, float py, float& qx, float& qy) {
			qx = ox + px * ca - py * sa;
			qy = oy + px * sa + py * ca;
		};
		float minx = 0.f;
		float miny = 0.f;
		float maxx = 0.f;
		float maxy = 0.f;
		bool any = false;
		auto consider = [&](float px, float py) {
			float qx = 0.f;
			float qy = 0.f;
			map(px, py, qx, qy);
			if (!any) {
				minx = maxx = qx;
				miny = maxy = qy;
				any = true;
				return;
			}
			minx = std::min(minx, qx);
			miny = std::min(miny, qy);
			maxx = std::max(maxx, qx);
			maxy = std::max(maxy, qy);
		};
		consider(lx, ly);
		consider(lx + lw, ly);
		consider(lx + lw, ly + lh);
		consider(lx, ly + lh);
		x = minx;
		y = miny;
		w = maxx - minx;
		h = maxy - miny;
		return w > 0.f && h > 0.f;
	}
	if (!ecs.hasComponent<ecs::CRectangle>(e)) {
		if (!ecs.hasComponent<ecs::CEllipse>(e)) {
			return false;
		}
		const auto& el = ecs.getComponent<ecs::CEllipse>(e);
		float cx = el.cx;
		float cy = el.cy;
		float rx = std::fabs(el.rx);
		float ry = std::fabs(el.ry);
		if (ecs.hasComponent<ecs::CTransform>(e)) {
			const auto& xf = ecs.getComponent<ecs::CTransform>(e);
			const float ca = std::cos(xf.euler.z);
			const float sa = std::sin(xf.euler.z);
			const float lx = el.cx * xf.scale.x;
			const float ly = el.cy * xf.scale.y;
			cx = xf.position.x + lx * ca - ly * sa;
			cy = xf.position.y + lx * sa + ly * ca;
			rx *= std::fabs(xf.scale.x);
			ry *= std::fabs(xf.scale.y);
		}
		x = cx - rx;
		y = cy - ry;
		w = rx * 2.f;
		h = ry * 2.f;
		return w > 0.f && h > 0.f;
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
	static const std::vector<std::string> exts = {".png",  ".jpg",	".jpeg", ".tif",
												  ".tiff", ".webp", ".gif",	 ".bmp"};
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
	if (const ecs::CProject* meta = project::documentProject(ecs.registry())) {
		if (!meta->path.empty()) {
			roots.push_back(fs::path(meta->path).parent_path().string());
		}
	}
	return project::resolvePacketAssetPath(roots, path);
}

void imageFrameSize(const ecs::CPage& page, const std::string& path, float& w, float& h) {
	const float defaultW = (page.unit == "mm") ? 50.f : 2.f;
	w = std::max(page.width - page.marginLeft - page.marginRight, defaultW);
	int pw = 0;
	int ph = 0;
	if (rigkit::image::size(path, pw, ph) && pw > 0 && ph > 0) {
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

entt::entity createImageFrameFromPath(MEcs& ecs, entt::entity page, ecs::CPath path,
									  const std::string& assetPath, entt::entity documentLayer) {
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page) || path.empty()) {
		return entt::null;
	}
	float lx = 0.f;
	float ly = 0.f;
	float lw = 0.f;
	float lh = 0.f;
	if (!pathLocalBounds(path, lx, ly, lw, lh)) {
		return entt::null;
	}
	for (auto& cmd : path.commands) {
		using Cmd = ecs::CPath::Cmd;
		if (cmd.type == Cmd::Close) {
			continue;
		}
		cmd.p.x -= lx;
		cmd.p.y -= ly;
		if (cmd.type == Cmd::CubicTo || cmd.type == Cmd::QuadTo) {
			cmd.c1.x -= lx;
			cmd.c1.y -= ly;
		}
		if (cmd.type == Cmd::CubicTo) {
			cmd.c2.x -= lx;
			cmd.c2.y -= ly;
		}
	}
	auto e = ecs.createEntity(assetPath.empty() ? "path-frame" : "image-frame");
	ecs.addComponent(e, path);
	if (!assetPath.empty()) {
		ecs::CAssetRef ref;
		ref.kind = ecs::CAssetRef::Kind::Image;
		ref.path = assetPath;
		ecs.addComponent(e, ref);
		ecs::CImageFit fit;
		fit.fit = ecs::CImageFit::Fit::Contain;
		ecs.addComponent(e, fit);
	} else {
		ecs::CDrawStyle style;
		style.hasStroke = true;
		style.strokeR = 0.35f;
		style.strokeG = 0.38f;
		style.strokeB = 0.45f;
		style.strokeA = 1.f;
		style.strokeWidth = 0.5f;
		ecs.addComponent(e, style);
	}
	ecs::CTransform xf;
	xf.position = {lx, ly, 0.f};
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

std::vector<PageFillSlot> planSpreadFillSlots(MEcs& ecs, std::vector<std::string> paths,
											  int firstPageIndex, int* leftOver) {
	sortImagePathsByName(paths);
	std::vector<PageFillSlot> slots;
	auto pages = documentPagesSorted(ecs);
	const auto runs = documentSpreads(ecs);
	int startRun = 0;
	if (!pages.empty() && !runs.empty()) {
		const int idx = std::clamp(firstPageIndex, 0, static_cast<int>(pages.size()) - 1);
		const auto startPage = pages[static_cast<size_t>(idx)];
		for (int r = 0; r < static_cast<int>(runs.size()); ++r) {
			const auto& run = runs[static_cast<size_t>(r)];
			if (std::find(run.begin(), run.end(), startPage) != run.end()) {
				startRun = r;
				break;
			}
		}
	}
	size_t used = 0;
	for (int r = startRun; r < static_cast<int>(runs.size()) && used < paths.size(); ++r) {
		const auto& run = runs[static_cast<size_t>(r)];
		// Singleton leaves (recto-first page 1) are not a fillable spread.
		if (run.size() < 2) {
			continue;
		}
		const auto left = run.front();
		if (left == entt::null || !ecs.hasComponent<ecs::CPage>(left)) {
			continue;
		}
		slots.push_back({left, paths[used]});
		++used;
	}
	if (leftOver) {
		*leftOver = static_cast<int>(paths.size() - used);
	}
	return slots;
}

entt::entity createSpreadFillFrame(MEcs& ecs, const PageFillSlot& slot,
								   entt::entity documentLayer) {
	if (slot.page == entt::null || !ecs.hasComponent<ecs::CPage>(slot.page)) {
		return entt::null;
	}
	auto leaves = spreadPages(ecs, slot.page);
	if (leaves.size() < 2) {
		return entt::null;
	}
	const auto left = leaves.front();
	const auto right = leaves.back();
	if (!ecs.hasComponent<ecs::CPage>(left) || !ecs.hasComponent<ecs::CPage>(right)) {
		return entt::null;
	}
	const auto& L = ecs.getComponent<ecs::CPage>(left);
	const auto& R = ecs.getComponent<ecs::CPage>(right);
	float trimW = 0.f;
	float maxH = 0.f;
	float bleedT = 0.f;
	float bleedB = 0.f;
	for (auto leaf : leaves) {
		if (!ecs.hasComponent<ecs::CPage>(leaf)) {
			continue;
		}
		const auto& p = ecs.getComponent<ecs::CPage>(leaf);
		trimW += p.width;
		maxH = std::max(maxH, p.height);
		bleedT = std::max(bleedT, p.bleedTop);
		bleedB = std::max(bleedB, p.bleedBottom);
	}
	const float x = -L.bleedLeft;
	const float y = -bleedT;
	const float w = trimW + L.bleedLeft + R.bleedRight;
	const float h = maxH + bleedT + bleedB;
	const auto e = createImageFrame(ecs, left, x, y, w, h, slot.path, documentLayer);
	if (e == entt::null) {
		return e;
	}
	setImageFit(ecs, e, ecs::CImageFit::Fit::Cover);
	return e;
}

bool isCoverSpreadDocument(MEcs& ecs) {
	bool facingOn = false;
	bool allPages = false;
	for (auto e : ecs.view<ecs::CLayoutFacing>()) {
		const auto& f = ecs.getComponent<ecs::CLayoutFacing>(e);
		facingOn = f.enabled;
		allPages = f.allPagesSpread;
		break;
	}
	if (!facingOn || !allPages) {
		return false;
	}
	return documentPagesSorted(ecs).size() >= 3;
}

std::vector<PageFillSlot> planCoverFillSlots(MEcs& ecs, std::vector<std::string> paths,
											 int* leftOver) {
	sortImagePathsByName(paths);
	std::vector<PageFillSlot> slots;
	auto pages = documentPagesSorted(ecs);
	if (pages.empty() || paths.empty()) {
		if (leftOver) {
			*leftOver = static_cast<int>(paths.size());
		}
		return slots;
	}
	slots.push_back({pages.front(), paths.front()});
	if (leftOver) {
		*leftOver = static_cast<int>(paths.size() - 1);
	}
	return slots;
}

entt::entity createCoverFillFrame(MEcs& ecs, const PageFillSlot& slot, entt::entity documentLayer) {
	if (slot.page == entt::null || !ecs.hasComponent<ecs::CPage>(slot.page)) {
		return entt::null;
	}
	auto leaves = spreadPages(ecs, slot.page);
	if (leaves.size() < 2) {
		leaves = documentPagesSorted(ecs);
	}
	if (leaves.empty()) {
		return entt::null;
	}
	const auto left = leaves.front();
	const auto right = leaves.back();
	if (!ecs.hasComponent<ecs::CPage>(left) || !ecs.hasComponent<ecs::CPage>(right)) {
		return entt::null;
	}
	const auto& L = ecs.getComponent<ecs::CPage>(left);
	const auto& R = ecs.getComponent<ecs::CPage>(right);
	float trimW = 0.f;
	float maxH = 0.f;
	float bleedT = 0.f;
	float bleedB = 0.f;
	for (auto leaf : leaves) {
		if (!ecs.hasComponent<ecs::CPage>(leaf)) {
			continue;
		}
		const auto& p = ecs.getComponent<ecs::CPage>(leaf);
		trimW += p.width;
		maxH = std::max(maxH, p.height);
		bleedT = std::max(bleedT, p.bleedTop);
		bleedB = std::max(bleedB, p.bleedBottom);
	}
	const float x = -L.bleedLeft;
	const float y = -bleedT;
	const float w = trimW + L.bleedLeft + R.bleedRight;
	const float h = maxH + bleedT + bleedB;
	const auto e = createImageFrame(ecs, left, x, y, w, h, slot.path, documentLayer);
	if (e == entt::null) {
		return e;
	}
	setImageFit(ecs, e, ecs::CImageFit::Fit::Cover);
	return e;
}

namespace {

float inchesToPageUnit(const ecs::CPage& page, float inches) {
	if (page.unit == "mm") {
		return inches * 25.4f;
	}
	if (page.unit == "in") {
		return inches;
	}
	return inches * 72.f; // px / pt
}

bool pageHasVerticalGuideAt(MEcs& ecs, entt::entity page, float position, float tol) {
	for (auto e : ecs.view<ecs::CGuide>()) {
		if (!ecs.hasComponent<ecs::CRelationship>(e)) {
			continue;
		}
		if (ecs.getComponent<ecs::CRelationship>(e).parent != page) {
			continue;
		}
		const auto& g = ecs.getComponent<ecs::CGuide>(e);
		if (g.vertical && std::fabs(g.position - position) <= tol) {
			return true;
		}
	}
	return false;
}

} // namespace

void ensureGutterKeepOutGuides(MEcs& ecs, float keepOutInches) {
	bool facingOn = false;
	int binding = 0;
	documentFacing(ecs, facingOn, binding);
	(void)binding;
	if (!facingOn) {
		return;
	}
	auto guideLayer = findDocumentLayerByName(ecs, "Guides");
	if (guideLayer == entt::null) {
		guideLayer =
			createDocumentLayer(ecs, "Guides", nextDocumentLayerOrder(ecs), 0.45f, 0.70f, 0.55f);
		tagEntity(ecs, guideLayer, "guide");
	} else if (!entityHasTag(ecs, guideLayer, "guide")) {
		tagEntity(ecs, guideLayer, "guide");
	}

	for (const auto& run : documentSpreads(ecs)) {
		if (run.size() < 2) {
			continue;
		}
		for (size_t i = 0; i + 1 < run.size(); ++i) {
			const auto left = run[i];
			const auto right = run[i + 1];
			if (!ecs.hasComponent<ecs::CPage>(left) || !ecs.hasComponent<ecs::CPage>(right)) {
				continue;
			}
			const auto& L = ecs.getComponent<ecs::CPage>(left);
			const auto& R = ecs.getComponent<ecs::CPage>(right);
			const float keepL = inchesToPageUnit(L, keepOutInches);
			const float keepR = inchesToPageUnit(R, keepOutInches);
			const float leftPos = L.width - keepL;
			const float rightPos = keepR;
			const float tol = 0.01f * std::max(1.f, keepL);
			if (leftPos > 0.f && !pageHasVerticalGuideAt(ecs, left, leftPos, tol)) {
				createGuide(ecs, left, true, leftPos, guideLayer);
			}
			if (rightPos < R.width && !pageHasVerticalGuideAt(ecs, right, rightPos, tol)) {
				createGuide(ecs, right, true, rightPos, guideLayer);
			}
		}
	}
}

bool textFrameInGutterKeepOut(MEcs& ecs, entt::entity frame, float keepOutInches) {
	if (!isTextFrameEntity(ecs, frame)) {
		return false;
	}
	const auto page = pageOf(ecs, frame);
	if (page == entt::null || !ecs.hasComponent<ecs::CPage>(page)) {
		return false;
	}
	bool facingOn = false;
	int binding = 0;
	documentFacing(ecs, facingOn, binding);
	(void)binding;
	if (!facingOn) {
		return false;
	}
	const float inches = keepOutInches < 0.f ? 0.375f : keepOutInches;
	const auto& sheet = ecs.getComponent<ecs::CPage>(page);
	const float keep = inchesToPageUnit(sheet, inches);
	float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
	if (!itemFootprint(ecs, frame, x, y, w, h)) {
		return false;
	}
	const auto spread = spreadPages(ecs, page);
	if (spread.size() < 2) {
		// Consecutive-pair fallback used by place-onto-spreads.
		auto pages = documentPagesSorted(ecs);
		int idx = -1;
		for (int i = 0; i < static_cast<int>(pages.size()); ++i) {
			if (pages[static_cast<size_t>(i)] == page) {
				idx = i;
				break;
			}
		}
		if (idx < 0) {
			return false;
		}
		const bool leftLeaf = (idx % 2) == 0;
		if (leftLeaf) {
			return x + w > sheet.width - keep;
		}
		return x < keep;
	}
	const bool leftLeaf = (spread.front() == page);
	if (leftLeaf) {
		return x + w > sheet.width - keep;
	}
	return x < keep;
}

namespace {

/// Pixel size of one resolved link, stored on the image frame. Not serialized.
/// A new resolved path replaces it. The file at that path is not watched.
struct LinkedImageSize {
	std::string path;
	int w = 0;
	int h = 0;
};

bool linkedImagePixels(MEcs& ecs, entt::entity e, const std::string& refPath, int& w, int& h) {
	w = 0;
	h = 0;
	const std::string resolved = resolvePlacedImagePath(ecs, refPath);
	if (resolved.empty()) {
		return false;
	}
	if (ecs.hasComponent<LinkedImageSize>(e)) {
		const auto& known = ecs.getComponent<LinkedImageSize>(e);
		if (known.path == resolved) {
			w = known.w;
			h = known.h;
			return w > 0 && h > 0;
		}
	}
	LinkedImageSize measured;
	measured.path = resolved;
	rigkit::image::size(resolved, measured.w, measured.h);
	if (ecs.hasComponent<LinkedImageSize>(e)) {
		ecs.getComponent<LinkedImageSize>(e) = measured;
	} else {
		ecs.addComponent(e, measured);
	}
	w = measured.w;
	h = measured.h;
	return w > 0 && h > 0;
}

} // namespace

float imagePxPerLocal(MEcs& ecs, entt::entity e) {
	const std::string unit = pageUnitOf(ecs, e);
	if (unit == "mm") {
		return static_cast<float>(72.0 / 25.4);
	}
	if (unit == "in") {
		return 72.f;
	}
	// px / pt: one local unit is one PDF point.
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
	if (!linkedImagePixels(ecs, e, ref.path, iw, ih)) {
		return false;
	}
	if (pixelWidth) {
		*pixelWidth = iw;
	}
	ecs::CImageFit fit;
	if (ecs.hasComponent<ecs::CImageFit>(e)) {
		fit = ecs.getComponent<ecs::CImageFit>(e);
	}
	float boxW = 0.f;
	float boxH = 0.f;
	if (ecs.hasComponent<ecs::CRectangle>(e)) {
		const auto& rect = ecs.getComponent<ecs::CRectangle>(e);
		boxW = rect.width;
		boxH = rect.height;
	} else if (ecs.hasComponent<ecs::CPath>(e)) {
		float bx = 0.f;
		float by = 0.f;
		if (!pathLocalBounds(ecs.getComponent<ecs::CPath>(e), bx, by, boxW, boxH)) {
			return false;
		}
	} else {
		return false;
	}
	const float pxPerLocal = imagePxPerLocal(ecs, e);
	const auto place = ecs::resolveImageContent(boxW, boxH, static_cast<float>(iw),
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
	if (!linkedImagePixels(ecs, e, ref.path, iw, ih)) {
		return false;
	}
	ecs::CImageFit fit;
	if (ecs.hasComponent<ecs::CImageFit>(e)) {
		fit = ecs.getComponent<ecs::CImageFit>(e);
	}
	float boxW = 0.f;
	float boxH = 0.f;
	if (ecs.hasComponent<ecs::CRectangle>(e)) {
		const auto& rect = ecs.getComponent<ecs::CRectangle>(e);
		boxW = rect.width;
		boxH = rect.height;
	} else if (ecs.hasComponent<ecs::CPath>(e)) {
		float bx = 0.f;
		float by = 0.f;
		if (!pathLocalBounds(ecs.getComponent<ecs::CPath>(e), bx, by, boxW, boxH)) {
			return false;
		}
	} else {
		return false;
	}
	out = ecs::resolveImageContent(boxW, boxH, static_cast<float>(iw), static_cast<float>(ih), fit,
								   imagePxPerLocal(ecs, e));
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
	for (fs::recursive_directory_iterator
			 it(fs::path(folder), fs::directory_options::skip_permission_denied, ec),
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

std::vector<entt::entity> collectTextFrameInk(MEcs& ecs, entt::entity frame) {
	std::vector<entt::entity> out;
	if (!isTextFrameEntity(ecs, frame)) {
		return out;
	}
	float fx = 0.f, fy = 0.f, fw = 0.f, fh = 0.f;
	if (!framePageBounds(ecs, frame, fx, fy, fw, fh)) {
		return out;
	}
	const auto page = pageOf(ecs, frame);
	bool tagged = false;
	for (auto e : ecs.view<CLayoutBake>()) {
		if (e == frame || ecs.getComponent<CLayoutBake>(e).frame != frame) {
			continue;
		}
		out.push_back(e);
		tagged = true;
	}
	if (tagged) {
		return out;
	}
	// Legacy compose had no frame tag — associate by footprint on this page.
	for (auto e : ecs.view<CLayoutBake, ecs::CTransform>()) {
		if (e == frame || pageOf(ecs, e) != page) {
			continue;
		}
		// Master stamps carry CLayoutBake on the shape itself; skip those.
		if (ecs.hasComponent<ecs::CRectangle>(e) && ecs.hasComponent<CLayoutMasterItem>(e)) {
			continue;
		}
		const auto& xf = ecs.getComponent<ecs::CTransform>(e);
		float px = xf.position.x;
		float py = xf.position.y;
		const float w = ecs.getComponent<CLayoutBake>(e).width;
		if (w > 0.f) {
			px += w * 0.5f;
		}
		py += 0.05f;
		if (px >= fx && px <= fx + fw && py >= fy && py <= fy + fh) {
			out.push_back(e);
		}
	}
	return out;
}

void translateTextFrameInk(MEcs& ecs, const std::vector<entt::entity>& ink, float dx, float dy) {
	if (std::abs(dx) < 1e-12f && std::abs(dy) < 1e-12f) {
		return;
	}
	for (auto e : ink) {
		if (e == entt::null || !ecs.registry().valid(e) || !ecs.hasComponent<ecs::CTransform>(e)) {
			continue;
		}
		auto& xf = ecs.getComponent<ecs::CTransform>(e);
		xf.position.x += dx;
		xf.position.y += dy;
	}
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
