#include "project_settings_merge.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "fatcat/source_project_settings.h"
#include "filament_projection.h"
#include "material_context.h"
#include "native_slot_schema.h"
#include "project_layout.h"
#include "project_settings_internal.h"

namespace fatcat::detail {
namespace {

using namespace project_settings_internal;

struct MergeSourceSlot {
    std::uint64_t source_slot_id = 0;
    std::size_t source_slot_index = 0;
    std::uint64_t output_slot_id = 0;
    std::size_t output_slot_index = 0;
    std::string slot_name;
    std::string material_id;
    std::string preview_color;
};

struct MergeProjectSource {
    std::string source_id;
    SourceDialect producer;
    json project;
    std::size_t slot_count = 0;
    std::size_t output_count = 0;
    std::vector<MergeSourceSlot> slots;
    std::vector<std::vector<std::size_t>> outputs_by_source;
    std::optional<ProjectLayout> layout;
};

std::string safe_merge_key(std::string_view key) {
    if (known_native_field(key) || key == "slots" || key == "source_slot_id" ||
        key == "source_slot_index" || key == "source_id")
        return std::string(key);
    return "unknown";
}

[[noreturn]] void merge_error(const MergeProjectSource &source, const std::string &key,
                              SlotDomain domain, const std::string &reason) {
    const auto values = source.project.find(key);
    const auto size = values != source.project.end() && values->is_array() ? values->size() : 0;
    const auto count = source.layout ? source.layout->count : source.slot_count;
    throw_slot_layout_error(source.producer, count, source.output_count, key, domain, size, reason);
}

[[noreturn]] void merge_conflict(const MergeProjectSource &source, const std::string &key, SlotDomain domain) {
    merge_error(source, key, domain, "merged source conflict for " + safe_merge_key(key));
}

struct MergedLogicalSlot {
    std::uint64_t slot_id = 0;
    std::size_t output_index = 0;
    std::string slot_name;
    std::string material_id;
    std::string preview_color;
};

struct MergedProjectResult {
    json project;
    json logical_slots;
    std::size_t slot_count = 0;
};

struct MergeProjectInputs {
    std::vector<MergeProjectSource> sources;
    std::map<std::uint64_t, MergedLogicalSlot> logical_by_id;
    std::map<std::size_t, std::uint64_t> id_by_output_index;
    std::vector<std::map<std::uint64_t, std::size_t>> source_index_by_slot;
};

json source_slot_mappings(const MergeProjectInputs &inputs) {
    json mappings = json::array();
    for (const auto &source : inputs.sources) {
        json mapping = {{"source_id", source.source_id}, {"slots", json::array()}};
        for (const auto &slot : source.slots) {
            mapping["slots"].push_back({{"source_slot_id", slot.source_slot_id},
                {"source_slot_index", slot.source_slot_index},
                {"output_slot_id", slot.output_slot_id},
                {"output_slot_index", slot.output_slot_index}});
        }
        mappings.push_back(std::move(mapping));
    }
    return mappings;
}

const json &merge_required_array(const json &object, std::string_view key,
                                std::string_view context) {
    const json &value = required_member(object, key, context);
    if (!value.is_array() || value.empty()) {
        invalid(std::string(context) + "." + std::string(key) +
                " must be a non-empty array");
    }
    return value;
}

const json &merge_required_object(const json &object, std::string_view key,
                                 std::string_view context) {
    const json &value = required_member(object, key, context);
    if (!value.is_object()) {
        invalid(std::string(context) + "." + std::string(key) + " must be an object");
    }
    return value;
}

std::optional<std::uint64_t> merge_slot_id(const json &object, const std::string &key) {
    const auto it = object.find(key);
    if (it == object.end()) return std::nullopt;
    const auto &value = *it;
    if (value.is_number_unsigned()) return value.get<std::uint64_t>();
    if (value.is_number_integer()) {
        const auto signed_value = value.get<std::int64_t>();
        if (signed_value >= 0) return static_cast<std::uint64_t>(signed_value);
    }
    return std::nullopt;
}

std::uint64_t merge_required_id(const json &object, const std::string &key,
                                const MergeProjectSource &source) {
    const auto id = merge_slot_id(object, key);
    if (!id) merge_error(source, key, SlotDomain::material, "slot mapping must be a non-negative integer");
    return *id;
}

MergeProjectInputs collect_merge_project_inputs(
    const json &first_project, const json &request, const json &dialect,
    const json &machine, const json &plate, std::vector<MergeProjectSource> prepared,
    std::size_t output_count) {
    const json &source_inputs = merge_required_array(request, "merge_sources", "request");

    MergeProjectInputs result;
    result.sources.reserve(source_inputs.size());
    result.source_index_by_slot.resize(source_inputs.size());
    for (std::size_t source_index = 0; source_index < source_inputs.size(); ++source_index) {
        const json &source_input = source_inputs.at(source_index);
        const std::string context = "request.merge_sources[" +
                                    std::to_string(source_index) + "]";
        if (!source_input.is_object()) invalid(context + " must be an object");
        if ((source_index == 0) == source_input.contains("project_settings")) {
            invalid(context + (source_index == 0
                                   ? " must use the base project argument"
                                   : " must include project_settings"));
        }

        auto source = std::move(prepared.at(source_index));
        source.output_count = output_count;
        source.source_id = required_string(source_input, "source_id", context);
        if (source.source_id.empty()) invalid(context + ".source_id must not be empty");
        for (const auto &existing : result.sources) {
            if (existing.source_id == source.source_id) {
                merge_error(source, "source_id", SlotDomain::material, "request.merge_sources contains duplicate source_id");
            }
        }
        source.project = source_index == 0
                             ? first_project
                             : merge_required_object(source_input, "project_settings", context);
        if (!source.layout) {
            // Recorded scalar-per-slot fields may retain inactive template
            // tails. Normalize their declared shape for any source hardware.
            const std::size_t native_slot_count = required_string_array(
                source.project, "filament_settings_id", context).size();
            const json &snapshot = required_member(dialect, "filament_snapshot",
                                                   "package dialect");
            for (const auto &rule : merge_required_array(snapshot, "array_rules",
                                                         "filament snapshot")) {
                if (required_string(rule, "selection", "filament array rule") != "default" ||
                    required_member(rule, "group_size", "filament array rule") != 1) {
                    continue;
                }
                for (const auto &key : required_string_array(rule, "keys", "filament array rule")) {
                    if (source.project.contains(key) && source.project.at(key).is_array() &&
                        source.project.at(key).size() > native_slot_count) {
                        source.project[key].erase(source.project[key].begin() + native_slot_count,
                                                  source.project[key].end());
                    }
                }
            }
            const std::string difference_key = required_string(
                snapshot, "difference_list_key", "filament snapshot");
            if (source.project.contains(difference_key) &&
                source.project.at(difference_key).is_array() &&
                source.project.at(difference_key).size() == 1) {
                const auto expected_entries = native_slot_count +
                    snapshot.value("filament_slot_offset", std::size_t(0)) +
                    snapshot.value("trailing_entry_count", std::size_t(0));
                for (std::size_t index = 1; index < expected_entries; ++index) {
                    source.project[difference_key].push_back("");
                }
            }
        }
        try {
            validate_slots(source.project, source.slot_count);
        } catch (const ProjectSettingsError &error) {
            const auto message = std::string_view(error.what());
            for (const char *key : {"filament_type", "filament_vendor", "filament_colour", "filament_multi_colour",
                                    "filament_ids", "filament_compatible_printers", "filament_settings_id"}) {
                if (message.find(key) != message.npos) merge_error(source, key, SlotDomain::material, error.what());
            }
            throw;
        }
        validate_source_hardware(source.project, machine);
        validate_preserved_build_plate(source.project, plate);

        const json &slot_inputs = merge_required_array(source_input, "slots", context);
        std::set<std::uint64_t> source_slot_ids;
        std::set<std::size_t> source_slot_indexes;
        for (std::size_t slot_index = 0; slot_index < slot_inputs.size(); ++slot_index) {
            const json &slot_input = slot_inputs.at(slot_index);
            const std::string slot_context = context + ".slots[" +
                                             std::to_string(slot_index) + "]";
            if (!slot_input.is_object()) merge_error(source, "slots", SlotDomain::material, "slot mapping must be an object");
            MergeSourceSlot slot;
            slot.source_slot_id = merge_required_id(slot_input, "source_slot_id", source);
            slot.source_slot_index = slot_input.contains("source_slot_index")
                                         ? static_cast<std::size_t>(merge_required_id(
                                               slot_input, "source_slot_index", source))
                                         : slot_index;
            slot.output_slot_id = slot.source_slot_id;
            if (slot.source_slot_index >= source.slot_count) {
                merge_error(source, "source_slot_index", SlotDomain::material, "source slot index is outside the project arrays");
            }
            slot.slot_name = required_string(slot_input, "slot_name", slot_context);
            slot.material_id = required_string(slot_input, "material_id", slot_context);
            slot.preview_color = required_string(slot_input, "preview_color", slot_context);
            if (!source_slot_ids.insert(slot.source_slot_id).second ||
                !source_slot_indexes.insert(slot.source_slot_index).second) {
                merge_error(source, "source_slot_index", SlotDomain::material, "duplicate source or output slot mapping");
            }

            const MergedLogicalSlot identity{
                slot.output_slot_id, 0, slot.slot_name,
                slot.material_id, slot.preview_color};
            const auto existing = result.logical_by_id.find(slot.output_slot_id);
            if (existing == result.logical_by_id.end()) {
                result.logical_by_id.emplace(slot.output_slot_id, identity);
            } else if (existing->second.material_id != slot.material_id ||
                       existing->second.preview_color != slot.preview_color) {
                merge_error(source, "source_slot_id", SlotDomain::material, "merged output slot has conflicting material_id or color");
            }
            result.source_index_by_slot[source_index][slot.output_slot_id] =
                slot.source_slot_index;
            source.slots.push_back(std::move(slot));
        }
        result.sources.push_back(std::move(source));
    }

    std::size_t output_index = 0;
    for (auto &[slot_id, identity] : result.logical_by_id) {
        identity.output_index = output_index;
        result.id_by_output_index.emplace(output_index++, slot_id);
    }
    for (auto &source : result.sources) {
        source.outputs_by_source.resize(source.slot_count);
        for (auto &slot : source.slots) {
            slot.output_slot_index = result.logical_by_id.at(slot.output_slot_id).output_index;
            source.outputs_by_source[slot.source_slot_index].push_back(slot.output_slot_index);
        }
    }

    const json &snapshot = required_member(dialect, "filament_snapshot", "package dialect");
    const json &rules = merge_required_array(snapshot, "array_rules", "filament snapshot");
    std::set<std::string> slot_array_keys;
    for (const auto &rule : rules) {
        for (const auto &key : required_string_array(rule, "keys", "filament array rule")) {
            if (!slot_array_keys.insert(key).second) {
                invalid("target filament array rules contain duplicate key '" + key + "'");
            }
        }
    }
    const std::string difference_key =
        required_string(snapshot, "difference_list_key", "filament snapshot");
    // Slot fields are projected below; layout and project labels are generated
    // for the merged document. Every other source setting must agree: this
    // dialect has no contract allowing arbitrary process fields on objects.
    auto projected_keys = slot_array_keys;
    for (const auto &source : result.sources) if (source.layout) {
        for (const auto &[key, field] : source.layout->fields) projected_keys.insert(key);
    }
    projected_keys.insert({difference_key, "print_settings_id", "name", "inherits",
                           "version", "from", "type", "is_custom_defined",
                           "default_filament_profile", "inherits_group", "compatible_machine_expression_group",
                           "compatible_process_expression_group"});
    const auto &tower = required_member(dialect, "wipe_tower", "package dialect");
    for (const auto *field : {"x_key", "y_key", "width_key", "rotation_key"}) {
        if (tower.contains(field)) projected_keys.insert(tower.at(field).get<std::string>());
    }
    const auto &baseline = result.sources.front();
    for (std::size_t i = 1; i < result.sources.size(); ++i) {
        const auto &source = result.sources.at(i);
        std::set<std::string> keys;
        for (const auto &[key, value] : baseline.project.items()) keys.insert(key);
        for (const auto &[key, value] : source.project.items()) keys.insert(key);
        for (const auto &key : keys) {
            if (projected_keys.count(key)) continue;
            if (!baseline.project.contains(key) || !source.project.contains(key) ||
                baseline.project.at(key) != source.project.at(key)) {
                merge_error(source, key, SlotDomain::scoped, "merged sources have conflicting project setting '" +
                            safe_merge_key(key) + "'; use matching process settings or export separate projects");
            }
        }
    }
    return result;
}

std::size_t merge_group_width(const json &project, const std::string &key,
                              std::size_t slot_count, std::size_t group_size,
                              bool matrix, const MergeProjectSource &source) {
    const auto domain = matrix ? SlotDomain::matrix : SlotDomain::owner;
    const auto value = project.find(key);
    if (value == project.end() || !value->is_array())
        throw_slot_layout_error(source.producer, source.slot_count, source.output_count,
                                key, domain, 0, "source must supply a slot array");
    const std::size_t base_width = matrix ? slot_count * slot_count : slot_count;
    if (value->size() == base_width) return 1;
    if (group_size > 1 && value->size() == base_width * group_size) return group_size;
    throw_slot_layout_error(source.producer, source.slot_count, source.output_count,
                            key, domain, value->size(), "source does not match the target's declared slot shape");
}

json merged_colour_values(const MergeProjectInputs &inputs, const std::string &key,
                          std::vector<std::set<std::string>> &colour_overrides) {
    const std::size_t output_count = inputs.logical_by_id.size();
    json colors = json::array();
    for (std::size_t output_index = 0; output_index < output_count; ++output_index) {
        const auto slot_id = inputs.id_by_output_index.at(output_index);
        const auto &identity = inputs.logical_by_id.at(slot_id);
        colors.push_back(identity.preview_color);
        for (std::size_t source_index = 0;
             source_index < inputs.sources.size(); ++source_index) {
            const auto mapped = inputs.source_index_by_slot[source_index].find(slot_id);
            if (mapped == inputs.source_index_by_slot[source_index].end()) continue;
            const auto &source = inputs.sources[source_index];
            if (!source.project.contains(key)) {
                colour_overrides[output_index].insert(key);
                continue;
            }
            const json &source_colors = source.project.at(key);
            if (!source_colors.is_array() || mapped->second >= source_colors.size()) {
                merge_error(source, key, SlotDomain::material, "source does not contain a mapped source slot");
            }
            if (source_colors.at(mapped->second) != identity.preview_color) {
                colour_overrides[output_index].insert(key);
            }
        }
    }
    return colors;
}

json merged_slot_indices(const MergeProjectInputs &inputs, const std::string &key,
                         std::size_t group_size) {
    const std::size_t output_count = inputs.logical_by_id.size();
    json values = json::array();
    for (std::size_t i = 0; i < output_count; ++i) {
        const auto id = inputs.id_by_output_index.at(i);
        std::optional<std::size_t> width;
        for (std::size_t j = 0; j < inputs.sources.size(); ++j) {
            const auto slot = inputs.source_index_by_slot[j].find(id);
            if (slot == inputs.source_index_by_slot[j].end()) continue;
            const auto &source = inputs.sources[j];
            if (source.layout && !source.layout->fields.count(key))
                merge_error(source, key, SlotDomain::owner, "missing slot owner table");
            const auto candidate = source.layout
                ? source.layout->range(key, slot->second).size
                : merge_group_width(source.project, key, source.slot_count, group_size, false, source);
            if (width && *width != candidate) merge_conflict(source, key, SlotDomain::owner);
            width = candidate;
        }
        for (std::size_t variant = 0; variant < width.value(); ++variant) values.push_back(std::to_string(i + 1));
    }
    return values;
}

json merged_transition_matrix(const MergeProjectInputs &inputs, const std::string &key,
                              std::size_t group_size, const json &defaults) {
    const std::size_t output_count = inputs.logical_by_id.size();
    const auto native = std::find_if(inputs.sources.begin(), inputs.sources.end(),
                                     [](const auto &source) { return source.layout.has_value(); });
    std::optional<std::size_t> output_width;
    json values = json::array();
    for (std::size_t row = 0; row < output_count; ++row) {
        const auto row_id = inputs.id_by_output_index.at(row);
        for (std::size_t column = 0; column < output_count; ++column) {
            const auto column_id = inputs.id_by_output_index.at(column);
            std::optional<std::vector<json>> chosen;
            for (std::size_t source_index = 0;
                 source_index < inputs.sources.size(); ++source_index) {
                const auto row_source = inputs.source_index_by_slot[source_index].find(row_id);
                const auto column_source = inputs.source_index_by_slot[source_index].find(column_id);
                if (row_source == inputs.source_index_by_slot[source_index].end() ||
                    column_source == inputs.source_index_by_slot[source_index].end()) {
                    continue;
                }
                const auto &source = inputs.sources[source_index];
                if (!source.project.contains(key)) {
                    if (defaults.contains(key)) continue;
                    merge_error(source, key, SlotDomain::matrix, "merged source is missing matrix");
                }
                const auto width = source.layout ? source.layout->extruders : merge_group_width(
                    source.project, key, source.slot_count, group_size, true, source);
                if (output_width && *output_width != width) {
                    merge_error(source, key, SlotDomain::matrix, "different source matrix plane counts");
                }
                if (!output_width) {
                    values = json::array_t(output_count * output_count * width);
                }
                output_width = width;
                const json &matrix = source.project.at(key);
                std::vector<json> candidate;
                for (std::size_t nozzle = 0; nozzle < width; ++nozzle) {
                    const auto index = nozzle * source.slot_count * source.slot_count +
                                       row_source->second * source.slot_count + column_source->second;
                    candidate.push_back(matrix.at(index));
                }
                if (chosen && *chosen != candidate) {
                    merge_conflict(source, key, SlotDomain::matrix);
                }
                chosen = std::move(candidate);
            }
            if (!chosen && defaults.contains(key)) {
                const auto width = merge_group_width(defaults, key, output_count,
                    group_size, true, inputs.sources.front());
                if (native != inputs.sources.end() && width != native->layout->extruders)
                    native->layout->fail(key, SlotDomain::matrix, defaults.at(key).size(),
                                         "native transition defaults must cover every physical extruder");
                if (output_width && *output_width != width)
                    merge_error(inputs.sources.front(), key, SlotDomain::matrix, "native transition default width differs from source");
                if (!output_width) values = json::array_t(output_count * output_count * width);
                output_width = width;
                std::vector<json> candidate;
                for (std::size_t nozzle = 0; nozzle < width; ++nozzle) {
                    candidate.push_back(defaults.at(key).at(nozzle * output_count * output_count + row * output_count + column));
                }
                chosen = std::move(candidate);
            }
            if (!chosen) {
                merge_error(inputs.sources.front(), key, SlotDomain::matrix,
                            "no source contains both global slots needed for merged matrix");
            }
            for (std::size_t nozzle = 0; nozzle < chosen->size(); ++nozzle) {
                const auto index = nozzle * output_count * output_count + row * output_count + column;
                values.at(index) = chosen->at(nozzle);
            }
        }
    }
    return values;
}

json merged_material_values(const MergeProjectInputs &inputs, const std::string &key,
                            const json &rule, std::size_t group_size, bool variable_group,
                            std::vector<std::set<std::string>> &colour_overrides,
                            const json &defaults, const MaterialContext &materials) {
    const std::size_t output_count = inputs.logical_by_id.size();
    std::vector<std::vector<json>> merged_values(output_count);
    std::vector<MaterialLayout> legacy_layouts(inputs.sources.size());
    bool expanded_short_variant = false;
    bool common_singleton = true;
    std::optional<json> singleton_value;
    std::optional<SlotDomain> native_domain;
    for (std::size_t i = 0; i < inputs.sources.size(); ++i) {
        const auto &source = inputs.sources[i];
        if (!source.project.contains(key)) continue;
        if (source.layout) {
            const auto field = source.layout->fields.find(key);
            if (field == source.layout->fields.end())
                merge_error(source, key, SlotDomain::material, "source field has no compatible material layout");
            if (native_domain && *native_domain != field->second.domain)
                merge_error(source, key, field->second.domain, "source field has different slot domains");
            native_domain = field->second.domain;
            if (*native_domain == SlotDomain::device && inputs.sources.size() == 1 &&
                output_count == source.slot_count &&
                std::all_of(source.slots.begin(), source.slots.end(), [](const auto &slot) {
                    return slot.source_slot_index == slot.output_slot_index;
                })) return source.project.at(key);
        } else {
            legacy_layouts[i] = materials.layout(source.project, key, source.slot_count,
                rule.value("broadcast_singleton", false), group_size, variable_group);
        }
    }
    const auto domain = native_domain.value_or(SlotDomain::material);
    for (std::size_t output_index = 0; output_index < output_count; ++output_index) {
        const auto output_id = inputs.id_by_output_index.at(output_index);
        for (std::size_t source_index = 0;
             source_index < inputs.sources.size(); ++source_index) {
            const auto mapped = inputs.source_index_by_slot[source_index].find(output_id);
            if (mapped == inputs.source_index_by_slot[source_index].end()) continue;
            const auto &source = inputs.sources[source_index];
            if (!source.project.contains(key)) {
                if (defaults.contains(key)) continue;
                merge_error(source, key, domain, "merged source is missing slot field");
            }
            const json &array = source.project.at(key);
            const auto range = source.layout ? source.layout->range(key, mapped->second)
                                             : legacy_layouts[source_index].slots.at(mapped->second);
            std::vector<json> candidate(array.begin() + range.begin, array.begin() + range.begin + range.size);
            if (source.layout && source.layout->fields.at(key).domain == SlotDomain::variant) {
                const auto &fields = source.layout->fields;
                auto owners = fields.find("filament_self_index");
                if (owners == fields.end()) owners = fields.find("filament_extruder_variant");
                if (candidate.size() != 1) common_singleton = false;
                else {
                    if (!singleton_value) singleton_value = candidate.front();
                    else if (*singleton_value != candidate.front()) common_singleton = false;
                    if (owners != fields.end()) {
                        const auto width = owners->second.layout.slots.at(mapped->second).size;
                        if (width > 1) {
                            // Parsing already proved a uniform compact source representation.
                            // Compare effective rows before deduplicating a logical slot.
                            const json value = candidate.front();
                            candidate.resize(width, value);
                            expanded_short_variant = true;
                        }
                    }
                }
            }
            for (auto &value : candidate) {
                if (key == "filament_mixed_components" && source.layout)
                    value = source.layout->remap_components(value, source.outputs_by_source);
                // A source may store a real multi-colour description here.
                // Only a mirror of its plain preview colour follows a new
                // global preview colour; independent source values survive.
                if (key == "filament_multi_colour" &&
                    source.project.contains("filament_colour") &&
                    value == source.project.at("filament_colour").at(mapped->second)) {
                    const auto &colour = inputs.logical_by_id.at(output_id).preview_color;
                    if (value != colour) colour_overrides[output_index].insert(key);
                    value = colour;
                }
            }
            if (!merged_values[output_index].empty() &&
                merged_values[output_index] != candidate) {
                merge_conflict(source, key, domain);
            }
            if (merged_values[output_index].empty()) {
                merged_values[output_index] = std::move(candidate);
            }
        }
        if (merged_values[output_index].empty() && defaults.contains(key)) {
            const auto layout = materials.layout(defaults, key, output_count,
                rule.value("broadcast_singleton", false), group_size, variable_group);
            merged_values[output_index] = layout.group(defaults.at(key), output_index).get<std::vector<json>>();
        }
        if (merged_values[output_index].empty()) {
            merge_error(inputs.sources.front(), key, domain, "no source supplies the merged slot field");
        }
    }
    json values = json::array();
    for (const auto &slot_values : merged_values) {
        if (expanded_short_variant && common_singleton) values.push_back(slot_values.front());
        else for (const auto &value : slot_values) values.push_back(value);
    }
    return values;
}

bool source_matrices_cover_all_pairs(const MergeProjectInputs &inputs) {
    for (const auto &[row, row_slot] : inputs.logical_by_id) {
        for (const auto &[column, column_slot] : inputs.logical_by_id) {
            bool supplied = false;
            for (std::size_t index = 0; index < inputs.sources.size(); ++index) {
                const auto &slots = inputs.source_index_by_slot[index];
                if (inputs.sources[index].project.contains("flush_volumes_matrix") &&
                    slots.count(row) && slots.count(column)) {
                    supplied = true;
                    break;
                }
            }
            if (!supplied) return false;
        }
    }
    return true;
}

json merge_transition_defaults(const json &request, const json &machine,
                               const json &dialect, const MergeProjectInputs &inputs, const MaterialContext &materials) {
    json defaults;
    if (request.contains("merge_default_project")) {
        defaults = merge_required_object(request, "merge_default_project", "request");
        validate_source_hardware(defaults, machine);
    }
    if (!dialect.contains("flush_volume_defaults")) return defaults;
    if (defaults.is_null()) defaults = machine;
    const auto count = inputs.logical_by_id.size();
    const bool derive_matrix = !defaults.contains("flush_volumes_matrix") &&
        !source_matrices_cover_all_pairs(inputs);
    complete_native_flush_defaults(defaults, dialect, count);
    const auto &rules = dialect.at("filament_snapshot").at("array_rules");
    for (const auto &rule : rules) {
        if (!contains_string(rule.at("keys"), "flush_volumes_vector")) continue;
        std::vector<std::set<std::string>> colour_overrides(count);
        defaults["flush_volumes_vector"] = merged_material_values(
            inputs, "flush_volumes_vector", rule, rule.at("group_size").get<std::size_t>(),
            true, colour_overrides, defaults, materials);
        break;
    }
    if (derive_matrix) {
        // Cross-source transitions use the selected source load/unload values.
        // A caller's explicit transition matrix remains the fallback unchanged.
        defaults.erase("flush_volumes_matrix");
        complete_native_flush_defaults(defaults, dialect, count);
    }
    return defaults;
}

// A missing or empty native registration is the schema default for every slot.
std::vector<std::string> scoped_entries(const MergeProjectSource &source, const std::string &key,
                                        std::size_t prefix, std::size_t trailing,
                                        bool legacy_singleton = false) {
    const auto it = source.project.find(key);
    const auto expected = prefix + source.slot_count + trailing;
    if (it == source.project.end() || (it->is_array() && it->empty())) return std::vector<std::string>(expected);
    if (!it->is_array() || !std::all_of(it->begin(), it->end(), [](const json &v) { return v.is_string(); }))
        merge_error(source, key, SlotDomain::scoped, "scoped registration must contain text entries");
    auto entries = it->get<std::vector<std::string>>();
    if (legacy_singleton && entries.size() == 1 && (!source.layout || source.layout->source.slicer != "BambuStudio"))
        entries.resize(expected);
    if (key == "compatible_machine_expression_group" && trailing && entries.size() == expected - 1)
        entries.emplace_back();  // The compact native encoding omits the empty printer condition.
    if (entries.size() != expected)
        merge_error(source, key, SlotDomain::scoped, "mismatched scoped registration slot count");
    return entries;
}

void merge_scoped_group(json &project, const MergeProjectInputs &inputs, const std::string &key,
                        std::size_t prefix, std::size_t trailing) {
    bool any_nonempty = false;
    for (const auto &source : inputs.sources) {
        const auto it = source.project.find(key);
        if (it == source.project.end() || it->empty()) continue;
        any_nonempty = true;
        if (key == "compatible_machine_expression_group" && it->size() == source.slot_count + 2) trailing = 1;
    }
    if (!any_nonempty) return;
    std::optional<std::pair<std::string, std::string>> endpoints;
    std::vector<std::optional<std::string>> materials(inputs.logical_by_id.size());
    for (const auto &source : inputs.sources) {
        const auto entries = scoped_entries(source, key, prefix, trailing);
        const auto current = std::make_pair(prefix ? entries.front() : "", trailing ? entries.back() : "");
        if (endpoints && *endpoints != current)
            merge_error(source, key, SlotDomain::scoped, "merged sources have different process or machine inheritance");
        endpoints = current;
        for (const auto &slot : source.slots) {
            auto &chosen = materials.at(slot.output_slot_index);
            const auto &value = entries.at(slot.source_slot_index + prefix);
            if (chosen && *chosen != value) merge_conflict(source, key, SlotDomain::scoped);
            chosen = value;
        }
    }
    json merged = json::array();
    if (prefix) merged.push_back(endpoints->first);
    for (const auto &material : materials) merged.push_back(material.value());
    if (trailing) merged.push_back(endpoints->second);
    project[key] = std::move(merged);
}

MergedProjectResult compose_merged_slot_arrays(const MergeProjectInputs &inputs,
                                               const json &dialect,
                                               const json &defaults, const MaterialContext &materials) {
    const std::size_t output_count = inputs.logical_by_id.size();
    json project = inputs.sources.front().project;
    std::vector<std::set<std::string>> colour_overrides(output_count);
    const json &snapshot = required_member(dialect, "filament_snapshot", "package dialect");
    const json &rules = merge_required_array(snapshot, "array_rules", "filament snapshot");
    const json merged_preserve_first_source_keys = snapshot.value(
        "merged_preserve_first_source_keys", json::array());
    merge_scoped_group(project, inputs, "inherits_group", 1, 1);
    merge_scoped_group(project, inputs, "compatible_machine_expression_group", 1, 0);
    merge_scoped_group(project, inputs, "compatible_process_expression_group", 0, 0);
    std::vector<std::string> directory;
    for (const auto &source : inputs.sources) if (source.layout) {
        for (const auto &name : source.layout->directory) {
            if (std::find(directory.begin(), directory.end(), name) == directory.end()) directory.push_back(name);
        }
    }
    if (!directory.empty()) {
        json entries = json::array();
        for (const auto &name : directory) {
            MaterialLayout output;
            for (const auto &[id, logical] : inputs.logical_by_id) {
                std::optional<std::size_t> width;
                for (std::size_t i = 0; i < inputs.sources.size(); ++i) {
                    const auto found = inputs.source_index_by_slot[i].find(id);
                    if (found == inputs.source_index_by_slot[i].end()) continue;
                    const auto &source = inputs.sources[i];
                    if (!source.layout || !source.layout->fields.count(name))
                        merge_error(source, name, SlotDomain::device, "merged source is missing device field");
                    const auto w = source.layout->range(name, found->second).size;
                    if (width && *width != w) source.layout->fail(name, SlotDomain::device, w, "conflicting device widths");
                    width = w;
                }
                output.slots.push_back({0, width.value()});
            }
            entries.push_back(encode_device_widths(name, output));
        }
        project["filament_dev_value_count"] = std::move(entries);
    }

    for (const auto &rule : rules) {
        const std::string selection = required_string(rule, "selection", "filament array rule");
        const auto group_value = required_member(rule, "group_size", "filament array rule");
        if (!group_value.is_number_unsigned() || group_value.get<std::size_t>() == 0) {
            invalid("filament array rule group_size must be a positive integer");
        }
        const std::size_t group_size = group_value.get<std::size_t>();
        if (selection != "default" && selection != "default_or_group" &&
            selection != "group" && selection != "matrix" && selection != "slot_index") {
            invalid("unsupported target filament array selection '" + selection + "'");
        }

        for (const auto &key : required_string_array(rule, "keys", "filament array rule")) {
            const bool material_group = required_member(
                rule, "material_source_override", "filament array rule").get<bool>();
            if (key == "compatible_process_expression_group" || contains_string(merged_preserve_first_source_keys, key)) {
                continue;
            }
            bool any_source_has_key = false;
            for (const auto &source : inputs.sources) {
                any_source_has_key = any_source_has_key || source.project.contains(key);
            }
            if (key == "filament_colour") {
                project[key] = merged_colour_values(inputs, key, colour_overrides);
                continue;
            }

            const bool transition_default = defaults.contains(key) &&
                (selection == "matrix" || key == "flush_volumes_vector");
            if (!any_source_has_key && !transition_default) {
                project.erase(key);
                continue;
            }

            if (selection == "slot_index") {
                project[key] = merged_slot_indices(inputs, key, group_size);
                continue;
            }

            if (selection == "matrix") {
                project[key] = merged_transition_matrix(inputs, key, group_size, defaults);
                continue;
            }

            project[key] = merged_material_values(
                inputs, key, rule, group_size,
                material_group && selection == "default_or_group", colour_overrides,
                key == "flush_volumes_vector" ? defaults : json(), materials);
        }
    }

    const auto offset_value = required_member(snapshot, "filament_slot_offset",
                                              "filament snapshot");
    const auto trailing_value = required_member(snapshot, "trailing_entry_count",
                                                "filament snapshot");
    if (!offset_value.is_number_unsigned() || !trailing_value.is_number_unsigned()) {
        invalid("filament snapshot offsets must be non-negative integers");
    }
    const std::size_t offset = offset_value.get<std::size_t>();
    const std::size_t trailing = trailing_value.get<std::size_t>();
    const std::string difference_key =
        required_string(snapshot, "difference_list_key", "filament snapshot");
    const bool colour_changed = std::any_of(colour_overrides.begin(), colour_overrides.end(),
                                            [](const auto &changed) { return !changed.empty(); });
    const bool any_differences = colour_changed || std::any_of(inputs.sources.begin(), inputs.sources.end(),
        [&](const auto &source) {
            const auto values = source.project.find(difference_key);
            return values != source.project.end() && !values->empty();
        });
    // Older Flash projects use one shared entry; native exports retain the
    // process + material slots + machine tail and use the regular remapping.
    const bool singleton_differences =
        snapshot.value("merged_difference_list_singleton", false) &&
        std::all_of(inputs.sources.begin(), inputs.sources.end(),
                    [&](const MergeProjectSource &source) {
                        const auto entries = source.project.find(difference_key);
                        return entries != source.project.end() && entries->is_array() &&
                               entries->size() == 1;
                    });
    if (any_differences && singleton_differences && !colour_changed) {
        const auto baseline = difference_tokens(string_array(inputs.sources.front().project.at(difference_key),
                                                            "merge source differences").front());
        for (const auto &source : inputs.sources) {
            const auto tokens = difference_tokens(string_array(source.project.at(difference_key), "merge source differences").front());
            if (tokens != baseline) merge_conflict(source, difference_key, SlotDomain::scoped);
        }
        project[difference_key] = inputs.sources.front().project.at(difference_key);
    } else if (any_differences) {
        std::vector<std::string> prefix;
        std::vector<std::string> tail;
        bool have_baseline = false;
        std::vector<std::optional<std::set<std::string>>> slot_differences(output_count);
        for (const auto &source : inputs.sources) {
            const auto entries = scoped_entries(source, difference_key, offset, trailing,
                                                snapshot.value("merged_difference_list_singleton", false));
            std::vector<std::string> current_prefix(entries.begin(), entries.begin() + offset);
            std::vector<std::string> current_tail(entries.end() - trailing, entries.end());
            if (!have_baseline) {
                prefix = std::move(current_prefix);
                tail = std::move(current_tail);
                have_baseline = true;
            } else {
                const auto same_tokens = [](const auto &left, const auto &right) {
                    return difference_tokens(left) == difference_tokens(right);
                };
                if (!std::equal(prefix.begin(), prefix.end(), current_prefix.begin(), same_tokens) ||
                    !std::equal(tail.begin(), tail.end(), current_tail.begin(), same_tokens))
                    merge_error(source, difference_key, SlotDomain::scoped,
                                "merged sources have different process or machine-tail difference entries");
            }
            for (const auto &slot : source.slots) {
                auto &chosen = slot_differences[slot.output_slot_index];
                const auto tokens = difference_tokens(entries.at(offset + slot.source_slot_index));
                if (chosen && *chosen != tokens) {
                    merge_conflict(source, difference_key, SlotDomain::scoped);
                }
                chosen = tokens;
            }
        }
        json differences = json::array();
        for (const auto &entry : prefix) differences.push_back(entry);
        for (std::size_t output_index = 0; output_index < output_count; ++output_index) {
            if (!slot_differences[output_index]) {
                invalid("no source supplies difference registrations for merged slot " +
                        std::to_string(inputs.id_by_output_index.at(output_index)));
            }
            auto tokens = *slot_differences[output_index];
            tokens.insert(colour_overrides[output_index].begin(),
                          colour_overrides[output_index].end());
            differences.push_back(render_difference_tokens(tokens));
        }
        for (const auto &entry : tail) differences.push_back(entry);
        project[difference_key] = std::move(differences);
    }

    if (!snapshot.value("merged_preserve_default_filament_profile", false) &&
        project.contains("default_filament_profile") &&
        project.contains("filament_settings_id") &&
        project.at("filament_settings_id").is_array() &&
        !project.at("filament_settings_id").empty()) {
        const json original = project.at("default_filament_profile");
        const json identity = project.at("filament_settings_id").at(0);
        if (original.is_array() && !original.empty()) {
            project["default_filament_profile"][0] = identity;
        } else if (original.is_string()) {
            project["default_filament_profile"] = identity;
        }
        if (project.at("default_filament_profile") != original && any_differences) {
            record_machine_override(project, snapshot, output_count,
                                    "default_filament_profile");
        }
    }

    json logical_slots = json::array();
    for (std::size_t index = 0; index < output_count; ++index) {
        const auto &slot = inputs.logical_by_id.at(inputs.id_by_output_index.at(index));
        logical_slots.push_back({{"slot_id", slot.slot_id},
                                 {"slot_name", slot.slot_name},
                                 {"preview_color", slot.preview_color},
                                 {"material_id", slot.material_id}});
    }
    return {std::move(project), std::move(logical_slots), output_count};
}

}  // namespace

MergedProjectSettings merge_project_settings(
    json project, const json &request, const json &dialect,
    const json &machine, const json &plate, const MaterialContext &materials) {
    const auto &snapshot = required_member(dialect, "filament_snapshot", "package dialect");
    json merge_request = request;
    const auto &entries = merge_required_array(merge_request, "merge_sources", "request");
    std::set<std::uint64_t> output_ids;
    for (const auto &entry : entries) {
        for (const auto &slot : merge_required_array(entry, "slots", "merge source")) {
            if (const auto id = merge_slot_id(slot, "source_slot_id")) output_ids.insert(*id);
        }
    }
    json merge_dialect = dialect;
    auto &rules = merge_dialect["filament_snapshot"]["array_rules"];
    rules = json::array();
    std::set<std::string> keys;
    std::vector<MergeProjectSource> prepared(entries.size());
    const auto add_rule = [&](const std::string &key, const char *selection, std::size_t width) {
        if (keys.insert(key).second) {
            rules.push_back({{"keys", {key}}, {"selection", selection}, {"group_size", width},
                             {"material_source_override", true}});
        }
    };
    for (std::size_t i = 0; i < entries.size(); ++i) {
        auto &entry = merge_request.at("merge_sources").at(i);
        if (i > 0) merge_required_object(entry, "project_settings", "merge source");
        auto &input = i == 0 ? project : entry.at("project_settings");
        json hints = json::object();
        for (const auto *key : {"source_slicer", "source_version"}) {
            if (entry.contains(key)) hints[key] = entry.at(key);
            else if (i == 0 && request.contains(key)) hints[key] = request.at(key);
        }
        auto &source = prepared[i];
        source.producer = materials.target().source(input, hints);
        if (ProjectLayout::describes(input, hints, source.producer)) {
            normalize_native_slot_encodings(input, source.producer, materials);
            const auto &layout = source.layout.emplace(input, source.producer, materials, output_ids.size());
            for (const auto &[key, field] : layout.fields) {
                if (field.domain == SlotDomain::scoped || field.domain == SlotDomain::directory) continue;
                const auto selection = field.domain == SlotDomain::matrix ? "matrix" :
                    field.domain == SlotDomain::owner ? "slot_index" : "default_or_group";
                const auto width = field.domain == SlotDomain::matrix ? layout.extruders :
                    field.domain == SlotDomain::pairs ? 2 : 1;
                add_rule(key, selection, width);
            }
            if (dialect.contains("flush_volume_defaults")) {
                add_rule("flush_volumes_vector", "default_or_group", 2);
                add_rule("flush_volumes_matrix", "matrix", layout.extruders);
            }
        } else {
            input = prepare_source_merge_project(input, snapshot, materials);
            auto shape = input;
            if (i == 0) complete_native_flush_defaults(shape, dialect, shape.at("filament_settings_id").size());
            const auto legacy = source_merge_dialect(dialect, shape, materials);
            for (const auto &rule : legacy.at("filament_snapshot").at("array_rules")) {
                if (keys.insert(rule.at("keys").at(0).get<std::string>()).second) rules.push_back(rule);
            }
        }
    }
    if (dialect.contains("flush_volume_defaults")) {
        const auto planes = dialect.at("flush_volume_defaults").value("matrix_per_nozzle", false)
            ? machine.at("nozzle_diameter").size() : std::size_t(1);
        add_rule("flush_volumes_vector", "default_or_group", 2);
        add_rule("flush_volumes_matrix", "matrix", planes);
    }
    auto &merge_snapshot = merge_dialect["filament_snapshot"];
    merge_snapshot["merged_difference_list_singleton"] = true;
    merge_snapshot["merged_preserve_default_filament_profile"] = true;
    merge_snapshot["merged_preserve_first_source_keys"] = json::array();
    const auto inputs = collect_merge_project_inputs(project, merge_request, merge_dialect, machine, plate,
                                                     std::move(prepared), output_ids.size());
    const json defaults = merge_transition_defaults(request, machine, merge_dialect, inputs, materials);
    auto merged = compose_merged_slot_arrays(inputs, merge_dialect, defaults, materials);
    return {std::move(merged.project), std::move(merged.logical_slots),
            source_slot_mappings(inputs), merged.slot_count};
}

}  // namespace fatcat::detail
