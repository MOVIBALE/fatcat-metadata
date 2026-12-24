#include "project_layout.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <functional>
#include <limits>
#include <numeric>

#include "difference_index.h"
#include "fatcat/metadata_components.h"
#include "fatcat/wipe_tower.h"
#include "native_slot_schema.h"

namespace fatcat::detail {
namespace {
using json = nlohmann::json;
using Widths = std::vector<std::size_t>;
constexpr const char *slot_identities[] = {"filament_settings_id", "filament_colour", "filament_ids", "filament_type"};

std::optional<std::size_t> positive(std::string_view text) {
    std::size_t number = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, number);
    if (parsed.ec != std::errc{} || parsed.ptr != end || number == 0) return std::nullopt;
    return number;
}

std::optional<std::size_t> native_index(const json &value) {
    if (value.is_number_integer() && value >= 0) return value.get<std::size_t>();
    if (!value.is_string()) return std::nullopt;
    const auto &s = value.get_ref<const std::string &>();
    return s == "0" ? std::optional<std::size_t>(0) : positive(s);
}

std::optional<std::size_t> next_owner(const json &value, std::size_t previous, std::size_t count) {
    const auto id = native_index(value);
    if (!id || !*id || *id > count || (*id != previous && *id != previous + 1)) return std::nullopt;
    return id;
}

MaterialLayout ranges_from(const Widths &widths) {
    MaterialLayout result;
    result.native_groups = true;
    std::size_t begin = 0;
    for (auto width : widths) {
        result.slots.push_back({begin, width});
        begin += width;
    }
    return result;
}

const char *domain_name(SlotDomain domain) {
    switch (domain) {
    case SlotDomain::material: return "material";
    case SlotDomain::variant: return "material_variant";
    case SlotDomain::owner: return "slot_owner";
    case SlotDomain::device: return "material_device";
    case SlotDomain::directory: return "device_width_directory";
    case SlotDomain::scoped: return "scoped_metadata";
    case SlotDomain::pairs: return "flush_pairs";
    case SlotDomain::matrix: return "flush_matrix";
    case SlotDomain::unresolved: return "unresolved_slot_axis";
    }
    return "unknown";
}

std::string text_member(const json &object, const char *key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool field_name(std::string_view text) {
    return !text.empty() && text.size() <= 128 &&
           text.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == text.npos;
}

std::size_t length(const json &value) { return value.is_array() ? value.size() : 0; }

std::string_view trim_native_token(std::string_view token) {
    constexpr std::string_view whitespace = " \t\r\n\f\v";
    const auto first = token.find_first_not_of(whitespace);
    if (first == token.npos) return token.substr(0, 0);
    return token.substr(first, token.find_last_not_of(whitespace) - first + 1);
}

// ConfigOptionStrings uses a semicolon-separated C-style list. Commas are
// ordinary characters, and a quoted entry may also include semicolons.
std::optional<json> native_string_list(std::string_view input) {
    json values = json::array();
    while (!input.empty()) {
        const auto start = input.find_first_not_of(" \t");
        if (start == input.npos) break;
        input.remove_prefix(start);
        if (input.front() == '"') {
            input.remove_prefix(1);
            std::string entry;
            while (!input.empty() && input.front() != '"') {
                char c = input.front();
                input.remove_prefix(1);
                if (c == '\\') {
                    if (input.empty()) return std::nullopt;
                    c = input.front();
                    input.remove_prefix(1);
                    if (c == 'n') c = '\n';
                    else if (c == 'r') c = '\r';
                }
                entry += c;
            }
            if (input.empty()) return std::nullopt;
            input.remove_prefix(1);
            input.remove_prefix(std::min(input.size(), input.find_first_not_of(" \t")));
            values.push_back(std::move(entry));
        } else {
            const auto end = input.find(';');
            values.push_back(std::string(input.substr(0, end)));
            input.remove_prefix(std::min(end, input.size()));
        }
        if (input.empty()) break;
        if (input.front() != ';') return std::nullopt;
        input.remove_prefix(1);
        if (input.empty()) values.push_back("");
    }
    return values;
}

std::optional<json> decode_slot_vector(const json &value, NativeVectorEncoding encoding) {
    std::string_view input = value.get_ref<const std::string &>();
    if (encoding == NativeVectorEncoding::strings) return native_string_list(input);
    json rows = json::array();
    while (!input.empty()) {
        const auto end = input.find(',');
        const auto token = trim_native_token(input.substr(0, end));
        if (token.empty()) return std::nullopt;
        rows.push_back(std::string(token));
        if (end == input.npos) break;
        input.remove_prefix(end + 1);
    }
    return rows;
}

bool uses_native_vector_encodings(const SourceDialect &source) {
    return source.slicer == "OrcaSlicer" || source.slicer.empty() ||
           (source.slicer == "BambuStudio" && source.version == "02.08.01.55");
}

std::optional<SlotDomain> serialized_domain(std::string_view key, NativeSlotDomain role) {
    if (key == "filament_self_index") return SlotDomain::owner;
    if (key == "flush_volumes_matrix") return SlotDomain::matrix;
    if (key == "flush_volumes_vector") return SlotDomain::pairs;
    if (key == "inherits_group" || key == "different_settings_to_system" || key == "compatible_machine_expression_group")
        return SlotDomain::scoped;
    if (key == "nozzle_diameter" || key == "nozzle_volume_type" || key == "extruder_max_nozzle_count" ||
        key == "extruder_nozzle_stats" || key == "extruder_variant_list") return SlotDomain::device;
    if (role == NativeSlotDomain::variant) return SlotDomain::variant;
    if (role == NativeSlotDomain::device) return SlotDomain::device;
    if (role == NativeSlotDomain::material) return SlotDomain::material;
    return std::nullopt;
}

// Orca 2.5.1 PrintConfig.hpp: value 4 is reserved in the serialized NozzleVolumeType enum.
constexpr std::array<std::string_view, 7> orca_volume_types = {
    "Standard", "High Flow", "Hybrid", "TPU High Flow", "", "E3D High Flow", "Extra High Flow",
};

std::size_t orca_nozzles_on_extruder(const json &project, std::size_t extruder) {
    const auto entry = [&](const char *key) -> const json * {
        const auto it = project.find(key);
        return it != project.end() && it->is_array() && extruder < it->size() ? &it->at(extruder) : nullptr;
    };
    // ToolOrdering::build_nozzle_groups uses the installed volume counts when present,
    // otherwise the printer's per-extruder nozzle capacity (one by default).
    const auto *stats = entry("extruder_nozzle_stats");
    std::map<std::string_view, std::size_t> installed;
    if (stats && stats->is_string()) {
        std::string_view remaining = stats->get_ref<const std::string &>();
        while (!remaining.empty()) {
            const auto sep = remaining.find('|');
            const auto token = remaining.substr(0, sep);
            const auto hash = token.find('#');
            const auto type = token.substr(0, hash);
            if (hash != token.npos && !type.empty() &&
                std::find(orca_volume_types.begin(), orca_volume_types.end(), type) != orca_volume_types.end()) {
                int count = 0;
                const auto end = token.data() + token.size();
                const auto parsed = std::from_chars(token.data() + hash + 1, end, count);
                if (parsed.ec == std::errc{} && parsed.ptr == end && count >= 0) installed[type] = count;
            }
            if (sep == remaining.npos) break;
            remaining.remove_prefix(sep + 1);
        }
    }
    if (installed.empty()) {
        const auto *capacity = entry("extruder_max_nozzle_count");
        return capacity ? native_index(*capacity).value_or(1) : 1;
    }
    const auto *volume = entry("nozzle_volume_type");
    const std::string_view type = volume && volume->is_string() ?
        std::string_view(volume->get_ref<const std::string &>()) : "Standard";
    if (type != "Hybrid") return installed[type];
    std::size_t count = 0;
    for (const auto &item : installed) count += item.second;
    return count;
}

bool orca_valid_route(const json &project, std::string_view key, std::size_t index) {
    if (key == "filament_volume_map") return index < orca_volume_types.size() && !orca_volume_types[index].empty();
    const auto diameters = project.find("nozzle_diameter");
    const auto extruders = diameters == project.end() ? 1 : std::max<std::size_t>(1, length(*diameters));
    if (key == "filament_map") return index > 0 && index <= extruders;
    // The CLI can serialize PrintConfig's default 1 even on a single-nozzle printer.
    if (index <= 1) return true;
    for (std::size_t tool = 0; tool < extruders; ++tool) {
        const auto count = orca_nozzles_on_extruder(project, tool);
        if (index < count) return true;  // Physical nozzle IDs are zero-based across the toolheads.
        index -= count;
    }
    return false;
}

void normalize_orca_variant_tables(json &project, std::size_t count) {
    // Sparse settings fragments without variant metadata keep their implicit single-width layout.
    if (!project.contains("filament_self_index") && !project.contains("filament_extruder_variant") &&
        !project.contains("extruder_variant_list")) return;
    auto &owners = project.emplace("filament_self_index", json::array()).first.value();
    if (owners.is_array() && owners.size() < count) {
        // PresetBundle rebuilds a short owner vector as 1..N. Validate supplied IDs first.
        std::size_t last = 0;
        for (const auto &entry : owners) {
            const auto id = next_owner(entry, last, count);
            if (!id) return;  // ProjectLayout reports the original malformed owner table.
            last = *id;
        }
        owners = json::array();
        for (std::size_t i = 0; i < count; ++i) owners.push_back(std::to_string(i + 1));
    }
    auto &labels = project.emplace("filament_extruder_variant", json::array()).first.value();
    if (labels.is_array() && labels.size() < count)
        labels.get_ref<json::array_t &>().resize(count, "Direct Drive Standard");
}

// The packaged Orca 2.2.4 U1 project has four physical tools and a single
// material transition plane. Sparse imports can retain a custom version label.
bool legacy_u1_plane(const json &project) {
    if (text_member(project, "printer_model") != "Snapmaker U1") return false;
    const auto nozzles = project.find("nozzle_diameter");
    const auto ids = project.find("filament_settings_id");
    const auto matrix = project.find("flush_volumes_matrix");
    if (nozzles == project.end() || length(*nozzles) != 4 || ids == project.end() || matrix == project.end()) return false;
    const auto slots = length(*ids);
    const auto cells = length(*matrix);
    return slots && cells / slots == slots && cells % slots == 0;
}

// Bambu saves disabled mixed-filament settings as their single schema default.
// A non-default value has slot identity and cannot use this representation.
bool neutral_mixed_default(std::string_view key, const json &value) {
    if (key == "filament_is_mixed" || key == "filament_mixed_gradient" ||
        key == "filament_mixed_gradient_per_part") return value == "0";
    if (key == "filament_mixed_components" || key == "filament_mixed_sublayer_ratios" ||
        key == "filament_mixed_gradient_range" || key == "filament_mixed_gradient_curve") return value == "";
    return false;
}

MaterialLayout device_ranges(const json &project, const SourceDialect &source,
                             const std::string &key, std::size_t count, std::size_t total) {
    if (total == count) return ranges_from(Widths(count, 1));
    const auto ids = project.find("filament_settings_id");
    const auto parents = project.find("inherits_group");
    const auto filament_ids = project.find("filament_ids");
    const auto differences = project.find("different_settings_to_system");
    Widths widths(count);
    std::size_t remaining = total, missing = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const bool has_difference_row = differences != project.end() && differences->is_array() &&
            differences->size() == count + 2 && differences->at(i + 1).is_string();
        if (has_difference_row && difference_tokens(differences->at(i + 1).get_ref<const std::string &>()).count(key)) {
            // An edited device vector may change its parent's width. Opposite
            // changes on two slots can leave the flattened total unchanged.
            ++missing;
            continue;
        }
        const auto width_at = [&](json::const_iterator entry, std::size_t index) {
            if (entry == project.end() || !entry->is_array() || index >= entry->size() ||
                !entry->at(index).is_string()) return std::optional<std::size_t>();
            return native_device_width(source.slicer, source.version,
                                       entry->at(index).get_ref<const std::string &>(), key);
        };
        auto width = width_at(ids, i);
        if (!width) width = width_at(parents, i + 1);
        // A public material ID is useful only for a non-overridden field with
        // no declared parent, and only when its compatible system presets agree.
        const bool no_parent = parents == project.end() || (parents->is_array() &&
            parents->size() == count + 2 && parents->at(i + 1) == "");
        if (!width && no_parent && has_difference_row && filament_ids != project.end() &&
            filament_ids->is_array() && filament_ids->size() == count && filament_ids->at(i).is_string()) {
            width = native_device_id_width(source.slicer, source.version,
                filament_ids->at(i).get_ref<const std::string &>(), key, text_member(project, "printer_settings_id"));
        }
        if (width) {
            if (*width > remaining) return {};
            widths[i] = *width;
            remaining -= *width;
        } else ++missing;
    }
    // Positive segment widths have exactly one solution in either case.
    if (missing == 1 && remaining > 0) {
        *std::find(widths.begin(), widths.end(), 0) = remaining;
    } else if (remaining == missing) {
        std::replace(widths.begin(), widths.end(), std::size_t{0}, std::size_t{1});
    } else if (remaining > missing && missing > 1) {
        // Cropping to a known prefix or suffix does not require knowing how
        // the unresolved interior splits. Zero width marks an unproven range.
        MaterialLayout result;
        result.slots.resize(count, {0, 0});
        std::size_t begin = 0, end = total;
        for (std::size_t i = 0; i < count && widths[i]; ++i) {
            result.slots[i] = {begin, widths[i]};
            begin += widths[i];
        }
        for (std::size_t i = count; i && widths[i - 1]; --i) {
            end -= widths[i - 1];
            result.slots[i - 1] = {end, widths[i - 1]};
        }
        return result;
    } else return {};
    return ranges_from(widths);
}

double normalize_hotend_diameter(json &value, const std::string &field) {
    // Bambu's project JSON loader expects numbers in option arrays to be strings.
    if (value.is_number()) value = value.dump();
    double diameter = 0;
    if (!value.is_string() || !parse_finite_decimal_string(value.get_ref<const std::string &>(), diameter) ||
        diameter <= 0)
        throw MetadataComponentsError(field + " must be a finite positive nozzle diameter");
    return diameter;
}

void complete_hotend_diameters(json &project, std::size_t total) {
    auto &diameters = project["extruder_nozzle_diameter"];
    if (!diameters.is_null() && !diameters.is_array())
        throw MetadataComponentsError("extruder_nozzle_diameter must be an array of installed nozzle diameters");
    const bool complete = diameters.is_array() && diameters.size() == total;
    auto &nominal = project.at("nozzle_diameter").at(0);
    const bool missing_nominal = nominal.is_null() || nominal == "" || nominal == "nil";
    std::optional<double> common;
    std::string common_text;
    if (!missing_nominal) {
        common = normalize_hotend_diameter(nominal, "nozzle_diameter[0]");
        common_text = nominal.get<std::string>();
    }
    for (std::size_t i = 0; i < diameters.size(); ++i) {
        auto &value = diameters.at(i);
        if (!complete && (value.is_null() || value == "")) continue;
        const auto field = "extruder_nozzle_diameter[" + std::to_string(i) + "]";
        const double diameter = normalize_hotend_diameter(value, field);
        if (complete && !missing_nominal) continue;  // Complete per-slot records may have distinct diameters.
        if (common && *common != diameter) {
            if (complete)
                throw MetadataComponentsError("nozzle_diameter[0] cannot be inferred from mixed extruder_nozzle_diameter values");
            throw MetadataComponentsError(field + " conflicts with " + common_text +
                                          " mm while inferring the incomplete extruder_nozzle_diameter table");
        }
        if (!common) {
            common = diameter;
            common_text = value.get<std::string>();
        }
    }
    if (!common) throw MetadataComponentsError("extruder_nozzle_diameter cannot be inferred without a valid nozzle diameter");
    if (!complete) diameters = json::array_t(total, common_text);
    if (missing_nominal) nominal = common_text;
}

}  // namespace

std::optional<std::size_t> hotend_tool_capacity(const json &project) {
    const auto mode = project.find("handle_hotend_as_extruder");
    if (mode == project.end() || !(*mode == "1" || *mode == true || *mode == 1)) return {};
    const auto diameters = project.find("nozzle_diameter");
    if (diameters == project.end() || length(*diameters) != 1) return {};
    const auto counts = project.find("extruder_max_nozzle_count");
    if (counts == project.end() || !counts->is_array()) return {};
    std::size_t capacity = 0;
    for (const auto &count : *counts) capacity = std::max(capacity, native_index(count).value_or(0));
    return capacity > 1 ? std::optional(capacity) : std::nullopt;
}

std::optional<std::size_t> material_slot_tool_limit(const json &project) {
    if (project.value("printer_model", std::string()) == "Snapmaker U1") return {};
    const auto ams_nozzles = project.find("ams_nozzle_idx");
    const auto ams_nozzle = ams_nozzles != project.end() && ams_nozzles->is_array() &&
        !ams_nozzles->empty() ? native_index(ams_nozzles->front()) : std::nullopt;
    if (const auto changer = hotend_tool_capacity(project)) {
        // The nozzle changer supports at most four external AMS units in total.
        constexpr std::size_t max_ams_units = 4;
        if (ams_nozzle && *ams_nozzle < *changer) {
            constexpr auto extra_slots = max_ams_units * slots_per_ams;
            return std::min(*changer, std::numeric_limits<std::size_t>::max() - extra_slots) + extra_slots;
        }
        return changer;
    }
    if (ams_nozzle) return {};

    const auto diameters = project.find("nozzle_diameter");
    const auto shared_feeder = project.find("single_extruder_multi_material");
    if (diameters != project.end() && diameters->is_array() && diameters->size() > 1 &&
        shared_feeder != project.end() &&
        (*shared_feeder == "0" || *shared_feeder == false || *shared_feeder == 0)) {
        return diameters->size();
    }
    return {};
}

json tool_capacity_issue(const json &plate, std::size_t slots, std::size_t limit, bool includes_ams) {
    const auto message = "Selected " + std::to_string(slots) + " material slots for " +
        (includes_ams ? "a capacity of " + std::to_string(limit) + " with external AMS"
                      : std::to_string(limit) + " physical tools");
    return {{"code", "tool_capacity_exceeded"}, {"material_index", nullptr},
            {"material_name", ""}, {"material_type", ""},
            {"build_plate_uid", plate.at("build_plate_uid")}, {"message", message}};
}

std::map<std::size_t, std::size_t> normalize_hotend_inventory(json &project, std::size_t capacity) {
    // The changer predicate also accepts typed JSON inputs. Emit Bambu's native option encoding.
    project["handle_hotend_as_extruder"] = "1";
    for (auto &limit : project.at("extruder_max_nozzle_count"))
        if (limit.is_number_unsigned()) limit = limit.dump();
    const auto counts = project.find("extruder_nozzle_count");
    if (counts == project.end() || !counts->is_array() || counts->empty())
        throw MetadataComponentsError("extruder_nozzle_count must specify the installed hotend count");
    std::size_t total = 0;
    for (auto &value : *counts) {
        const auto count = native_index(value);
        if (!count || *count > std::numeric_limits<std::size_t>::max() - total)
            throw MetadataComponentsError("extruder_nozzle_count must contain valid non-negative counts");
        total += *count;
        if (value.is_number()) value = std::to_string(*count);
    }
    const auto types = project.find("extruder_nozzle_volume_type");
    if (types == project.end() || !types->is_array() || types->size() != total)
        throw MetadataComponentsError("extruder_nozzle_volume_type must have one entry per installed hotend");
    if (!total) return {};  // All requested heads are uninstalled.
    auto &slots = project["extruder_nozzle_slot"];
    const bool explicit_slots = slots.is_array() && slots.size() == total;
    // PresetBundle rebuilds the inventory unless both per-slot tables cover every installed record.
    if (!explicit_slots) slots = json::array_t(total);
    complete_hotend_diameters(project, total);
    constexpr std::array<std::string_view, 6> names = {
        "Standard", "High Flow", "Hybrid", "TPU High Flow", "TPU285", "E3D High Flow"};
    std::map<std::size_t, std::size_t> installed;
    for (std::size_t row = 0; row < total; ++row) {
        const auto slot = explicit_slots ? native_index(slots.at(row)) : std::optional(row);
        if (!slot || *slot >= capacity)
            throw MetadataComponentsError("extruder_nozzle_slot is outside the physical hotend range");
        const auto &type = types->at(row);
        if (!type.is_string()) throw MetadataComponentsError("unknown installed Bambu nozzle volume type");
        const auto it = std::find(names.begin(), names.end(), type.get_ref<const std::string &>());
        if (it == names.end()) throw MetadataComponentsError("unknown installed Bambu nozzle volume type");
        slots.at(row) = std::to_string(*slot);
        installed[*slot] = static_cast<std::size_t>(it - names.begin());
    }
    return installed;
}

bool allows_uniform_short_variant(std::string_view key, const json &value) {
    return value == "nil" ||
           (key != "filament_retract_length_toolchange" && key != "filament_retract_restart_extra_toolchange");
}

TargetDialect TargetDialect::from_target(const json &target) {
    const auto contract = target.find("target_contract");
    if (contract == target.end()) return {};
    return {{text_member(*contract, "slicer_id"), text_member(*contract, "application_version")},
            text_member(*contract, "saved_project_format_version")};
}

SourceDialect TargetDialect::source(const json &project, const json &request) const {
    SourceDialect result{text_member(request, "source_slicer"), text_member(request, "source_version")};
    if (result.slicer.empty()) result.slicer = text_member(project, "source_slicer");
    if (result.slicer.empty()) result.slicer = text_member(project, "slicer_id");
    if (result.version.empty()) result.version = text_member(project, "source_version");
    if (result.version.empty()) result.version = text_member(project, "version");
    if (result.slicer.empty()) {
        // The output target cannot identify the writer of a shared saved format.
        if (shared_bambu_orca_format(result.version)) return result;
        result.slicer = application.slicer;
    }
    // A project format identifies a schema only within its producing slicer.
    if (const auto release = known_native_release(result.slicer, result.version); !release.empty())
        result.version = std::string(release);
    else if (result.slicer == application.slicer && !saved_format.empty() && result.version == saved_format)
        result.version = application.version;
    return result;
}

bool ProjectLayout::describes(const json &project, const json &request, const SourceDialect &dialect) {
    if (dialect.slicer.empty()) return shared_bambu_orca_format(dialect.version);
    if (dialect.slicer != "BambuStudio" && dialect.slicer != "OrcaSlicer") return false;
    const bool source_hint = !text_member(request, "source_slicer").empty() || !text_member(request, "source_version").empty() ||
        !text_member(project, "source_slicer").empty() || !text_member(project, "slicer_id").empty() ||
        !text_member(project, "source_version").empty();
    // Older Orca projects (including the retained U1 format) use one flush plane
    // for the entire tool changer and predate the independent material-variant axis.
    if (dialect.slicer == "OrcaSlicer" && !project.contains("filament_self_index")) {
        if (!source_hint && dialect.version.empty()) return false;
        if (legacy_orca_slot_format(dialect.version)) return false;
        // Keep the legacy U1 layout only for an anonymous, non-version label.
        // Any identified producer or numeric release uses native validation.
        return source_hint || dialect.version.find_first_of("0123456789") != std::string::npos || !legacy_u1_plane(project);
    }
    const auto names = project.find("filament_extruder_variant");
    // Standalone settings fragments can omit archive headers. Native variants have
    // names; older target-binding fragments store anonymous ordinal placeholders.
    const auto named = [](const json &labels) {
        return labels.is_array() && std::any_of(labels.begin(), labels.end(), [](const json &entry) {
            return entry.is_string() && entry.get_ref<const std::string &>().find_first_not_of("0123456789") != std::string::npos;
        });
    };
    bool named_owners = false;
    if (project.contains("filament_self_index") && names != project.end()) {
        if (names->is_string() && uses_native_vector_encodings(dialect)) {
            const auto labels = native_string_list(names->get_ref<const std::string &>());
            named_owners = !labels || named(*labels);
        } else named_owners = named(*names);
    }
    // Native project archives carry an extruder variant list or scoped preset metadata.
    // A source hint also identifies native fragments that omit the surrounding machine.
    return named_owners || source_hint ||
           project.contains("filament_dev_value_count") || project.contains("inherits_group") ||
           project.contains("extruder_variant_list") || text_member(project, "from") == "project";
}

static bool uses_orca_variant_layout(const SourceDialect &source) {
    return source.slicer == "OrcaSlicer" && (source.version == "2.5.1" || source.version == "2.5.3" ||
                                           source.version == "02.08.01.55");
}

void normalize_native_slot_encodings(json &project, const SourceDialect &source, const MaterialContext &materials) {
    if (uses_native_vector_encodings(source)) {
        for (auto &[key, value] : project.items()) {
            if (value.is_array()) continue;
            const auto encoding = native_vector_encoding(key);
            if (encoding == NativeVectorEncoding::none) continue;
            // An ambiguous field keeps its wire representation. ProjectLayout
            // decodes it for comparison without assigning it to a producer's axis.
            const auto domain = serialized_domain(key, materials.source_domain(source, key));
            if (!domain) continue;
            const auto ids = project.find("filament_settings_id");
            const auto count = ids == project.end() ? 0 : length(*ids);
            auto rows = value.is_string() ? decode_slot_vector(value, encoding) : std::nullopt;
            if (!rows)
                throw_slot_layout_error(source, count, count, key, *domain, 0, "expected an array or a valid serialized vector");
            value = std::move(*rows);
        }
    }
    std::size_t count = 0;
    for (auto key : slot_identities) {
        const auto ids = project.find(key);
        if (ids != project.end()) { count = length(*ids); break; }
    }
    if (!count) return;
    const bool orca_variants = uses_orca_variant_layout(source);
    if (orca_variants) {
        normalize_orca_variant_tables(project, count);
        // PresetBundle::set_num_filaments keeps the first route and fills new slots.
        for (std::string_view key : {"filament_map", "filament_nozzle_map", "filament_volume_map"}) {
            auto values = project.find(key);
            if (values == project.end() || !values->is_array()) continue;
            if (key == "filament_nozzle_map") {
                for (auto &row : *values) {
                    if (auto *token = row.get_ptr<std::string *>()) *token = trim_native_token(*token);
                }
            }
            if (count == 1 || values->size() != 1) continue;
            const auto index = native_index(values->front());
            if (index && orca_valid_route(project, key, *index)) {
                const int fill = key == "filament_map" ? 1 : 0;
                const json default_route = values->front().is_string() ? json(std::to_string(fill)) : json(fill);
                values->get_ref<json::array_t &>().resize(count, default_route);
            }
        }
    }
    // The native loader completes a truncated tail from the first load/unload pair.
    auto pairs = project.find("flush_volumes_vector");
    if (orca_variants && pairs != project.end() && pairs->is_array() && pairs->size() == 8 &&
        std::all_of(pairs->begin(), pairs->end(), [](const auto &v) { return v == "140" || v == 140; })) {
        // The CLI can serialize PrintConfig's four default pairs for any palette size.
        const auto fill = pairs->front();
        pairs->get_ref<json::array_t &>().resize(2 * count, fill);
    } else if (pairs != project.end() && pairs->is_array() && pairs->size() > count && pairs->size() < 2 * count) {
        const auto first_pair = json::array({pairs->at(0), pairs->at(1)});
        while (pairs->size() < 2 * count) pairs->push_back(first_pair[pairs->size() % 2]);
    }
    // Split the legacy combined row before projection or a material-specific edit.
    auto differences = project.find("different_settings_to_system");
    if (differences == project.end() || !differences->is_array() || differences->size() != 1 ||
        !differences->front().is_string()) return;
    const auto tokens = difference_tokens(differences->front().get_ref<const std::string &>());
    const bool legacy_orca = source.slicer == "OrcaSlicer" &&
        (source.version == "2.4.2" || legacy_orca_slot_format(source.version));
    const bool built_in_bambu = source.slicer == "BambuStudio" && text_member(project, "from") == "project" &&
        text_member(project, "name") == "project_settings" && project.contains("extruder_variant_list") &&
        !project.contains("inherits_group") && !project.contains("filament_dev_value_count") &&
        tokens.count("enable_prime_tower") && tokens.count("filament_colour") && tokens.count("filament_multi_colour");
    if (!legacy_orca && !built_in_bambu) return;
    std::vector<std::string> process, filament, printer;
    for (const auto &key : tokens) {
        if (key == "printer_settings_id") printer.push_back(key);
        else if (is_material_domain(materials.source_domain(source, key))) filament.push_back(key);
        else if (legacy_orca && legacy_orca_printer_option(key)) printer.push_back(key);
        else process.push_back(key);
    }
    *differences = json::array_t(count + 2, render_difference_tokens(filament));
    differences->front() = render_difference_tokens(process);
    differences->back() = render_difference_tokens(printer);
}

bool SlotPlan::identity(std::size_t count) const {
    if (source_slots.size() != count) return false;
    for (std::size_t i = 0; i < count; ++i) if (source_slots[i] != i) return false;
    return true;
}

[[noreturn]] void throw_slot_layout_error(const SourceDialect &source, std::size_t source_slots,
                                          std::size_t target_slots, std::string_view key, SlotDomain domain,
                                          std::size_t actual, std::string_view reason, bool declared_field) {
    // Keep arbitrary input values, preset names and descriptor text out of diagnostics.
    const bool selection = key == "filament_source_slots" || key == "default_filament_source_slot" ||
        key == "merge_sources" || key == "source_slot_id" || key == "source_slot_index" || key == "slots" || key == "extruder";
    const bool safe_declared = declared_field && field_name(key) && key.find_first_of("0123456789") == key.npos;
    const auto field = selection || known_native_field(key) || safe_declared ? std::string(key) : std::string("unknown");
    const auto slicer = known_native_slicer(source.slicer) ? source.slicer : std::string();
    // An anonymous shared format still has a public, canonical saved version.
    const auto version_slicer = source.slicer.empty() && shared_bambu_orca_format(source.version)
        ? std::string_view("BambuStudio") : std::string_view(slicer);
    const std::string version(known_native_release(version_slicer, source.version));
    json detail = {{"kind", "template_layout_error"}, {"field", field},
        {"domain", domain_name(domain)}, {"source_slots", source_slots}, {"target_slots", target_slots},
        {"actual_length", actual}, {"source_slicer", slicer}, {"source_version", version}, {"reason", reason}};
    throw ProjectSettingsError(field + " has an unresolved slot shape: " + std::string(reason), detail.dump());
}

[[noreturn]] void ProjectLayout::fail(std::string_view key, SlotDomain domain,
                                      std::size_t actual, std::string_view reason) const {
    if (domain == SlotDomain::unresolved) reason = "indexed producer releases do not share a slot axis";
    throw_slot_layout_error(source, count, target_slots_, key, domain, actual, reason);
}

ProjectLayout::ProjectLayout(const json &project, SourceDialect dialect,
                             const MaterialContext &materials, std::size_t target_slots)
    : source(std::move(dialect)), target_slots_(target_slots) {
    bool found_count = false;
    for (const char *key : slot_identities) {
        const auto it = project.find(key);
        if (it == project.end()) continue;
        const auto n = length(*it);
        if (!it->is_array() || (found_count && count != n) || (std::string_view(key) == "filament_settings_id" && !n))
            fail(key, SlotDomain::material, n, "slot counts disagree");
        count = n;
        found_count = true;
        if (!target_slots) target_slots_ = count;
    }
    if (!count) return;
    const auto nozzles = project.find("nozzle_diameter");
    if (nozzles != project.end() && nozzles->is_array() && !nozzles->empty()) extruders = nozzles->size();

    const auto owners = project.find("filament_self_index");
    const auto labels = project.find("filament_extruder_variant");
    Widths widths;
    if (owners != project.end()) {
        widths.assign(count, 0);
        std::size_t last = 0;
        if (!owners->is_array()) fail("filament_self_index", SlotDomain::owner, 0, "expected an owner vector");
        for (const auto &entry : *owners) {
            const auto id = next_owner(entry, last, count);
            if (!id)
                fail("filament_self_index", SlotDomain::owner, owners->size(), "owners must be consecutive one-based slots");
            ++widths[*id - 1];
            last = *id;
        }
        if (last != count) fail("filament_self_index", SlotDomain::owner, owners->size(), "missing slot owner");
        fields["filament_self_index"] = {SlotDomain::owner, ranges_from(widths)};
    }
    if (labels != project.end()) {
        if (!labels->is_array() || (owners == project.end() ? labels->size() != count : labels->size() != owners->size()) ||
            !std::all_of(labels->begin(), labels->end(), [](const auto &v) { return v.is_string() && v != ""; }))
            fail("filament_extruder_variant", SlotDomain::variant, length(*labels), "variant labels and slot owners disagree");
        if (widths.empty()) widths.assign(count, 1);
        fields["filament_extruder_variant"] = {SlotDomain::variant, ranges_from(widths)};
    }
    native_variants_ = !widths.empty();
    const auto entries = project.find("filament_dev_value_count");
    if (entries != project.end()) {
        const auto invalid = [&] { fail("filament_dev_value_count", SlotDomain::directory,
                                        length(*entries), "invalid field width directory"); };
        if (!entries->is_array()) invalid();
        fields["filament_dev_value_count"] = {SlotDomain::directory, {}};
        for (const auto &entry : *entries) {
            if (!entry.is_string()) invalid();
            const auto &line = entry.get_ref<const std::string &>();
            const auto colon = line.find(':');
            if (colon == std::string::npos) invalid();
            const auto key = line.substr(0, colon);
            if (!field_name(key) || key.rfind("filament_dev_", 0) != 0 ||
                fields.count(key) || !project.contains(key) || !project.at(key).is_array()) invalid();
            const auto total = project.at(key).size();
            Widths segments;
            std::size_t remaining = total;
            std::string_view tail(line.data() + colon + 1, line.size() - colon - 1);
            for (;;) {
                const auto comma = tail.find(',');
                const auto width = positive(tail.substr(0, comma));
                if (!width || *width > remaining || segments.size() == count) invalid();
                segments.push_back(*width);
                remaining -= *width;
                if (comma == tail.npos) break;
                tail.remove_prefix(comma + 1);
            }
            if (segments.size() != count || remaining) invalid();
            directory.push_back(key);
            fields[key] = {SlotDomain::device, ranges_from(segments)};
        }
    }
    const bool bbl = source.slicer == "BambuStudio";
    const bool orca_variants = uses_orca_variant_layout(source);
    // 2.4.2 CLI exports can serialize a single native option value for every
    // filament, including when the owner table has one row per material.
    const bool orca_242 = source.slicer == "OrcaSlicer" && source.version == "2.4.2";
    for (const auto &[key, value] : project.items()) {
        if (fields.count(key)) continue;
        auto n = length(value);
        if (key == "compatible_process_expression_group" && value.is_array() && !n) continue;
        SlotDomain domain = SlotDomain::material;
        MaterialLayout layout;
        if (key == "inherits_group" || key == "different_settings_to_system" ||
            key == "compatible_machine_expression_group") {
            // PresetBundle writes process and filament conditions and can also serialize the printer row.
            const bool valid_size = n == count + 2 || (key == "compatible_machine_expression_group" && n == count + 1);
            // Native defaults can leave the whole registration vector empty.
            if (value.is_array() && value.empty()) continue;
            if (!value.is_array() || !valid_size ||
                !std::all_of(value.begin(), value.end(), [](const auto &v) { return v.is_string(); }))
                fail(key, SlotDomain::scoped, n, "inconsistent process, filament and machine entries");
            domain = SlotDomain::scoped;
        } else if (key == "flush_volumes_matrix") {
            domain = SlotDomain::matrix;
            if (!value.is_array() || n / count / count != extruders || n % count || (n / count) % count)
                fail(key, domain, n, "expected one square material matrix per physical extruder");
        } else if (key == "flush_volumes_vector") {
            domain = SlotDomain::pairs;
            if (n != 2 * count) fail(key, domain, n, "expected a load/unload pair per slot");
            layout = ranges_from(Widths(count, 2));
        } else {
            const auto role = materials.source_domain(source, key);
            if (role == NativeSlotDomain::fixed || role == NativeSlotDomain::unknown) continue;
            if (role == NativeSlotDomain::ambiguous) {
                const auto encoding = native_vector_encoding(key);
                if (value.is_string() && encoding != NativeVectorEncoding::none) {
                    // An ambiguous field can also be a genuine scalar for one producer.
                    // Keep its bytes when untouched and require an axis for any real write.
                    if (auto rows = decode_slot_vector(value, encoding)) {
                        n = rows->size();
                        decoded_unresolved_.emplace(key, std::move(*rows));
                    }
                } else if (encoding != NativeVectorEncoding::none && !value.is_array()) {
                    fail(key, SlotDomain::unresolved, 0, "expected an array or a serialized vector");
                } else if (!source.slicer.empty() && (!value.is_array() || value.empty())) continue;
                // An unchanged project can retain the original encoding. A
                // changed slot plan needs proven ranges before copying this field.
                domain = SlotDomain::unresolved;
            } else if (role == NativeSlotDomain::device) {
                domain = SlotDomain::device;
                if (!value.is_array() || n < count) fail(key, domain, n, "missing device values");
                if (entries != project.end())
                    fail("filament_dev_value_count", SlotDomain::directory, entries->size(), "device field has no width entry");
                layout = device_ranges(project, source, key, count, n);
            } else if (role == NativeSlotDomain::variant && (orca_variants || !widths.empty())) {
                domain = SlotDomain::variant;
                if (value.is_primitive() && !value.is_null()) continue; // Scalar preset options are shared.
                const bool uniform_short = n == count && n > 0 && allows_uniform_short_variant(key, value.front()) &&
                    std::adjacent_find(value.begin(), value.end(), std::not_equal_to<>()) == value.end();
                // Bambu's loader extends short vectors with their first element.
                // When every value agrees, the effective value of every row is known.
                // Orca 2.5.1 normalize_filament_values_to_variants also accepts
                // a distinct value per material, or a shared singleton.
                if ((orca_variants || orca_242) && n == 1) layout.slots.assign(count, {0, 1});
                else if (uniform_short || (orca_variants && n == count)) layout = ranges_from(Widths(count, 1));
                else if (!widths.empty() && n == std::accumulate(widths.begin(), widths.end(), std::size_t{0}))
                    layout = ranges_from(widths);
                else fail(key, domain, n, "material variant values do not match the owner table");
            } else {
                if (!value.is_array()) continue; // The native filament schema also contains scalar options.
                if (orca_variants && key == "filament_nozzle_map") {
                    for (const auto &entry : value) {
                        const auto index = native_index(entry);
                        if (!index || !orca_valid_route(project, key, *index))
                            fail(key, domain, n, "invalid physical nozzle route");
                    }
                }
                if (n == count) layout = ranges_from(Widths(count, 1));
                else if (n == 1 && (orca_242 || (bbl && neutral_mixed_default(key, value.front()))))
                    layout.slots.assign(count, {0, 1});
                else fail(key, domain, n, "expected one material value per slot");
            }
        }
        lengths_[key] = n;
        fields[key] = {domain, std::move(layout)};
    }
}

void validate_native_slot_output(const json &project, const SourceDialect &source,
                                 const MaterialContext &materials, std::size_t expected_slots) {
    const ProjectLayout output(project, source, materials, expected_slots);
    if (output.count != expected_slots)
        output.fail("filament_settings_id", SlotDomain::material, output.count,
                    "composed slot count differs from the selected palette");
}

const MaterialLayout &ProjectLayout::ranges(const std::string &key) const {
    const auto &field = fields.at(key);
    if (field.layout.slots.empty() || std::any_of(field.layout.slots.begin(), field.layout.slots.end(),
            [](const auto &r) { return r.size == 0; }))
        fail(key, field.domain, lengths_.at(key), "source preset or device width directory required for this projection");
    return field.layout;
}

const json &ProjectLayout::field_values(const json &project, const std::string &key) const {
    const auto rows = decoded_unresolved_.find(key);
    return rows == decoded_unresolved_.end() ? project.at(key) : rows->second;
}

MaterialRange ProjectLayout::range(const std::string &key, std::size_t slot) const {
    const auto &field = fields.at(key);
    if (slot >= field.layout.slots.size() || !field.layout.slots[slot].size)
        fail(key, field.domain, lengths_.at(key), "source preset or device width directory required for this projection");
    return field.layout.slots[slot];
}

std::string encode_device_widths(const std::string &key, const MaterialLayout &layout) {
    std::string entry = key + ":";
    for (const auto &slot : layout.slots) {
        if (entry.back() != ':') entry += ',';
        entry += std::to_string(slot.size);
    }
    return entry;
}

json ProjectLayout::remap_components(const json &value, const std::vector<Widths> &outputs_by_source) const {
    const auto invalid_ref = [&] { fail("filament_mixed_components", SlotDomain::material, count,
        "each mixed component must reference one retained source material"); };
    if (!value.is_string()) invalid_ref();
    std::string_view remaining = value.get_ref<const std::string &>();
    if (remaining.empty()) return value;
    std::string result;
    for (;;) {
        const auto end = remaining.find(',');
        const auto id = positive(remaining.substr(0, end));
        if (!id || *id > outputs_by_source.size() || outputs_by_source[*id - 1].size() != 1) invalid_ref();
        if (!result.empty()) result += ',';
        result += std::to_string(outputs_by_source[*id - 1].front() + 1);
        if (end == remaining.npos) return result;
        remaining.remove_prefix(end + 1);
    }
}

void ProjectLayout::project(json &out, const json &input, const SlotPlan &plan) const {
    const auto &slots = plan.source_slots;
    for (auto slot : slots) if (slot >= count)
        fail("filament_source_slots", SlotDomain::material, slots.size(), "source slot is out of range");
    if (plan.identity(count)) return;
    std::vector<Widths> outputs_by_source(count);
    for (std::size_t i = 0; i < slots.size(); ++i) outputs_by_source[slots[i]].push_back(i);
    for (const auto &[key, field] : fields) {
        const auto &values = input.at(key);
        // A disabled default is independent of the material order. In a merge
        // the repeated source range still provides a value for each output slot.
        if (field.domain == SlotDomain::material && values.size() == 1 && count > 1) continue;
        json result = json::array();
        if (field.domain == SlotDomain::directory) {
            for (const auto &name : directory) {
                MaterialLayout selected;
                for (auto slot : slots) selected.slots.push_back(ranges(name).slots[slot]);
                result.push_back(encode_device_widths(name, selected));
            }
        } else if (field.domain == SlotDomain::scoped) {
            result.push_back(values.front());
            for (auto slot : slots) result.push_back(values.at(slot + 1));
            if (values.size() == count + 2) result.push_back(values.back());
        } else if (field.domain == SlotDomain::matrix) {
            for (std::size_t e = 0; e < extruders; ++e) for (std::size_t i = 0; i < slots.size(); ++i) {
                for (std::size_t j = 0; j < slots.size(); ++j) {
                    if (i != j && slots[i] == slots[j]) {
                        // Cloned presets create distinct logical materials; their mutual transition is new.
                        const auto pairs = input.find("flush_volumes_vector");
                        if (pairs == input.end()) fail(key, field.domain, values.size(), "new transition needs load and unload volumes");
                        try {
                            const auto number = [](const json &v) { return v.is_string()
                                ? std::stod(v.get_ref<const std::string &>()) : v.get<double>(); };
                            result.push_back(json(number(pairs->at(2 * slots[i])) +
                                                  number(pairs->at(2 * slots[j] + 1))).dump());
                        } catch (const std::exception &) { fail(key, field.domain, values.size(), "invalid load or unload volume"); }
                    } else result.push_back(values.at((e * count + slots[i]) * count + slots[j]));
                }
            }
        } else if (key == "filament_mixed_components") {
            for (auto slot : slots) result.push_back(remap_components(values.at(slot), outputs_by_source));
        } else {
            for (std::size_t i = 0; i < slots.size(); ++i) {
                const auto selected = range(key, slots[i]);
                for (std::size_t j = 0; j < selected.size; ++j)
                    result.push_back(field.domain == SlotDomain::owner ? json(std::to_string(i + 1)) : values.at(selected.begin + j));
            }
        }
        out[key] = std::move(result);
    }
}

void mark_slot_difference(json &project, std::size_t slot, const std::string &key) {
    auto &entries = project["different_settings_to_system"];
    if (entries.empty()) entries = json::array_t(project.at("filament_settings_id").size() + 2, "");
    auto &entry = entries.at(slot + 1);
    auto tokens = difference_tokens(entry.get<std::string>());
    if (tokens.insert(key).second) entry = render_difference_tokens(tokens);
}

}  // namespace fatcat::detail
