#include "StorySerializers.h"

#include "ecs/AddSerializer.h"
#include "CStory.h"
#include "ProjectJson.h"
#include "SerializerHelpers.h"

#include <string>
#include <utility>
#include <vector>

namespace rigkit {
namespace story {
namespace {

using layout::detail::enumIndex;
using layout::detail::enumName;
using layout::detail::writeEntity;
using layout::detail::writeIfChanged;
using layout::detail::writeIfNotEmpty;
using project::addSerializer;
using project::entityIdString;
using project::ordered_json;

struct StoryTag {};

// Index 0 is unused (listKind / breakType default = none, omitted on write).
constexpr const char* kListKinds[] = {nullptr, "bullet", "numbered"};
constexpr const char* kBreakTypes[] = {nullptr, "column", "page", "odd", "even"};

void applyRunStyle(entt::registry& r, entt::entity o, entt::entity target, size_t index, size_t) {
	if (!r.valid(o) || !r.all_of<ecs::CStoryParagraph>(o)) {
		return;
	}
	auto& runs = r.get<ecs::CStoryParagraph>(o).runs;
	if (index < runs.size()) {
		runs[index].style = target;
	}
}

void applyBlockSlot(entt::registry& r, entt::entity o, entt::entity target, size_t index, size_t) {
	if (!r.valid(o) || !r.all_of<ecs::CStoryFlow>(o)) {
		return;
	}
	auto& blocks = r.get<ecs::CStoryFlow>(o).blocks;
	if (index < blocks.size()) {
		blocks[index] = target;
	} else {
		blocks.push_back(target);
	}
}

void applyFlowSlot(entt::registry& r, entt::entity o, entt::entity target, size_t index, size_t) {
	if (!r.valid(o) || !r.all_of<ecs::CStoryBook>(o)) {
		return;
	}
	auto& flows = r.get<ecs::CStoryBook>(o).flows;
	if (index < flows.size()) {
		flows[index] = target;
	} else {
		flows.push_back(target);
	}
}

void applyCellBlock(entt::registry& r, entt::entity o, entt::entity target, size_t index,
					size_t subIndex) {
	if (!r.valid(o) || !r.all_of<ecs::CStoryTable>(o)) {
		return;
	}
	auto& cells = r.get<ecs::CStoryTable>(o).cells;
	if (index < cells.size() && subIndex < cells[index].blocks.size()) {
		cells[index].blocks[subIndex] = target;
	}
}

bool serializeParagraphStyle(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CStoryParagraphStyle>(e)) {
		return false;
	}
	const auto& s = reg.get<ecs::CStoryParagraphStyle>(e);
	writeEntity(j, "basedOn", s.basedOn);
	if (const char* name = enumName(s.listKind, kListKinds)) {
		j["listKind"] = name;
	}
	writeIfChanged(j, "keepWithNext", s.keepWithNext, false);
	writeIfChanged(j, "keepWithPrevious", s.keepWithPrevious, false);
	return true;
}

bool deserializeParagraphStyle(entt::registry& reg, entt::entity e, const ordered_json& j) {
	ecs::CStoryParagraphStyle s;
	layout::detail::stageRef<StoryTag, ecs::CStoryParagraphStyle,
							 &ecs::CStoryParagraphStyle::basedOn>(reg, e, j, "basedOn");
	s.listKind = enumIndex(j.value("listKind", std::string()), kListKinds);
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
	layout::detail::stageRef<StoryTag, ecs::CStoryCharacterStyle,
							 &ecs::CStoryCharacterStyle::basedOn>(reg, e, j, "basedOn");
	reg.emplace_or_replace<ecs::CStoryCharacterStyle>(e, std::move(s));
	return true;
}

bool serializeParagraph(entt::registry& reg, entt::entity e, ordered_json& j) {
	if (!reg.all_of<ecs::CStoryParagraph>(e)) {
		return false;
	}
	const auto& p = reg.get<ecs::CStoryParagraph>(e);
	writeEntity(j, "style", p.style);
	if (const char* name = enumName(p.breakType, kBreakTypes)) {
		j["breakType"] = name;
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
	layout::detail::stageRef<StoryTag, ecs::CStoryParagraph, &ecs::CStoryParagraph::style>(
		reg, e, j, "style");
	const std::string br = j.value("breakType", std::string());
	if (br == "section") {
		// "section" was the pre-contract label for a hard page break.
		p.breakType = 2;
	} else {
		p.breakType = enumIndex(br, kBreakTypes);
	}
	if (j.contains("runs") && j["runs"].is_array()) {
		size_t i = 0;
		for (const auto& row : j["runs"]) {
			ecs::StoryRun r;
			r.text = row.value("text", std::string());
			if (row.contains("style") && row["style"].is_string()) {
				layout::detail::stageIndexedRef<StoryTag>(reg, e, row["style"].get<std::string>(),
														  i, 0, applyRunStyle);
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
	writeIfNotEmpty(j, "alt", img.altText);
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
	layout::detail::stageRef<StoryTag, ecs::CStoryTable, &ecs::CStoryTable::style>(reg, e, j,
																				   "style");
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
				for (const auto& b : row["blocks"]) {
					if (!b.is_string()) {
						continue;
					}
					const size_t bi = c.blocks.size();
					c.blocks.push_back(entt::null);
					layout::detail::stageIndexedRef<StoryTag>(reg, e, b.get<std::string>(), ci, bi,
															  applyCellBlock);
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
		for (const auto& b : j["blocks"]) {
			if (!b.is_string()) {
				continue;
			}
			const size_t slot = f.blocks.size();
			f.blocks.push_back(entt::null);
			layout::detail::stageIndexedRef<StoryTag>(reg, e, b.get<std::string>(), slot, 0,
													  applyBlockSlot);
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
		for (const auto& f : j["flows"]) {
			if (!f.is_string()) {
				continue;
			}
			const size_t slot = b.flows.size();
			b.flows.push_back(entt::null);
			layout::detail::stageIndexedRef<StoryTag>(reg, e, f.get<std::string>(), slot, 0,
													  applyFlowSlot);
		}
	}
	reg.emplace_or_replace<ecs::CStoryBook>(e, std::move(b));
	return true;
}

} // namespace

void clearPendingRefs(entt::registry& reg) {
	layout::detail::clearPendingRefs<StoryTag>(reg);
}

void registerSerializers(project::ComponentSerializerRegistry& registry) {
	addSerializer<ecs::CStoryParagraphStyle>(
		registry, "StoryParagraphStyle", "rig.story.paragraph_style", serializeParagraphStyle,
		deserializeParagraphStyle, {}, {}, resolveContractRefs, clearPendingRefs);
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
	layout::detail::resolvePendingRefs<StoryTag>(reg, idMap);
}

} // namespace story
} // namespace rigkit
