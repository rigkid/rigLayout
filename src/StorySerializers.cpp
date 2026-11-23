#include "StorySerializers.h"

#include "AddSerializer.h"
#include "CStory.h"
#include "EntityIdRemap.h"
#include "ProjectJson.h"

#include <utility>
#include <vector>

namespace rigkit {
namespace story {
namespace {

using project::addSerializer;
using project::entityIdFromString;
using project::entityIdString;
using project::EntityIdMap;
using project::ordered_json;

struct PendingRef {
	entt::entity owner{entt::null};
	std::string field;
	std::string id;
	size_t index = 0;	 ///< run / cell / block index
	size_t subIndex = 0; ///< nested (e.g. cell block)
};

/// Refs staged by one load. Lives in the loading registry's context (per registry,
/// never process-wide). Cleared at load start and erased once resolveContractRefs has run.
struct StoryPendingRefs {
	std::vector<PendingRef> refs;
};

entt::entity parseEntityRef(entt::registry& reg, entt::entity owner, const std::string& field, const std::string& id,
							size_t index = 0, size_t subIndex = 0) {
	if (id.empty()) {
		return entt::null;
	}
	// Always stage through pending: raw eN ids may carry recycled version bits
	// that only become valid after applyContractEntityResolutions / remap.
	reg.ctx().emplace<StoryPendingRefs>().refs.push_back({owner, field, id, index, subIndex});
	return entt::null;
}

entt::entity lookup(const std::unordered_map<std::string, entt::entity>& idMap,
					const std::string& id) {
	auto it = idMap.find(id);
	return it == idMap.end() ? entt::null : it->second;
}

void writeEntity(ordered_json& j, const char* key, entt::entity e) {
	if (e != entt::null) {
		j[key] = entityIdString(e);
	}
}

bool serializeParagraphStyle(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CStoryParagraphStyle>(e)) {
		return false;
	}
	const auto& s = reg.get<ecs::CStoryParagraphStyle>(e);
	writeEntity(j, "basedOn", s.basedOn);
	if (s.listKind == 1) {
		j["listKind"] = "bullet";
	} else if (s.listKind == 2) {
		j["listKind"] = "numbered";
	}
	if (s.keepWithNext) {
		j["keepWithNext"] = true;
	}
	if (s.keepWithPrevious) {
		j["keepWithPrevious"] = true;
	}
	return true;
}

bool deserializeParagraphStyle(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CStoryParagraphStyle s;
	if (j.contains("basedOn") && j["basedOn"].is_string()) {
		s.basedOn = parseEntityRef(reg, e, "basedOn", j["basedOn"].get<std::string>());
	}
	const std::string list = j.value("listKind", std::string());
	if (list == "bullet") {
		s.listKind = 1;
	} else if (list == "numbered") {
		s.listKind = 2;
	}
	s.keepWithNext = j.value("keepWithNext", false);
	s.keepWithPrevious = j.value("keepWithPrevious", false);
	reg.emplace_or_replace<ecs::CStoryParagraphStyle>(e, std::move(s));
	return true;
}

bool serializeCharacterStyle(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CStoryCharacterStyle>(e)) {
		return false;
	}
	writeEntity(j, "basedOn", reg.get<ecs::CStoryCharacterStyle>(e).basedOn);
	return true;
}

bool deserializeCharacterStyle(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CStoryCharacterStyle s;
	if (j.contains("basedOn") && j["basedOn"].is_string()) {
		s.basedOn = parseEntityRef(reg, e, "basedOn", j["basedOn"].get<std::string>());
	}
	reg.emplace_or_replace<ecs::CStoryCharacterStyle>(e, std::move(s));
	return true;
}

bool serializeParagraph(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CStoryParagraph>(e)) {
		return false;
	}
	const auto& p = reg.get<ecs::CStoryParagraph>(e);
	writeEntity(j, "style", p.style);
	if (p.breakType == 1) {
		j["breakType"] = "column";
	} else if (p.breakType == 2) {
		j["breakType"] = "page";
	} else if (p.breakType == 3) {
		j["breakType"] = "odd";
	} else if (p.breakType == 4) {
		j["breakType"] = "even";
	}
	auto runs = ordered_json::array();
	for (const auto& r : p.runs) {
		ordered_json row;
		row["text"] = r.text;
		writeEntity(row, "style", r.style);
		runs.push_back(std::move(row));
	}
	j["runs"] = std::move(runs);
	return true;
}

bool deserializeParagraph(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CStoryParagraph p;
	if (j.contains("style") && j["style"].is_string()) {
		p.style = parseEntityRef(reg, e, "style", j["style"].get<std::string>());
	}
	const std::string br = j.value("breakType", std::string());
	if (br == "column") {
		p.breakType = 1;
	} else if (br == "page" || br == "section") {
		// "section" was the pre-contract label for a hard page break.
		p.breakType = 2;
	} else if (br == "odd") {
		p.breakType = 3;
	} else if (br == "even") {
		p.breakType = 4;
	}
	if (j.contains("runs") && j["runs"].is_array()) {
		size_t i = 0;
		for (const auto& row : j["runs"]) {
			ecs::StoryRun r;
			r.text = row.value("text", std::string());
			if (row.contains("style") && row["style"].is_string()) {
				r.style = parseEntityRef(reg, e, "runStyle", row["style"].get<std::string>(), i);
			}
			p.runs.push_back(std::move(r));
			++i;
		}
	}
	reg.emplace_or_replace<ecs::CStoryParagraph>(e, std::move(p));
	return true;
}

bool serializeImage(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CStoryImage>(e)) {
		return false;
	}
	const auto& img = reg.get<ecs::CStoryImage>(e);
	j["path"] = img.path;
	if (!img.altText.empty()) {
		j["alt"] = img.altText;
	}
	if (img.width > 0.f) {
		j["width"] = img.width;
	}
	if (img.height > 0.f) {
		j["height"] = img.height;
	}
	return true;
}

bool deserializeImage(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CStoryImage img;
	img.path = j.value("path", std::string());
	img.altText = j.value("alt", std::string());
	img.width = j.value("width", 0.f);
	img.height = j.value("height", 0.f);
	reg.emplace_or_replace<ecs::CStoryImage>(e, std::move(img));
	return true;
}

bool serializeTable(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CStoryTable>(e)) {
		return false;
	}
	const auto& t = reg.get<ecs::CStoryTable>(e);
	j["columnCount"] = t.columnCount;
	if (t.headerRowCount > 0) {
		j["headerRowCount"] = t.headerRowCount;
	}
	if (t.footerRowCount > 0) {
		j["footerRowCount"] = t.footerRowCount;
	}
	if (t.style != entt::null) {
		j["style"] = entityIdString(t.style);
	}
	if (!t.columnWidths.empty()) {
		auto widths = ordered_json::array();
		for (float w : t.columnWidths) {
			widths.push_back(w);
		}
		j["columnWidths"] = std::move(widths);
	}
	if (!t.rowHeights.empty()) {
		auto heights = ordered_json::array();
		for (float h : t.rowHeights) {
			heights.push_back(h);
		}
		j["rowHeights"] = std::move(heights);
	}
	auto cells = ordered_json::array();
	for (const auto& c : t.cells) {
		ordered_json row;
		row["column"] = c.column;
		row["row"] = c.row;
		if (c.columnSpan != 1) {
			row["columnSpan"] = c.columnSpan;
		}
		if (c.rowSpan != 1) {
			row["rowSpan"] = c.rowSpan;
		}
		if (!c.blocks.empty()) {
			auto blocks = ordered_json::array();
			for (auto b : c.blocks) {
				blocks.push_back(entityIdString(b));
			}
			row["blocks"] = std::move(blocks);
		}
		cells.push_back(std::move(row));
	}
	j["cells"] = std::move(cells);
	return true;
}

bool deserializeTable(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CStoryTable t;
	t.columnCount = j.value("columnCount", t.columnCount);
	t.headerRowCount = j.value("headerRowCount", t.headerRowCount);
	t.footerRowCount = j.value("footerRowCount", t.footerRowCount);
	if (j.contains("style") && j["style"].is_string()) {
		t.style = parseEntityRef(reg, e, "tableStyle", j["style"].get<std::string>());
	}
	if (j.contains("columnWidths") && j["columnWidths"].is_array()) {
		for (const auto& w : j["columnWidths"]) {
			if (w.is_number()) {
				t.columnWidths.push_back(w.get<float>());
			}
		}
	}
	if (j.contains("rowHeights") && j["rowHeights"].is_array()) {
		for (const auto& h : j["rowHeights"]) {
			if (h.is_number()) {
				t.rowHeights.push_back(h.get<float>());
			}
		}
	}
	if (j.contains("cells") && j["cells"].is_array()) {
		size_t ci = 0;
		for (const auto& row : j["cells"]) {
			ecs::StoryCell c;
			c.column = row.value("column", 0);
			c.row = row.value("row", 0);
			c.columnSpan = row.value("columnSpan", 1);
			c.rowSpan = row.value("rowSpan", 1);
			if (row.contains("blocks") && row["blocks"].is_array()) {
				size_t bi = 0;
				for (const auto& b : row["blocks"]) {
					if (b.is_string()) {
						c.blocks.push_back(
							parseEntityRef(reg, e, "cellBlock", b.get<std::string>(), ci, bi));
					}
					++bi;
				}
			}
			t.cells.push_back(std::move(c));
			++ci;
		}
	}
	reg.emplace_or_replace<ecs::CStoryTable>(e, std::move(t));
	return true;
}

bool serializeFlow(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CStoryFlow>(e)) {
		return false;
	}
	const auto& f = reg.get<ecs::CStoryFlow>(e);
	auto blocks = ordered_json::array();
	for (auto b : f.blocks) {
		blocks.push_back(entityIdString(b));
	}
	j["blocks"] = std::move(blocks);
	return true;
}

bool deserializeFlow(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CStoryFlow f;
	if (j.contains("blocks") && j["blocks"].is_array()) {
		size_t i = 0;
		for (const auto& b : j["blocks"]) {
			if (b.is_string()) {
				f.blocks.push_back(parseEntityRef(reg, e, "block", b.get<std::string>(), i));
			}
			++i;
		}
	}
	reg.emplace_or_replace<ecs::CStoryFlow>(e, std::move(f));
	return true;
}

bool serializeBook(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CStoryBook>(e)) {
		return false;
	}
	const auto& b = reg.get<ecs::CStoryBook>(e);
	auto flows = ordered_json::array();
	for (auto f : b.flows) {
		flows.push_back(entityIdString(f));
	}
	j["flows"] = std::move(flows);
	return true;
}

bool deserializeBook(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CStoryBook b;
	if (j.contains("flows") && j["flows"].is_array()) {
		size_t i = 0;
		for (const auto& f : j["flows"]) {
			if (f.is_string()) {
				b.flows.push_back(parseEntityRef(reg, e, "flow", f.get<std::string>(), i));
			}
			++i;
		}
	}
	reg.emplace_or_replace<ecs::CStoryBook>(e, std::move(b));
	return true;
}

void remapViaEntityIdMap(entt::registry& reg, const EntityIdMap& idMap) {
	auto mapOne = [&](entt::entity& e) {
		if (e == entt::null) {
			return;
		}
		const auto it = idMap.find(static_cast<std::uint32_t>(e));
		e = (it != idMap.end()) ? it->second : entt::null;
	};
	for (auto entity : reg.view<ecs::CStoryParagraphStyle>()) {
		mapOne(reg.get<ecs::CStoryParagraphStyle>(entity).basedOn);
	}
	for (auto entity : reg.view<ecs::CStoryCharacterStyle>()) {
		mapOne(reg.get<ecs::CStoryCharacterStyle>(entity).basedOn);
	}
	for (auto entity : reg.view<ecs::CStoryParagraph>()) {
		auto& p = reg.get<ecs::CStoryParagraph>(entity);
		mapOne(p.style);
		for (auto& r : p.runs) {
			mapOne(r.style);
		}
	}
	for (auto entity : reg.view<ecs::CStoryTable>()) {
		auto& table = reg.get<ecs::CStoryTable>(entity);
		mapOne(table.style);
		for (auto& c : table.cells) {
			for (auto& b : c.blocks) {
				mapOne(b);
			}
		}
	}
	for (auto entity : reg.view<ecs::CStoryFlow>()) {
		for (auto& b : reg.get<ecs::CStoryFlow>(entity).blocks) {
			mapOne(b);
		}
	}
	for (auto entity : reg.view<ecs::CStoryBook>()) {
		for (auto& f : reg.get<ecs::CStoryBook>(entity).flows) {
			mapOne(f);
		}
	}
}

} // namespace

void clearPendingRefs(entt::registry& reg) { reg.ctx().erase<StoryPendingRefs>(); }

void registerSerializers(project::ComponentSerializerRegistry& registry) {
	addSerializer<ecs::CStoryParagraphStyle>(registry, "StoryParagraphStyle",
											 "rig.story.paragraph_style", serializeParagraphStyle,
											 deserializeParagraphStyle, remapViaEntityIdMap, {},
											 resolveContractRefs, clearPendingRefs);
	addSerializer<ecs::CStoryCharacterStyle>(registry, "StoryCharacterStyle",
											 "rig.story.character_style", serializeCharacterStyle,
											 deserializeCharacterStyle);
	addSerializer<ecs::CStoryParagraph>(registry, "StoryParagraph", "rig.story.paragraph",
										serializeParagraph, deserializeParagraph);
	addSerializer<ecs::CStoryImage>(registry, "StoryImage", "rig.story.image", serializeImage,
									deserializeImage);
	addSerializer<ecs::CStoryTable>(registry, "StoryTable", "rig.story.table", serializeTable,
									deserializeTable);
	addSerializer<ecs::CStoryFlow>(registry, "StoryFlow", "rig.story.flow", serializeFlow,
								   deserializeFlow);
	addSerializer<ecs::CStoryBook>(registry, "StoryBook", "rig.story.book", serializeBook,
								   deserializeBook);
}

void resolveContractRefs(entt::registry& reg,
						 const std::unordered_map<std::string, entt::entity>& idMap) {
	const auto* staged = reg.ctx().find<StoryPendingRefs>();
	if (staged == nullptr) {
		return;
	}
	for (const auto& ref : staged->refs) {
		const auto target = lookup(idMap, ref.id);
		if (target == entt::null || !reg.valid(ref.owner)) {
			continue;
		}
		if (ref.field == "basedOn") {
			if (reg.all_of<ecs::CStoryParagraphStyle>(ref.owner)) {
				reg.get<ecs::CStoryParagraphStyle>(ref.owner).basedOn = target;
			}
			if (reg.all_of<ecs::CStoryCharacterStyle>(ref.owner)) {
				reg.get<ecs::CStoryCharacterStyle>(ref.owner).basedOn = target;
			}
		} else if (ref.field == "style" && reg.all_of<ecs::CStoryParagraph>(ref.owner)) {
			reg.get<ecs::CStoryParagraph>(ref.owner).style = target;
		} else if (ref.field == "runStyle" && reg.all_of<ecs::CStoryParagraph>(ref.owner)) {
			auto& runs = reg.get<ecs::CStoryParagraph>(ref.owner).runs;
			if (ref.index < runs.size()) {
				runs[ref.index].style = target;
			}
		} else if (ref.field == "block" && reg.all_of<ecs::CStoryFlow>(ref.owner)) {
			auto& blocks = reg.get<ecs::CStoryFlow>(ref.owner).blocks;
			if (ref.index < blocks.size()) {
				blocks[ref.index] = target;
			} else {
				blocks.push_back(target);
			}
		} else if (ref.field == "flow" && reg.all_of<ecs::CStoryBook>(ref.owner)) {
			auto& flows = reg.get<ecs::CStoryBook>(ref.owner).flows;
			if (ref.index < flows.size()) {
				flows[ref.index] = target;
			} else {
				flows.push_back(target);
			}
		} else if (ref.field == "tableStyle" && reg.all_of<ecs::CStoryTable>(ref.owner)) {
			reg.get<ecs::CStoryTable>(ref.owner).style = target;
		} else if (ref.field == "cellBlock" && reg.all_of<ecs::CStoryTable>(ref.owner)) {
			auto& cells = reg.get<ecs::CStoryTable>(ref.owner).cells;
			if (ref.index < cells.size() && ref.subIndex < cells[ref.index].blocks.size()) {
				cells[ref.index].blocks[ref.subIndex] = target;
			}
		}
	}
	reg.ctx().erase<StoryPendingRefs>();
}

} // namespace story
} // namespace rigkit
