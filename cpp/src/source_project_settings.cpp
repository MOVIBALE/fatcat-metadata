#include "fatcat/source_project_settings.h"

#include <algorithm>
#include <cctype>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "fatcat/project_settings.h"
#include "difference_index.h"
#include "filament_projection.h"
#include "material_context.h"
#include "project_layout.h"
#include "project_settings_overrides.h"

namespace fatcat::detail {
namespace {

using json = nlohmann::json;

std::string text(const json &value) {
    if (value.is_null()) return "";
    return value.is_string() ? value.get<std::string>() : value.dump();
}

std::string stripped(std::string value) {
    const auto start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    return value.substr(start, value.find_last_not_of(" \t\r\n") - start + 1);
}

std::string upper(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return value;
}

std::size_t filament_count(const json &project) {
    std::size_t count = 0;
    for (const auto *key : {"filament_type", "filament_settings_id", "filament_vendor", "filament_ids"}) {
        const auto value = project.find(key);
        if (value != project.end() && value->is_array()) count = std::max(count, value->size());
    }
    return count;
}

std::size_t default_slot(const json &project) {
    for (const auto *key : {"filament_type", "filament_settings_id"}) {
        const auto values = project.find(key);
        if (values == project.end() || !values->is_array()) continue;
        for (std::size_t index = 0; index < values->size(); ++index) {
            const auto value = upper(text(values->at(index)));
            if (value.find("PLA") != std::string::npos && value.find("PETG") == std::string::npos) return index;
        }
        for (std::size_t index = 0; index < values->size(); ++index) {
            if (upper(text(values->at(index))).find("PETG") == std::string::npos) return index;
        }
    }
    return 0;
}

json slot_value(const json &values, std::size_t index, std::size_t count) {
    if (!values.is_array()) return nullptr;
    const auto selected = count > 0 && values.size() == count * 2 ? index * 2 : index;
    return selected < values.size() ? values.at(selected) : json();
}

json default_value(const json &values, const json &source) {
    auto value = slot_value(values, default_slot(source), filament_count(source));
    if (!value.is_null()) return value;
    return values.empty() ? json("0") : values.at(0);
}

json repeat(const json &value, std::size_t count) {
    json result = json::array();
    for (std::size_t i = 0; i < count; ++i) result.push_back(value);
    return result;
}

json source_slot_colour(const json &colours, std::size_t index) {
    return colours.value("Slot " + std::to_string(index + 1),
                         colours.value(std::to_string(index), json("#C8C8C8")));
}

void complete_truncated_flush_pairs(json &project, const json &dialect) {
    const auto defaults = dialect.find("flush_volume_defaults");
    if (defaults == dialect.end() || defaults->at("load_unload_volumes").size() != 2) return;
    const auto count = filament_count(project);
    auto values = project.find("flush_volumes_vector");
    if (values == project.end() || !values->is_array() ||
        values->size() <= count || values->size() >= count * 2) return;

    // Native PresetBundle grows load/unload pairs from the first source pair.
    // Repair a truncated pair vector before grouping or reordering slots, while
    // retaining existing values and the independently tuned flush matrix.
    // One-value-per-slot legacy layouts remain valid; other shapes still fail.
    const json first_pair = json::array({values->at(0), values->at(1)});
    while (values->size() < count * 2) {
        values->push_back(first_pair.at(values->size() % 2));
    }
}

void rebuild_flush_matrix_from_vector(json &project, std::size_t count,
                                     std::size_t nozzle_count = 1) {
    const auto values = project.find("flush_volumes_vector");
    if (count == 0 || values == project.end() || !values->is_array() ||
        values->size() != count * 2) return;

    std::vector<double> volumes;
    for (const auto &value : *values) volumes.push_back(std::stod(text(value)));
    json matrix = json::array();
    // Flash Studio 1.7.15, PresetBundle::update_multi_material_filament_presets:
    // an unconfigured transition is source unload plus destination load;
    // the same slot needs no flush. This is a default, not color prediction.
    // https://github.com/FlashForge/Orca-Flashforge/blob/84b7074b252af144a75fec04a0db3c21e6e65536/src/libslic3r/PresetBundle.cpp#L5538
    for (std::size_t nozzle = 0; nozzle < nozzle_count; ++nozzle) {
        for (std::size_t from = 0; from < count; ++from) {
            for (std::size_t to = 0; to < count; ++to) {
                matrix.push_back(from == to ? "0" :
                    json(volumes[from * 2] + volumes[to * 2 + 1]).dump());
            }
        }
    }
    project["flush_volumes_matrix"] = std::move(matrix);
}

void resize_arrays(json &project, const json &source, std::size_t count, const MaterialContext &fields) {
    const auto old_count = filament_count(source);
    for (auto &[key, values] : project.items()) {
        if (!values.is_array() || values.empty()) continue;
        if (key == "flush_volumes_matrix") {
            if (old_count == 0 || count > old_count) continue;
            const auto pairs = old_count * old_count;
            if (values.size() % pairs != 0)
                throw_slot_layout_error(fields.target().source(source, json::object()), old_count, count,
                    key, SlotDomain::matrix, values.size(), "expected complete square material planes");
            values = project_filament_matrix(values, old_count, count);
        } else if (fields.is_material(key) || key == "flush_volumes_vector") {
            if (values.size() == count) continue;
            // This legacy generation policy selects one temperature and keeps
            // the declared groups of other material options.
            const bool grouped = old_count > 0 && count <= old_count && values.size() > old_count &&
                key != "nozzle_temperature" && key != "nozzle_temperature_initial_layer";
            if (grouped) {
                const auto layout = fields.layout(source, key, old_count);
                json resized = json::array();
                for (std::size_t slot = 0; slot < count; ++slot) {
                    for (const auto &value : layout.group(values, slot)) resized.push_back(value);
                }
                values = std::move(resized);
            } else {
                values = repeat(default_value(values, source), count);
            }
        }
    }
}

std::set<std::string> source_difference_tokens(const json &entry) {
    return detail::difference_tokens(text(entry));
}

struct DifferenceScope {
    std::string key;
    std::size_t offset, trailing;
    SourceDialect producer;
    std::size_t source_slots, output_slots;
};

json scoped_differences(const json &project, const DifferenceScope &scope, const MaterialContext &fields) {
    const auto found = project.find(scope.key);
    json entries = found == project.end() || found->is_null() ? json::array() :
        (found->is_array() ? *found : json::array({*found}));
    const auto count = filament_count(project);
    const auto expected = scope.offset + count + scope.trailing;
    if (!std::all_of(entries.begin(), entries.end(), [](const auto &entry) { return entry.is_string(); }))
        throw_slot_layout_error(scope.producer, scope.source_slots, scope.output_slots, scope.key,
                                SlotDomain::scoped, entries.size(), "scope entries must be strings");
    if (entries.size() > 1) {
        if (entries.size() != expected) {
            throw_slot_layout_error(scope.producer, scope.source_slots, scope.output_slots, scope.key,
                                    SlotDomain::scoped, entries.size(),
                                    "count does not match its declared filament-slot protocol");
        }
        return entries;
    }
    json scoped = repeat("", expected);
    if (entries.empty()) return scoped;
    std::set<std::string> process, filament, printer;
    for (const auto &key : source_difference_tokens(entries.at(0))) {
        if (key == "printer_settings_id") printer.insert(key);
        else if (fields.is_material(key)) filament.insert(key);
        else process.insert(key);
    }
    if (scope.offset > 0 || count > 0) scoped.at(0) = render_difference_tokens(process);
    for (std::size_t i = 0; i < count; ++i) {
        scoped.at(scope.offset + i) = render_difference_tokens(filament);
    }
    if (scope.trailing > 0) scoped.at(expected - 1) = render_difference_tokens(printer);
    return scoped;
}

void record_differences(json &project, const std::set<std::string> &extra,
                        bool scoped, const DifferenceScope &scope, const MaterialContext &fields) {
    const auto found = project.find(scope.key);
    json entries = scoped ? scoped_differences(project, scope, fields) :
        found == project.end() || found->is_null() ? json::array() :
        (found->is_array() ? *found : json::array({*found}));
    if (entries.empty() && extra.empty()) {
        if (found != project.end()) project[scope.key] = entries;
        return;
    }
    if (entries.empty()) entries.push_back("");
    auto tokens = source_difference_tokens(entries.at(0));
    for (const auto &key : extra) {
        if (scoped && fields.is_material(key) &&
            entries.size() == scope.offset + filament_count(project) + scope.trailing) {
            for (std::size_t i = 0; i < filament_count(project); ++i) {
                auto material_tokens = source_difference_tokens(entries.at(scope.offset + i));
                material_tokens.insert(key);
                entries.at(scope.offset + i) = render_difference_tokens(material_tokens);
            }
        } else tokens.insert(key);
    }
    entries.at(0) = render_difference_tokens(tokens);
    project[scope.key] = std::move(entries);
}

struct MaterialSelection {
    std::string type;
    std::string preset;
    std::optional<std::size_t> source_index;
    bool petg = false;
    bool apply_override = true;
    bool allow_petg_fallback = true;

    bool generates_petg() const { return apply_override && !source_index && petg && allow_petg_fallback; }
};

MaterialSelection material_selection(const json &material, const json &source,
                                     std::optional<std::size_t> preferred_slot = std::nullopt) {
    const auto raw_type = material.find("material_type");
    const bool explicit_type = raw_type != material.end() && !raw_type->is_null();
    const auto name = text(material.value("name", json()));
    if (!explicit_type && upper(name).find("PETG") == std::string::npos) {
        MaterialSelection result;
        result.apply_override = false;
        return result;
    }
    const auto requested = requested_material_type(material);
    if (requested.empty()) throw ProjectSettingsError("source material has no explicit material_type: " + name);
    const auto normalized = upper(requested);
    MaterialSelection result{requested, requested, std::nullopt, normalized.find("PETG") != std::string::npos};
    if (result.petg) {
        std::string compact;
        for (unsigned char c : normalized) if (std::isalnum(c)) compact += static_cast<char>(c);
        result.type = compact.find("PETGCF") != std::string::npos ? "PETG-CF" : "PETG";
        result.preset = result.type == "PETG-CF" ? "PETG-CF" :
            compact.find("PETGHF") != std::string::npos ? "PETG HF" :
            (normalized.find("TRANSLUCENT") != std::string::npos || normalized.find("TRANSPARENT") != std::string::npos ||
             requested.find("透明") != std::string::npos) ? "PETG Translucent" : "PETG Basic";
    }
    const bool specific_petg = explicit_type && result.petg && normalized != "PETG" && normalized != "PETG BASIC";
    result.allow_petg_fallback = !specific_petg;
    if (specific_petg && result.preset == "PETG Basic") result.preset = requested;
    const bool plain_pla = normalized == "PLA" || normalized == "PLA BASIC";
    for (const auto *key : {"filament_type", "filament_settings_id"}) {
        const auto values = source.find(key);
        if (values == source.end() || !values->is_array()) continue;
        for (std::size_t offset = 0; offset < values->size(); ++offset) {
            const auto i = (preferred_slot.value_or(0) % values->size() + offset) % values->size();
            const auto candidate = upper(text(values->at(i)));
            bool matches = result.petg ? candidate.find("PETG") != std::string::npos :
                plain_pla ? candidate == "PLA" || candidate.find("PLA BASIC") != std::string::npos :
                candidate == normalized;
            if (specific_petg) {
                const auto preset = upper(result.preset);
                const auto offset = candidate.find(preset);
                const auto end = offset == std::string::npos ? 0 : offset + preset.size();
                matches = offset != std::string::npos &&
                    (offset == 0 || !std::isalnum(static_cast<unsigned char>(candidate[offset - 1]))) &&
                    (end == candidate.size() || !std::isalnum(static_cast<unsigned char>(candidate[end])));
            }
            if (matches) {
                result.source_index = i;
                return result;
            }
        }
    }
    if (!result.petg || specific_petg) {
        throw ProjectSettingsError("source project has no material settings for " + requested);
    }
    return result;
}

void remap_material_difference_sources(
    json &project, const json &source,
    const std::vector<MaterialSelection> &selected,
    const DifferenceScope &scope, const MaterialContext &fields) {
    const auto source_differences = scoped_differences(source, scope, fields);
    auto output_differences = scoped_differences(project, scope, fields);
    const auto output_count = filament_count(project);
    const auto copied_material_field = [&fields](const std::string &key) {
        return fields.is_material(key) && key != "filament_colour" &&
               key != "filament_multi_colour";
    };
    for (std::size_t output_index = 0;
         output_index < std::min(output_count, selected.size()); ++output_index) {
        const auto &material = selected.at(output_index);
        if (!material.apply_override || !material.source_index) continue;
        const auto source_index = *material.source_index;
        if (source_index >= filament_count(source)) {
            throw ProjectSettingsError(
                "source material selection is outside the imported project");
        }
        auto tokens = source_difference_tokens(
            output_differences.at(scope.offset + output_index));
        for (auto it = tokens.begin(); it != tokens.end();) {
            if (copied_material_field(*it)) it = tokens.erase(it);
            else ++it;
        }
        for (const auto &key : source_difference_tokens(
                 source_differences.at(scope.offset + source_index))) {
            if (copied_material_field(key)) tokens.insert(key);
        }
        output_differences.at(scope.offset + output_index) =
            render_difference_tokens(tokens);
    }
    project[scope.key] = std::move(output_differences);
}

bool compact_source_slots(const json &project, const json &request,
                          const std::string &slicer, std::size_t count) {
    const auto mode = request.value("filament_slot_mode", "auto");
    if (mode == "compact") return true;
    if (mode == "preserve") return false;
    if (mode != "auto") throw ProjectSettingsError("invalid source filament_slot_mode");
    if (request.value("preserve_source_material_settings", false)) return false;
    const auto profile = request.value("source_profile", json::object());
    return !profile.value("registry", false) || slicer == "FlashStudio" || filament_count(project) <= count;
}

std::string derive_preset(std::string original, const std::string &preset) {
    original = stripped(original);
    if (original.empty()) return preset;
    for (const auto *token : {"PLA Basic", "PLA Matte", "PLA Silk", "PLA-CF", "PLA Metal", "PLA Marble",
                              "PLA Wood", "PLA Glow", "PLA Galaxy", "PLA Aero", "PLA"}) {
        const auto offset = original.find(token);
        if (offset != std::string::npos) {
            original.replace(offset, std::string(token).size(), preset);
            break;
        }
    }
    return original;
}

json petg_value(const std::string &key, const json &current, const MaterialSelection &material) {
    static const std::map<std::string, std::string> compatibility_values = {
        {"nozzle_temperature", "255"}, {"nozzle_temperature_initial_layer", "245"},
        {"nozzle_temperature_range_low", "230"}, {"nozzle_temperature_range_high", "270"},
        {"bed_temperature", "70"}, {"bed_temperature_initial_layer", "70"},
        {"textured_plate_temp", "70"}, {"textured_plate_temp_initial_layer", "70"},
        {"hot_plate_temp", "70"}, {"hot_plate_temp_initial_layer", "70"},
        {"eng_plate_temp", "70"}, {"eng_plate_temp_initial_layer", "70"},
        {"cool_plate_temp", "0"}, {"cool_plate_temp_initial_layer", "0"},
    };
    if (key == "filament_type") return material.type;
    if (key == "filament_settings_id") return derive_preset(text(current), material.preset);
    if (key == "filament_vendor") return current.is_null() || text(current).empty() ? json("Bambu Lab") : current;
    if (key == "filament_ids") return text(current).rfind("GF", 0) == 0 ? json("GFG00") : current;
    const auto found = compatibility_values.find(key);
    return found == compatibility_values.end() ? json() : json(found->second);
}

bool unresolved_petg_edit(const std::string &key, const json &values, const MaterialSelection &selection) {
    const auto needs_edit = [&](const json &current) {
        const auto replacement = petg_value(key, current, selection);
        if (replacement.is_null() || replacement == current) return false;
        if (native_vector_encoding(key) != NativeVectorEncoding::comma) return true;
        // PETG temperature targets are coInts. Require the whole token to be an integer.
        std::istringstream input(text(current));
        input.imbue(std::locale::classic());
        int temperature;
        return !(input >> temperature) || !(input >> std::ws).eof() || replacement != std::to_string(temperature);
    };
    return values.empty() ? needs_edit(nullptr) : std::any_of(values.begin(), values.end(), needs_edit);
}

// Exact preset selections have already been projected. Only the legacy generated
// PETG fallback changes values, within each output material's own variant group.
void apply_projected_material_overrides(json &project, const json &source, const ProjectLayout &layout, const SlotPlan &plan,
                                        const std::vector<MaterialSelection> &selections) {
    if (std::none_of(selections.begin(), selections.end(), [](const auto &m) {
        return m.generates_petg();
    })) return;
    const auto owners = layout.fields.find("filament_self_index");
    for (const auto &[key, field] : layout.fields) {
        if (field.domain != SlotDomain::material && field.domain != SlotDomain::variant &&
            field.domain != SlotDomain::unresolved) continue;
        const auto &values = layout.field_values(source, key);
        std::map<std::size_t, json> edits;
        for (std::size_t i = 0; i < selections.size(); ++i) {
            if (!selections[i].generates_petg()) continue;
            // An identity plan can keep a uniform value. A real write needs proven slot indices.
            if (field.domain == SlotDomain::unresolved && !unresolved_petg_edit(key, values, selections[i])) continue;
            const auto slot = plan.source_slots[i];
            const auto encoded = layout.range(key, slot);
            json group;
            for (std::size_t row = 0; row < encoded.size; ++row) {
                const auto &effective = values.at(encoded.begin + row);
                auto replacement = petg_value(key, effective, selections[i]);
                if (replacement.is_null() || replacement == effective) continue;
                if (group.is_null()) group = field.layout.group(values, slot);
                group.at(row) = std::move(replacement);
            }
            if (!group.is_null()) {
                edits.emplace(i, std::move(group));
                mark_slot_difference(project, i, key);
            }
        }
        if (edits.empty()) continue;
        // An actual edit needs independent rows for every output slot,
        // including the unselected tail in preserve mode.
        json expanded = json::array();
        for (std::size_t i = 0; i < plan.source_slots.size(); ++i) {
            const auto slot = plan.source_slots[i];
            const auto encoded = layout.range(key, slot);
            const auto width = field.domain == SlotDomain::variant && owners != layout.fields.end()
                ? owners->second.layout.slots.at(slot).size : 1;
            const auto edit = edits.find(i);
            for (std::size_t j = 0; j < width; ++j) {
                const auto row = encoded.size == 1 ? 0 : j;
                expanded.push_back(edit == edits.end() ? values.at(encoded.begin + row) : edit->second.at(row));
            }
        }
        project[key] = std::move(expanded);
    }
}

void apply_materials(json &project, const json &source,
                     const std::vector<MaterialSelection> &selected,
                     bool complete_native_defaults, bool scoped_markers,
                     const DifferenceScope &scope, const MaterialContext &fields) {
    if (!complete_native_defaults &&
        std::none_of(selected.begin(), selected.end(), [](const auto &item) { return item.apply_override; })) return;
    const auto old_count = filament_count(source);
    const auto output_count = filament_count(project);
    const auto source_differences = scoped_markers
        ? scoped_differences(project, scope, fields)
        : json::array();
    json differences = source_differences;
    const bool generated_petg = std::any_of(selected.begin(), selected.end(), [](const auto &item) {
        return item.generates_petg();
    });
    if (complete_native_defaults && generated_petg) {
        // Native PLA defaults fill untouched slots; petg_value supplies the
        // existing PETG compatibility range only for generated PETG slots.
        if (!project.contains("nozzle_temperature_range_low")) {
            project["nozzle_temperature_range_low"] = repeat("190", output_count);
        }
        if (!project.contains("nozzle_temperature_range_high")) {
            project["nozzle_temperature_range_high"] = repeat("240", output_count);
        }
    }
    json shape = project;
    for (auto &[key, values] : project.items()) {
        if (key == "filament_colour" || key == "filament_multi_colour" ||
            !fields.is_material(key) || !values.is_array()) continue;
        if (values.size() < selected.size()) values = repeat(values.empty() ? json("") : values.at(0), selected.size());
        shape[key] = values;
        const auto layout = fields.layout(shape, key, output_count, true);
        const auto source_layout = source.contains(key) && !source.at(key).empty()
            ? std::make_optional(fields.layout(source, key, old_count, true)) : std::nullopt;
        json result = json::array();
        for (std::size_t i = 0; i < output_count; ++i) {
            const auto original = layout.group(values, i);
            auto group = original;
            if (i < selected.size() && selected.at(i).apply_override) {
                const auto &material = selected.at(i);
                if (material.source_index && source_layout) {
                    group = source_layout->group(source.at(key), *material.source_index);
                } else if (material.petg && material.allow_petg_fallback) {
                    for (auto &value : group) {
                        auto replacement = petg_value(key, value, material);
                        if (!replacement.is_null()) value = std::move(replacement);
                    }
                }
                if (scoped_markers && group != original) {
                    auto tokens = source_difference_tokens(differences.at(scope.offset + i));
                    tokens.insert(key);
                    differences.at(scope.offset + i) = render_difference_tokens(tokens);
                }
            }
            for (const auto &value : group) result.push_back(value);
        }
        values = std::move(result);
    }
    if (scoped_markers) project[scope.key] = std::move(differences);
    const auto first_petg = std::find_if(selected.begin(), selected.end(), [](const auto &item) { return item.petg; });
    if (first_petg != selected.end() && project.contains("default_filament_profile")) {
        auto &value = project["default_filament_profile"];
        if (value.is_array() && !value.empty()) value.at(0) = derive_preset(text(value.at(0)), first_petg->preset);
        else if (value.is_string() && !value.empty()) value = derive_preset(value.get<std::string>(), first_petg->preset);
    }
}

void collapse_orca_arrays(json &project, const json &source, std::size_t count,
                          const MaterialContext &fields) {
    if (count == 0 || count > filament_count(source)) return;
    const std::set<std::string> grouped = {"flush_volumes_vector", "long_retractions_when_ec",
        "retraction_distances_when_ec", "volumetric_speed_coefficients"};
    for (auto &[key, value] : project.items()) {
        if (!value.is_array() || value.size() <= count ||
            (!fields.is_material(key) && grouped.count(key) == 0)) continue;
        // This is the legacy Orca first-variant output policy, not field-role inference.
        const auto layout = fields.layout(project, key, count);
        json collapsed = json::array();
        for (std::size_t i = 0; i < count; ++i) collapsed.push_back(value.at(layout.slots.at(i).begin));
        value = std::move(collapsed);
    }
}

void flash_routing(json &project, std::size_t count) {
    const auto first = [&](const char *key, const char *fallback) -> json {
        const auto value = project.find(key);
        return value != project.end() && value->is_array() && !value->empty() ? value->at(0) : json(fallback);
    };
    project["default_bed_type"] = text(project.value("default_bed_type", json("")));
    project["filament_colour_type"] = repeat("1", count);
    project["filament_extruder_variant"] = repeat(first("printer_extruder_variant", "Direct Drive Standard"), count);
    project["filament_map"] = repeat("1", count);
    project["filament_map_mode"] = "Auto For Flush";
    project["filament_printable"] = repeat("3", count);
    project["filament_self_index"] = json::array();
    for (std::size_t i = 0; i < count; ++i) project["filament_self_index"].push_back(std::to_string(i + 1));
    project["nozzle_volume_type"] = repeat(first("default_nozzle_volume_type", "Standard"), count);
    project["printer_agent"] = text(project.value("printer_agent", json("")));
}

void preserve_selected_slots(json &project, const json &source, const json &request,
                             std::size_t count, std::string_view difference_key,
                             std::size_t difference_offset,
                             std::size_t difference_trailing,
                             bool strict_difference_shape,
                             bool singleton_difference_allowed,
                             const MaterialContext &fields) {
    const auto old_count = filament_count(source);
    std::vector<std::size_t> slots;
    const auto selected = request.find("filament_source_slots");
    const bool compact = request.value("filament_slot_mode", "compact") == "compact";
    if (selected != request.end() &&
        (!selected->is_array() || selected->size() != count)) {
        throw ProjectSettingsError(
            "filament_source_slots must match the requested source material slots");
    }
    const auto output_count = compact ? count : std::max(count, old_count);
    for (std::size_t i = 0; i < output_count; ++i) {
        auto index = i < old_count ? i : default_slot(source);
        if (i < count && selected != request.end()) {
            const auto &value = selected->at(i);
            if (!value.is_null() && !value.is_number_unsigned())
                throw_slot_layout_error(fields.target().source(source, request), old_count, output_count,
                    "filament_source_slots", SlotDomain::material, selected->size(), "invalid source slot");
            index = value.is_null() ? default_slot(source) : value.get<std::size_t>();
        }
        if (index >= old_count)
            throw_slot_layout_error(fields.target().source(source, request), old_count, output_count,
                "filament_source_slots", SlotDomain::material, count, "source slot is out of range");
        slots.push_back(index);
    }
    for (auto &[key, values] : project.items()) {
        if (!values.is_array() || values.empty()) continue;
        if (key == difference_key || key == "inherits_group") {
            const bool differences = key == difference_key;
            if (differences && singleton_difference_allowed && values.size() == 1) continue;
            const auto leading = differences ? difference_offset : 1;
            const auto trailing = differences ? difference_trailing : 1;
            if (values.size() != leading + old_count + trailing) {
                if (strict_difference_shape)
                    throw_slot_layout_error(fields.target().source(source, request), old_count, output_count,
                        key, SlotDomain::scoped, values.size(), "count does not match its declared filament-slot protocol");
                continue;
            }
            json result = json::array();
            for (std::size_t i = 0; i < leading; ++i) result.push_back(values[i]);
            for (auto slot : slots) result.push_back(values[leading + slot]);
            for (std::size_t i = 0; i < trailing; ++i) result.push_back(values[leading + old_count + i]);
            values = std::move(result);
        } else if (key == "flush_volumes_matrix") {
            if (old_count && values.size() % (old_count * old_count) == 0)
                values = project_filament_matrix(values, old_count, slots);
        } else if (fields.is_material(key) || key == "flush_volumes_vector") {
            const auto layout = fields.layout(source, key, old_count, true);
            json result = json::array();
            for (std::size_t i = 0; i < slots.size(); ++i) {
                for (const auto &value : layout.group(values, slots[i]))
                    result.push_back(key == "filament_self_index" ? json(std::to_string(i + 1)) : value);
            }
            values = std::move(result);
        }
    }
}

}  // namespace

void complete_native_flush_defaults(json &project, const json &dialect,
                                    std::size_t material_count) {
    const auto defaults = dialect.find("flush_volume_defaults");
    if (defaults == dialect.end() || material_count == 0) return;
    const auto nozzles = defaults->value("matrix_per_nozzle", false)
        ? project.at("nozzle_diameter").size() : std::size_t{1};
    if (!project.contains("flush_volumes_vector")) {
        json values = json::array();
        for (std::size_t slot = 0; slot < material_count; ++slot) {
            for (const auto &value : defaults->at("load_unload_volumes")) {
                values.push_back(value);
            }
        }
        project["flush_volumes_vector"] = std::move(values);
    }
    for (const auto &[key, value] : defaults->at("nozzle_multipliers").items()) {
        if (!project.contains(key)) project[key] = repeat(value, nozzles);
        else {
            auto &multipliers = project.at(key);
            if (!multipliers.is_array()) {
                throw ProjectSettingsError("project." + key + " must be an array");
            }
            // Native resize keeps existing nozzle tuning and appends defaults.
            while (multipliers.size() < nozzles) multipliers.push_back(value);
        }
    }
    if (!project.contains("flush_volumes_matrix")) {
        rebuild_flush_matrix_from_vector(project, material_count, nozzles);
        if (!project.contains("flush_volumes_matrix")) {
            throw ProjectSettingsError(
                "project.flush_volumes_vector must contain load/unload volumes for each material");
        }
    }
}

std::string requested_material_type(const nlohmann::json &material) {
    if (!material.is_object()) {
        throw ProjectSettingsError("each source_materials slot must be an object");
    }
    const auto raw_type = material.find("material_type");
    // Leave unknown names unresolved so native callers can use their source
    // default. An explicit unknown type is never interpreted as PLA.
    const auto name = text(material.value("name", json()));
    if (raw_type != material.end() && !raw_type->is_null()) {
        if (!raw_type->is_string()) {
            throw ProjectSettingsError("source_materials.material_type must be text");
        }
        return stripped(text(*raw_type));
    }
    const auto normalized = upper(name);
    if (normalized.find("PETG") == std::string::npos) {
        return normalized.find("PLA") == std::string::npos ? "" : "PLA Basic";
    }
    std::string compact;
    for (unsigned char c : normalized) if (std::isalnum(c)) compact += static_cast<char>(c);
    if (compact.find("PETGCF") != std::string::npos) return "PETG-CF";
    if (compact.find("PETGHF") != std::string::npos) return "PETG HF";
    if (normalized.find("TRANSLUCENT") != std::string::npos || normalized.find("TRANSPARENT") != std::string::npos ||
        name.find("透明") != std::string::npos) return "PETG Translucent";
    return "PETG Basic";
}

json prepare_source_identity(const json &base, const json &request) {
    json project = base;
    if (project.contains("filament_settings_id") || request.contains("merge_sources")) return project;
    const auto defaults = project.find("default_filament_profile");
    if (defaults == project.end()) throw ProjectSettingsError("source project has no material profile identity");
    const auto identity = defaults->is_array() && !defaults->empty() ? defaults->at(0) : *defaults;
    if (!identity.is_string() || identity.get<std::string>().empty()) {
        throw ProjectSettingsError("source project has no material profile identity");
    }
    const auto source_count = filament_count(project);
    const auto count = source_count == 0 ? request.at("source_materials").size() : source_count;
    project["filament_settings_id"] = repeat(identity, count);
    if (!project.contains("filament_type")) {
        const auto profile = upper(identity.get<std::string>());
        std::string type;
        // These are identities present in source preset names, not parameter
        // presets. No temperature or other material tuning is manufactured.
        std::vector<std::string> candidates = {"PETG-CF", "PLA-CF", "PETG", "PLA"};
        for (const auto &material : request.at("source_materials")) {
            const auto explicit_type = material.find("material_type");
            if (explicit_type != material.end() && explicit_type->is_string()) {
                const auto candidate = upper(stripped(explicit_type->get<std::string>()));
                if (!candidate.empty()) candidates.push_back(candidate);
            }
        }
        for (const auto &token : candidates) {
            const auto offset = profile.find(token);
            if (offset == std::string::npos) continue;
            const auto end = offset + token.size();
            if ((offset == 0 || !std::isalnum(static_cast<unsigned char>(profile[offset - 1]))) &&
                (end == profile.size() || !std::isalnum(static_cast<unsigned char>(profile[end])))) {
                type = token;
                break;
            }
        }
        if (!type.empty()) project["filament_type"] = repeat(type, count);
    }
    return project;
}

void apply_source_flush_defaults(json &project, const json &request, const json &target) {
    complete_native_flush_defaults(project, target.at("package_dialect"), filament_count(project));
    if (!request.contains("source_materials") || request.contains("merge_sources") ||
        request.value("preserve_source_material_settings", false) ||
        target.at("target_contract").value("slicer_id", "") != "FlashStudio") return;
    rebuild_flush_matrix_from_vector(project, filament_count(project));
}

void apply_source_tower_defaults(json &project, const json &target) {
    const auto package = target.find("package_dialect");
    if (package != target.end() && package->is_object() &&
        package->contains("wipe_tower_placement")) {
        const auto &geometry = package->at("wipe_tower_placement");
        if (!geometry.is_object()) {
            throw ProjectSettingsError("wipe tower placement_geometry must be an object");
        }
        const auto defaults = geometry.find("native_defaults");
        if (defaults != geometry.end()) {
            if (!defaults->is_object()) {
                throw ProjectSettingsError("wipe tower placement native_defaults must be an object");
            }
            for (const auto &[key, value] : defaults->items()) {
                if (!value.is_string() && !value.is_number() && !value.is_boolean()) {
                    throw ProjectSettingsError("wipe tower placement native defaults must be scalar values");
                }
                if (!project.contains(key)) project[key] = value;
            }
        }
    }

}

json compose_source_project(const json &base, const json &request, const json &target) {
    const auto fields = detail::MaterialContext::for_target(target);
    json project = base;
    const auto slots = apply_source_project_settings(project, request, target, fields);
    if (slots) validate_native_slot_output(project, fields.target().source(base, request), fields, *slots);
    return project;
}

std::optional<std::size_t> apply_source_project_settings(json &project, const json &request,
                                                         const json &target, const MaterialContext &fields) {
    if (!project.contains("filament_settings_id")) project = prepare_source_identity(project, request);
    const auto slicer = target.at("target_contract").at("slicer_id").get<std::string>();
    const auto &filament_snapshot = target.at("package_dialect").at("filament_snapshot");
    const auto producer = fields.target().source(project, request);
    const bool native_layout = ProjectLayout::describes(project, request, producer);
    if (native_layout) normalize_native_slot_encodings(project, producer, fields);
    else {
        fields.complete_defaults(project);
        complete_truncated_flush_pairs(project, target.at("package_dialect"));
    }
    const bool complete_native_defaults = slicer == "ElegooSlicer" || slicer == "QIDIStudio";
    const bool scoped_markers = native_layout || complete_native_defaults ||
        filament_snapshot.value("scoped_difference_entries", false);
    const bool merging = request.contains("merge_sources");
    const auto source_count = filament_count(project);
    const auto count = merging ? source_count : request.at("source_materials").size();
    const bool compact = !merging && compact_source_slots(project, request, slicer, count);
    const auto output_count = compact ? count : std::max(count, source_count);
    const DifferenceScope scope{filament_snapshot.at("difference_list_key").get<std::string>(),
                                filament_snapshot.at("filament_slot_offset").get<std::size_t>(),
                                filament_snapshot.at("trailing_entry_count").get<std::size_t>(),
                                producer, source_count, output_count};
    if (complete_native_defaults && !project.contains("filament_diameter")) {
        // Elegoo/QIDI normalize material vectors using this array's length.
        // 1.75 is the native schema default, not a replacement for an explicit diameter.
        project["filament_diameter"] = repeat("1.75", filament_count(project));
    }
    if (complete_native_defaults) {
        project[scope.key] = scoped_differences(project, scope, fields);
    }
    const bool preserve_materials = request.value("preserve_source_material_settings", false);
    if (!merging) {
        const auto &materials = request.at("source_materials");
        if (!materials.is_array() || materials.empty()) throw ProjectSettingsError("source_materials must contain the output palette");
        const json source = project;
        json selection_request = request;
        selection_request["filament_slot_mode"] = compact ? "compact" : "preserve";
        std::vector<MaterialSelection> selected_materials;
        if (!preserve_materials) {
            selected_materials.reserve(materials.size());
            for (std::size_t slot = 0; slot < materials.size(); ++slot) {
                selected_materials.push_back(material_selection(materials[slot], source,
                    native_layout ? std::make_optional(slot) : std::nullopt));
            }
        }
        if (native_layout) {
            const ProjectLayout layout(source, producer, fields, output_count);
            SlotPlan plan;
            const auto indices = request.find("filament_source_slots");
            if (indices != request.end() && (!indices->is_array() || indices->size() != count))
                layout.fail("filament_source_slots", SlotDomain::material, indices->size(), "selection length differs from the palette");
            for (std::size_t i = 0; i < output_count; ++i) {
                std::size_t from = i < layout.count ? i : default_slot(source);
                if (i < count && indices != request.end()) {
                    const auto &slot = indices->at(i);
                    if (!slot.is_null() && !slot.is_number_unsigned())
                        layout.fail("filament_source_slots", SlotDomain::material, indices->size(), "invalid source slot");
                    from = slot.is_null() ? default_slot(source) : slot.get<std::size_t>();
                } else if (i < selected_materials.size() && selected_materials[i].source_index) {
                    from = *selected_materials[i].source_index;
                }
                plan.source_slots.push_back(from);
            }
            layout.project(project, source, plan);
            apply_projected_material_overrides(project, source, layout, plan, selected_materials);
        } else if (preserve_materials || scoped_markers) {
            preserve_selected_slots(project, source, selection_request, count,
                scope.key, scope.offset, scope.trailing,
                scoped_markers, true, fields);
        }
        else if (compact) resize_arrays(project, source, count, fields);
        if (!native_layout && scoped_markers && !preserve_materials) {
            remap_material_difference_sources(project, source, selected_materials, scope, fields);
        }
        json colors = json::array();
        for (const auto &material : materials) colors.push_back(material.at("colour"));
        const auto source_colours = request.value("source_slot_colours", json::object());
        const auto projected_colours = project.value("filament_colour", json::array());
        for (const auto *key : {"filament_colour", "filament_multi_colour"}) {
            const auto existing = project.find(key);
            auto values = (native_layout || !compact) && existing != project.end() && existing->is_array()
                ? *existing : json::array();
            while (values.size() < output_count) {
                values.push_back(source_slot_colour(source_colours, values.size()));
            }
            for (std::size_t i = 0; i < count; ++i) {
                if (native_layout && std::string_view(key) == "filament_multi_colour" &&
                    i < projected_colours.size() && existing != project.end() &&
                    i < existing->size() && existing->at(i) != projected_colours[i]) continue;
                if (native_layout && (existing == project.end() || i >= existing->size() ||
                                      existing->at(i) != colors.at(i))) mark_slot_difference(project, i, key);
                values.at(i) = colors.at(i);
            }
            project[key] = std::move(values);
        }
        if (!preserve_materials) {
            if (!native_layout) {
                apply_materials(project, source, selected_materials, complete_native_defaults,
                    scoped_markers, scope, fields);
            }
            if (!native_layout && slicer == "OrcaSlicer") collapse_orca_arrays(project, source, count, fields);
            if (slicer == "FlashStudio") flash_routing(project, count);
            if (slicer == "QIDIStudio" && project.contains("default_filament_profile")) {
                const auto &defaults = project.at("default_filament_profile");
                const auto identity = defaults.is_array() && !defaults.empty() ? defaults.at(0) : defaults;
                if (identity.is_string() && !identity.get<std::string>().empty()) {
                    auto identities = project.at("filament_settings_id");
                    for (std::size_t i = 0; i < count; ++i) {
                        const auto material_type = materials.at(i).find("material_type");
                        if (material_type == materials.at(i).end() || material_type->is_null()) {
                            identities.at(i) = identity;
                        }
                    }
                    project["filament_settings_id"] = std::move(identities);
                }
            }
        }
        if (compact && !native_layout && !preserve_materials) {
            for (const auto *key : {"filament_long_retractions_when_cut", "filament_retraction_distances_when_cut"}) {
                if (project.contains(key)) project[key] = repeat("nil", count);
            }
            if (project.contains("long_retractions_when_cut") && project.at("long_retractions_when_cut").is_array()) {
                project["long_retractions_when_cut"] = repeat("0", project.at("long_retractions_when_cut").size());
            }
        }
    }
    apply_source_flush_defaults(project, request, target);
    if (!project.contains("single_extruder_multi_material")) project["single_extruder_multi_material"] = "1";
    if (project.contains("printer_settings_id")) {
        project["print_compatible_printers"] = json::array({project.at("printer_settings_id")});
    }
    std::set<std::string> overrides;
    if (!native_layout || !project.contains("enable_prime_tower")) {
        project["enable_prime_tower"] = "1";
        overrides.insert("enable_prime_tower");
    }
    if (!native_layout && (preserve_materials || complete_native_defaults) && !merging) {
        overrides.insert("filament_colour");
        overrides.insert("filament_multi_colour");
    }
    if (slicer == "OrcaSlicer" && !preserve_materials && !merging) {
        project["precise_outer_wall"] = "0";
        overrides.insert("precise_outer_wall");
    }
    std::vector<std::string> process_changes;
    apply_scalar_overrides(project, request, target, process_changes);
    overrides.insert(process_changes.begin(), process_changes.end());
    if (!native_layout || !overrides.empty()) {
        record_differences(project, overrides, scoped_markers, scope, fields);
    }
    return native_layout ? std::optional(output_count) : std::nullopt;
}

bool has_native_material_parameters(const json &binding, const json &target,
                                    std::set<std::string> &managed_keys) {
    if (binding.value("write_policy", "") != "target_native_preset" ||
        !binding.contains("material_profile_key")) return false;
    const auto profiles = target.find("material_profiles");
    const auto parameter_sets = target.find("target_parameter_sets");
    if (profiles == target.end() || parameter_sets == target.end()) return false;
    for (const auto &profile : *profiles) {
        if (profile.value("material_profile_key", json()) != binding.at("material_profile_key") ||
            !profile.contains("target_parameter_set_key")) continue;
        for (const auto &parameters : *parameter_sets) {
            if (parameters.value("target_parameter_set_key", json()) == profile.at("target_parameter_set_key") &&
                parameters.contains("managed_parameter_keys") && !parameters.at("managed_parameter_keys").empty() &&
                parameters.contains("target_parameters") && !parameters.at("target_parameters").empty()) {
                for (const auto &key : parameters.at("managed_parameter_keys")) {
                    managed_keys.insert(key.get<std::string>());
                }
                return true;
            }
        }
    }
    return false;
}

json native_source_request(const json &project, const json &request, const json &target) {
    const auto fields = detail::MaterialContext::for_target(target);
    if (request.value("preserve_source_material_settings", false) || request.contains("merge_sources")) return nullptr;
    const json *machine = nullptr;
    for (const auto &binding : target.at("machine_bindings")) {
        if (binding.at("printer_model") == project.value("printer_model", json()) &&
            binding.at("nozzle_diameter") == project.value("nozzle_diameter", json())) {
            machine = &binding;
            break;
        }
    }
    if (machine == nullptr) return nullptr;
    const auto &materials = request.at("source_materials");
    const auto slicer = target.at("target_contract").at("slicer_id").get<std::string>();
    const bool compact = compact_source_slots(project, request, slicer, materials.size());
    json selections = materials;
    if (!compact) {
        for (std::size_t i = materials.size(); i < filament_count(project); ++i) {
            const auto &types = project.at("filament_type");
            selections.push_back({{"name", ""}, {"material_type", types.at(i)}});
        }
    }
    json uids = json::array();
    std::set<std::string> managed_keys;
    for (const auto &material : selections) {
        const auto requested = requested_material_type(material);
        // Legacy source-to-native compatibility treats untyped material names
        // as PLA, while built-in native selection uses the source's own default.
        const auto selected = requested.empty() ? "PLA Basic" : requested;
        const auto kind = upper(selected);
        const auto uid = kind == "PLA" || kind == "PLA BASIC" ? "material:pla" :
                         kind == "PETG" || kind == "PETG BASIC" ? "material:petg" : "";
        const json *matched = nullptr;
        for (const auto &binding : target.at("material_bindings")) {
            if (binding.value("machine_uid", json()) != machine->at("machine_uid") ||
                binding.value("nozzle_uid", json()) != machine->at("nozzle_uid")) continue;
            if ((!std::string(uid).empty() && binding.value("material_uid", "") == uid) ||
                upper(binding.value("native_profile_id", "")) == kind) {
                matched = &binding;
                break;
            }
        }
        if (matched == nullptr || !has_native_material_parameters(*matched, target, managed_keys)) return nullptr;
        uids.push_back(matched->at("material_uid"));
    }
    if (compact && materials.size() != filament_count(project)) {
        auto covered = managed_keys;
        for (const auto &rule : target.at("package_dialect").at("filament_snapshot").at("array_rules")) {
            if (rule.value("merged_only", false)) continue;
            for (const auto &key : rule.at("keys")) covered.insert(key.get<std::string>());
        }
        // Native preset application rewrites these identities after selection.
        for (const auto *key : {"filament_settings_id", "filament_type", "filament_ids",
                                "filament_vendor", "filament_compatible_printers", "filament_self_index"}) {
            covered.insert(key);
        }
        for (const auto &[key, value] : project.items()) {
            if (value.is_array() && !value.empty() &&
                (fields.is_material(key) || key == "flush_volumes_matrix" || key == "flush_volumes_vector") &&
                covered.count(key) == 0) {
                // A mixed legacy source may carry slot arrays absent from the
                // native snapshot plan. Preserve its complete source policy.
                return nullptr;
            }
        }
    }
    json resolved = request;
    resolved["hardware_mode"] = "target_binding";
    resolved["machine_uid"] = machine->at("machine_uid");
    resolved["nozzle_uid"] = machine->at("nozzle_uid");
    resolved["material_mode"] = "target_native_preset";
    resolved["material_uids"] = std::move(uids);
    resolved["filament_slot_mode"] = compact ? "compact" : "preserve";
    if (compact) resolved["default_filament_source_slot"] = default_slot(project);
    resolved["enable_prime_tower"] = "1";
    json colours = json::array();
    for (const auto &material : materials) colours.push_back(material.at("colour"));
    if (!compact && !project.contains("filament_colour")) {
        const auto source_colours = request.value("source_slot_colours", json::object());
        for (std::size_t i = colours.size(); i < selections.size(); ++i) {
            colours.push_back(source_slot_colour(source_colours, i));
        }
    }
    resolved["filament_colour"] = colours;
    resolved["filament_multi_colour"] = colours;
    if (slicer == "OrcaSlicer" &&
        !resolve_process_overrides(request, target).contains("precise_outer_wall")) {
        resolved["precise_outer_wall"] = "0";
    }
    return resolved;
}

json prepare_source_merge_project(const json &project, const json &filament_snapshot) {
    return prepare_source_merge_project(project, filament_snapshot, MaterialContext(filament_snapshot));
}

json prepare_source_merge_project(const json &project, const json &filament_snapshot,
                                  const MaterialContext &fields) {
    json result = project;
    const auto count = project.at("filament_settings_id").size();
    fields.complete_defaults(result);
    const auto difference_key = filament_snapshot.at("difference_list_key").get<std::string>();
    const auto difference_offset = filament_snapshot.at("filament_slot_offset").get<std::size_t>();
    const auto difference_trailing = filament_snapshot.at("trailing_entry_count").get<std::size_t>();
    const bool scoped_markers = filament_snapshot.value("scoped_difference_entries", false);
    if (filament_count(project) > count) {
        const json source = result;
        preserve_selected_slots(result, source, {{"filament_slot_mode", "compact"}}, count,
            difference_key, difference_offset, difference_trailing,
            scoped_markers, true, fields);
    }
    return result;
}

json source_merge_dialect(const json &dialect, const json &project) {
    return source_merge_dialect(dialect, project, MaterialContext(dialect.at("filament_snapshot")));
}

json source_merge_dialect(const json &dialect, const json &project, const MaterialContext &fields) {
    json result = dialect;
    auto &snapshot = result["filament_snapshot"];
    auto &rules = snapshot["array_rules"];
    rules = json::array();
    const auto count = filament_count(project);
    for (const auto &[key, values] : project.items()) {
        if (!values.is_array() || values.empty() || count == 0) continue;
        const bool matrix = key == "flush_volumes_matrix";
        if (!matrix && !fields.is_material(key) && key != "flush_volumes_vector") continue;
        std::size_t width = 1;
        if (matrix) {
            // Legacy format contracts can retain extra square planes. The axes of
            // this field are known independently from any material group widths.
            const auto plane_size = count * count;
            if (values.size() % plane_size)
                throw_slot_layout_error(fields.target().source(project, json::object()), count, count,
                    key, SlotDomain::matrix, values.size(), "expected complete square material planes");
            width = values.size() / plane_size;
        } else {
            const auto layout = fields.layout(project, key, count, values.size() == 1);
            const auto first = layout.slots.front().size;
            if (std::all_of(layout.slots.begin(), layout.slots.end(),
                [first](const auto &range) { return range.size == first; })) width = first;
        }
        rules.push_back({{"keys", json::array({key})}, {"selection", matrix ? "matrix" : key == "filament_self_index" ? "slot_index" : "default_or_group"},
                         {"group_size", width}, {"broadcast_singleton", !matrix && values.size() == 1},
                         {"material_source_override", true}});
    }
    snapshot["merged_difference_list_singleton"] = true;
    snapshot["merged_preserve_default_filament_profile"] = true;
    snapshot["merged_preserve_first_source_keys"] = json::array();
    return result;
}

}  // namespace fatcat::detail
