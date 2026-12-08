#include "fatcat/native_project_source.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "filament_projection.h"
#include "filesystem_path.h"
#include "json_object.h"
#include "native_material_selection.h"
#include "native_preset_compatibility.h"
#include "prusa_project.h"
#include "supported_targets.h"
#include "material_context.h"
#include "project_layout.h"
#include "fatcat/project_settings.h"
#include "fatcat/metadata_components.h"
#include "fatcat/source_project_settings.h"
#include "fatcat/template_assembly.h"

namespace fatcat {
namespace {

using json = nlohmann::json;

[[noreturn]] void invalid(const std::string &message) {
    throw ProjectSettingsError(message);
}

std::string required_string(const json &object, const char *key,
                            const std::string &context) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_string() || found->get<std::string>().empty()) {
        invalid(context + " requires non-empty '" + key + "'");
    }
    return found->get<std::string>();
}

std::string read_text(const std::filesystem::path &path) {
    std::ifstream stream(detail::io_path(path), std::ios::binary);
    if (!stream) invalid("native project source file is missing or unreadable: " + path.u8string());
    std::ostringstream contents;
    contents << stream.rdbuf();
    return contents.str();
}

std::filesystem::path safe_path(const std::filesystem::path &root,
                                const std::string &relative) {
    const auto rel = std::filesystem::u8path(relative);
    if (relative.empty() || rel.is_absolute() || rel.has_root_name() ||
        rel.has_root_directory()) {
        invalid("native source path must be relative: " + relative);
    }
    for (const auto &part : rel) {
        if (part == "." || part == "..") {
            invalid("native source path contains traversal: " + relative);
        }
    }
    const auto canonical_root = detail::canonical_io_path(root);
    const auto candidate = detail::canonical_io_path(root / rel);
    const auto beneath = candidate.lexically_relative(canonical_root);
    if (beneath.empty() || beneath.is_absolute() ||
        *beneath.begin() == std::filesystem::path("..")) {
        invalid("native source path escapes its data root: " + relative);
    }
    std::error_code access_error;
    if (!std::filesystem::is_regular_file(candidate, access_error)) {
        if (access_error && access_error != std::errc::no_such_file_or_directory) {
            invalid("native source profile access failed: " + relative +
                    " (" + access_error.category().name() + ":" +
                    std::to_string(access_error.value()) + ": " + access_error.message() + ")");
        }
        invalid("native source profile is missing: " + relative);
    }
    return candidate;
}

json read_json(const std::filesystem::path &path, const std::string &context) {
    try {
        auto value = json::parse(read_text(path));
        if (!value.is_object()) invalid(context + " must be a JSON object");
        return value;
    } catch (const ProjectSettingsError &) {
        throw;
    } catch (const json::exception &error) {
        invalid("invalid " + context + " JSON: " + error.what());
    }
}

json read_index(const std::filesystem::path &data_root) {
    const auto index = read_json(data_root / "source-index.json", "native source index");
    if (!index.contains("schema_version") || index.at("schema_version") != 1 ||
        !index.contains("sources") || !index.at("sources").is_array() ||
        !index.contains("references") || !index.at("references").is_object()) {
        invalid("native source index has an unsupported schema");
    }
    return index;
}

const json &required_array(const json &object, const char *key,
                           const std::string &context) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_array()) {
        invalid(context + " requires an array '" + key + "'");
    }
    return *found;
}

std::string linked_profile_path(const json &index, const std::string &profile_path,
                                const std::string &kind,
                                const std::string &profile_name) {
    const auto references = index.find("references");
    if (references == index.end() || !references->is_object() ||
        !references->contains(profile_path) || !references->at(profile_path).is_object()) {
        invalid("native profile source has no recorded inheritance/include map: " + profile_path);
    }
    const std::string reference_key = kind + ":" + profile_name;
    const auto &edges = references->at(profile_path);
    if (!edges.contains(reference_key) || !edges.at(reference_key).is_string()) {
        invalid("native profile source has no exact recorded " + kind +
                " edge for '" + profile_name + "' in " + profile_path);
    }
    return edges.at(reference_key).get<std::string>();
}

class NativeProfileCatalog {
public:
    explicit NativeProfileCatalog(const std::filesystem::path &data_root)
        : data_root_(data_root), index_(read_index(data_root)) {}

    const json &index() const { return index_; }

    const json &field_inventory(const json &source) {
        const auto identity = source.at("slicer_id").get<std::string>() + ":" +
                              source.at("application_version").get<std::string>();
        const auto found = inventories_.find(identity);
        if (found != inventories_.end()) return found->second;
        const auto root = data_root_.parent_path();
        const auto targets = read_json(safe_path(root, "translations/supported-targets.json"),
                                       "supported targets");
        for (const auto &target : targets.at("targets")) {
            if (target.at("slicer_id") != source.at("slicer_id") ||
                target.at("application_version") != source.at("application_version")) continue;
            auto inventory = read_json(safe_path(root, "translations/native-fields/" +
                required_string(target, "filename", "target")), "native field inventory");
            if (inventory.at("slicer_id") != source.at("slicer_id") ||
                inventory.at("application_version") != source.at("application_version")) {
                invalid("native field inventory identity differs from selected source");
            }
            return inventories_.emplace(identity, std::move(inventory)).first->second;
        }
        invalid("native field inventory is unavailable for selected source");
    }

    const json &read(const std::string &profile_path) {
        const auto found = profiles_.find(profile_path);
        if (found != profiles_.end()) return found->second;
        return profiles_.emplace(profile_path, read_json(
            safe_path(data_root_, profile_path), "native profile")).first->second;
    }

    json resolve(const std::string &profile_path) {
        std::vector<std::string> ancestry;
        return resolve(profile_path, ancestry);
    }

private:
    // Raw files live only for this public call. Resolve each chain normally so
    // cycle/depth checks and include precedence remain independent of reuse.
    std::filesystem::path data_root_;
    json index_;
    std::map<std::string, json> profiles_;
    std::map<std::string, json> inventories_;

    json resolve(const std::string &profile_path,
                 std::vector<std::string> &ancestry) {
        if (std::find(ancestry.begin(), ancestry.end(), profile_path) != ancestry.end() ||
            ancestry.size() >= 48) {
            invalid("cyclic or excessively deep native profile chain at " + profile_path);
        }
        ancestry.push_back(profile_path);
        const json &source = read(profile_path);
        json result = json::object();

        const auto inherits = source.find("inherits");
        if (inherits != source.end() && !inherits->is_null() &&
            !(inherits->is_string() && inherits->get<std::string>().empty())) {
            if (!inherits->is_string()) {
                invalid("native profile inherits field must be text: " + profile_path);
            }
            const auto name = inherits->get<std::string>();
            result.update(resolve(
                linked_profile_path(index_, profile_path, "inherits", name), ancestry));
        }

        const auto includes = source.find("include");
        if (includes != source.end() && !includes->is_null()) {
            std::vector<std::string> names;
            if (includes->is_string()) {
                names.push_back(includes->get<std::string>());
            } else if (includes->is_array()) {
                for (const auto &include : *includes) {
                    if (!include.is_string() || include.get<std::string>().empty()) {
                        invalid("native profile include must contain preset names: " + profile_path);
                    }
                    names.push_back(include.get<std::string>());
                }
            } else {
                invalid("native profile include must be text or an array: " + profile_path);
            }
            for (const auto &name : names) {
                result.update(resolve(
                    linked_profile_path(index_, profile_path, "include", name), ancestry));
            }
        }

        result.update(source);
        ancestry.pop_back();
        return result;
    }
};

json process_choices(const json &source, NativeProfileCatalog &catalog);
std::string default_process_name(const json &source, const json &choices);

json public_source_record(const json &source, NativeProfileCatalog &catalog) {
    const auto machine_path = required_string(
        source, "machine_profile_path", "native source");
    const auto machine = catalog.resolve(machine_path);
    json hardware = json::object();
    for (const auto *key : {"printer_model", "nozzle_diameter"}) {
        if (machine.contains(key)) hardware[key] = machine.at(key);
    }
    return json{
        {"machine_uid", required_string(source, "machine_uid", "native source")},
        {"nozzle_uid", required_string(source, "nozzle_uid", "native source")},
        {"source_machine_profile_name", required_string(
            source, "source_machine_profile_name", "native source")},
        {"availability", source.value("availability", json::object())},
        {"default_print_profile_name", default_process_name(source, process_choices(source, catalog))},
        {"hardware_settings", std::move(hardware)},
        {"compatibility_project", source.value("compatibility_project", json())},
    };
}

bool structural_profile_key(const std::string &key) {
    static const std::set<std::string> keys = {
        "type", "instantiation", "inherits", "include", "setting_id", "name",
        "from", "compatible_printers", "compatible_prints",
        "compatible_printers_condition", "compatible_prints_condition",
        "default_print_profile",
        "default_filament_profile", "printer_settings_id", "print_settings_id",
        "filament_settings_id", "filament_id", "filament_notes", "description", "version",
        "filament_self_index", "is_custom_defined",
    };
    return keys.find(key) != keys.end();
}

bool ignored_native_profile_key(const std::string &key, const json &snapshot) {
    const auto ignored = snapshot.find("ignored_native_profile_keys");
    if (ignored == snapshot.end()) return false;
    if (!ignored->is_array()) {
        invalid("filament snapshot ignored_native_profile_keys must be an array");
    }
    for (const auto &value : *ignored) {
        if (value.is_string() && value.get<std::string>() == key) return true;
    }
    return false;
}

const json *native_schema_default(const json &snapshot, const std::string &key) {
    const auto source = snapshot.find("native_schema_defaults");
    if (source == snapshot.end()) return nullptr;
    if (!source->is_object()) {
        invalid("filament snapshot native_schema_defaults must be an object");
    }
    const auto values = source->find("values");
    if (values == source->end()) return nullptr;
    if (!values->is_object()) {
        invalid("filament snapshot native_schema_defaults.values must be an object");
    }
    const auto value = values->find(key);
    return value == values->end() ? nullptr : &*value;
}

json material_default_group(const json &value, const std::string &key) {
    if (value.is_array()) {
        if (value.empty()) invalid("native schema default for '" + key + "' must not be empty");
        return value;
    }
    return json::array({value});
}

void merge_profile_settings(json &project, const json &profile,
                             bool keep_profile_version = false) {
    for (const auto &[key, value] : profile.items()) {
        if (structural_profile_key(key) && !(keep_profile_version && key == "version")) {
            continue;
        }
        project[key] = value;
    }
}

// A shared slice option must agree across presets. An opaque vendor annotation
// can be kept verbatim only when all presets supply the same effective value.
void copy_shared_setting(json &project, const std::string &key, const std::vector<json> &profiles,
                         const std::vector<std::string> &names, const json *fallback, bool recognized) {
    const auto effective = [&](const json &profile) -> const json * {
        const auto found = profile.find(key);
        return found == profile.end() ? fallback : &*found;
    };
    const json *first = effective(profiles.front());
    for (std::size_t slot = 1; slot < profiles.size(); ++slot) {
        const json *other = effective(profiles[slot]);
        if (first == other || (first && other && *first == *other)) continue;
        if (recognized) {
            invalid("native material profiles disagree on non-material setting '" + key +
                    "' between '" + names.front() + "' and '" + names[slot] +
                    "'; select profiles with a shared value");
        }
        return;
    }
    if (first) project[key] = *first;
}

json compose_material_settings(const std::vector<json> &profiles,
                               const std::vector<std::string> &profile_names, const json &snapshot,
                               const detail::MaterialContext &material_context, const json &inventory) {
    if (profiles.empty() || profiles.size() != profile_names.size()) {
        invalid("native source must select one exact filament profile for every source material");
    }

    const auto &target_material_fields = material_context.rules();
    const auto &dialect = material_context.target().application;
    const auto &registered = inventory.at("fields");
    const bool exact_source = inventory.at("source").value("exact_application_definitions", false);

    const auto variant_rule = target_material_fields.find("filament_extruder_variant");
    const auto self_index_rule = target_material_fields.find("filament_self_index");
    // The native variant list maps each material preset's parameter rows to
    // the slicer's variant axis; it is independent of physical nozzle count.
    const bool has_native_variant_identity =
        variant_rule != target_material_fields.end() &&
        variant_rule->second.material_source_override &&
        self_index_rule != target_material_fields.end() &&
        self_index_rule->second.selection == "slot_index";
    std::vector<std::size_t> variant_widths;
    if (has_native_variant_identity) {
        variant_widths.reserve(profiles.size());
        for (std::size_t slot = 0; slot < profiles.size(); ++slot) {
            const auto found = profiles[slot].find("filament_extruder_variant");
            const json *resolved_variants = found == profiles[slot].end()
                ? native_schema_default(snapshot, "filament_extruder_variant")
                : &*found;
            if (resolved_variants == nullptr || !resolved_variants->is_array() ||
                resolved_variants->empty()) {
                invalid("native material profile '" + profile_names[slot] +
                        "' has no resolved filament_extruder_variant list");
            }
            for (const auto &variant : *resolved_variants) {
                if (!variant.is_string() || variant.get<std::string>().empty()) {
                    invalid("native material profile '" + profile_names[slot] +
                            "' has an invalid filament_extruder_variant entry");
                }
            }
            variant_widths.push_back(resolved_variants->size());
        }
    }

    std::set<std::string> keys;
    for (const auto &profile : profiles) {
        for (const auto &[key, ignored] : profile.items()) {
            if (!structural_profile_key(key) && !ignored_native_profile_key(key, snapshot)) {
                keys.insert(key);
            }
        }
    }
    if (const auto defaults = snapshot.find("native_schema_defaults");
        defaults != snapshot.end() && defaults->contains("values")) {
        for (const auto &[key, value] : defaults->at("values").items()) {
            if (!structural_profile_key(key) && !ignored_native_profile_key(key, snapshot)) {
                keys.insert(key);
            }
        }
    }

    json combined = json::object();
    for (const auto &key : keys) {
        const auto target_field = target_material_fields.find(key);
        const auto role = material_context.source_domain(dialect, key);
        const bool flush_pair = key == "flush_volumes_vector";
        const auto entry = registered.find(key);
        const bool registered_option = entry != registered.end() &&
            (entry->contains("native_export_shape") || (exact_source && entry->contains("definitions")));
        const auto *fallback = native_schema_default(snapshot, key);
        if (!flush_pair && !detail::is_material_domain(role)) {
            // Slot invariance alone does not register a print setting. Orca
            // also declares fixed G-code placeholders such as filament_extruder_id.
            copy_shared_setting(combined, key, profiles, profile_names, fallback,
                                registered_option || target_field != target_material_fields.end());
            continue;
        }
        // Presets sometimes carry optional vendor metadata with a known slot
        // shape but no registered setting or schema default. Copy a complete
        // column; a missing annotation cannot invalidate the selected materials.
        const bool preset_only = role == detail::NativeSlotDomain::material && !registered_option &&
                                 target_field == target_material_fields.end();
        std::vector<json> groups;
        for (std::size_t slot = 0; slot < profiles.size(); ++slot) {
            const auto &profile = profiles[slot];
            const auto found = profile.find(key);
            if (found == profile.end() || (found->is_array() && found->empty())) {
                if (!fallback) {
                    if (preset_only) break;
                    const auto reason = found == profile.end() ? "' omits slice setting '" : "' has an empty slice setting '";
                    invalid("native material profile '" + profile_names[slot] + reason + key +
                            "' and the exact target has no recorded native schema default");
                }
                groups.push_back(material_default_group(*fallback, key));
            } else {
                groups.push_back(found->is_array() ? *found : json::array({*found}));
            }
        }
        if (groups.size() != profiles.size()) continue;

        const bool on_variant_axis = role == detail::NativeSlotDomain::variant && !variant_widths.empty();
        // The native loader also accepts one common scalar per slot. Mixed
        // singleton/full groups need explicit rows to retain their owners.
        const bool common_singleton = on_variant_axis && groups.front().size() == 1 &&
            detail::allows_uniform_short_variant(key, groups.front().front()) &&
            std::all_of(groups.begin() + 1, groups.end(), [&](const json &v) { return v == groups.front(); });
        const bool declared_group = target_field != target_material_fields.end() &&
            target_field->second.material_source_override && target_field->second.selection == "default_or_group";
        json joined = json::array();
        for (std::size_t slot = 0; slot < groups.size(); ++slot) {
            const std::size_t group_width = groups[slot].size();
            if (flush_pair && group_width != 2) {
                invalid("native material field '" + key + "' requires a load/unload pair in '" + profile_names[slot] + "'");
            }
            if (on_variant_axis) {
                const auto width = variant_widths[slot];
                if (group_width == 1 && !common_singleton) {
                    for (std::size_t row = 0; row < width; ++row) joined.push_back(groups[slot].front());
                    continue;
                }
                if (group_width != 1 && group_width != width) {
                    invalid("native material field '" + key + "' in '" + profile_names[slot] +
                            "' does not match its filament_extruder_variant rows");
                }
            }
            const bool matches_declared_width = target_field != target_material_fields.end() &&
                group_width == target_field->second.group_size;
            if (group_width > 1 && !flush_pair && !declared_group && !on_variant_axis &&
                role != detail::NativeSlotDomain::device &&
                !matches_declared_width) {
                // A cross-slicer preset may repeat an ordinary per-slot option
                // for each of its variants. Only equal rows have a single value.
                if (role == detail::NativeSlotDomain::material && !variant_widths.empty() &&
                    group_width == variant_widths[slot] && std::adjacent_find(groups[slot].begin(),
                        groups[slot].end(), std::not_equal_to<>()) == groups[slot].end()) {
                    joined.push_back(groups[slot].front());
                    continue;
                }
                invalid("native material field '" + key + "' in '" + profile_names[slot] +
                        "' has unsupported group width " + std::to_string(group_width) +
                        " for its native role");
            }
            for (const auto &item : groups[slot]) joined.push_back(item);
        }
        combined[key] = std::move(joined);
    }

    // Preset identity is structural in the profile but a per-material vector
    // in the project. Native startup G-code may index it directly. Resolve it
    // from each inherited preset, independently of its parameter variants.
    if (target_material_fields.find("filament_ids") != target_material_fields.end()) {
        json ids = json::array();
        for (std::size_t slot = 0; slot < profiles.size(); ++slot) {
            const auto found = profiles[slot].find("filament_id");
            if (found != profiles[slot].end() && !found->is_string()) {
                invalid("native material profile '" + profile_names[slot] +
                        "' has a non-text filament_id");
            }
            ids.push_back(found == profiles[slot].end() ? json("") : *found);
        }
        combined["filament_ids"] = std::move(ids);
    }

    if (!variant_widths.empty()) {
        json owners = json::array();
        for (std::size_t i = 0; i < variant_widths.size(); ++i) {
            for (std::size_t row = 0; row < variant_widths[i]; ++row)
                owners.push_back(std::to_string(i + 1));
        }
        combined["filament_self_index"] = std::move(owners);
    }

    json types = combined.value("filament_type", json());
    if (!types.is_array() || types.size() != profiles.size()) {
        invalid("selected native filament profiles must each provide one material type per slot");
    }
    return combined;
}

std::vector<const json *> matching_source_rows(const json &index,
                                               const std::string &slicer_id,
                                               const std::string &application_version,
                                               const std::string &machine_uid,
                                               const std::string &nozzle_uid) {
    std::vector<const json *> matches;
    for (const auto &source : index.at("sources")) {
        if (source.is_object() &&
            source.value("slicer_id", std::string()) == slicer_id &&
            source.value("application_version", application_version) == application_version &&
            source.value("machine_uid", std::string()) == machine_uid &&
            source.value("nozzle_uid", std::string()) == nozzle_uid) {
            matches.push_back(&source);
        }
    }
    return matches;
}

const json &profile_options(const json &source, const char *key,
                            const std::string &context) {
    return required_array(source, key, context);
}

const json &find_profile_option(const json &options, const std::string &name,
                                const std::string &context) {
    const json *match = nullptr;
    for (const auto &option : options) {
        if (!option.is_object() || option.value("name", std::string()) != name) continue;
        if (match != nullptr) invalid(context + " has duplicate native profile name '" + name + "'");
        match = &option;
    }
    if (match == nullptr) invalid(context + " has no exact native profile named '" + name + "'");
    if (!match->contains("path") || !match->at("path").is_string()) {
        const std::string reason = match->value("unavailable_reason", "source preset is unavailable");
        invalid(context + " native profile '" + name + "' is unavailable: " + reason);
    }
    return *match;
}

using detail::preset_compatible_with_printer;
using detail::material_supports_plate;
using detail::native_profile_material_type;
using detail::native_type_matches_request;

json offered_build_plates(const json &canonical, const json &binding, const json &target);
json material_choices(const json &source, const json &target, const json &plates,
                      const json &selected_plate, NativeProfileCatalog &catalog,
                      const std::string &machine_name);

json retained_material_choices(const json &project, const json &target,
                               const json &plates) {
    const auto &names = required_array(project, "filament_settings_id", "retained source");
    const auto &types = required_array(project, "filament_type", "retained source");
    if (names.size() != types.size()) invalid("retained material identities and types differ");
    json choices = json::array();
    std::set<std::string> seen;
    for (std::size_t slot = 0; slot < names.size(); ++slot) {
        const auto name = names.at(slot).get<std::string>();
        if (!seen.insert(name).second) continue;
        json profile = {{"filament_type", json::array({types.at(slot)})}};
        for (const auto &plate : target.at("build_plate_bindings")) {
            const auto key = plate.at("sidecar_value").get<std::string>() + "_temp";
            const auto values = project.find(key);
            if (values != project.end() && values->is_array() && values->size() == names.size()) {
                profile[key] = json::array({values->at(slot)});
            }
        }
        json supported = json::array();
        for (const auto &plate : target.at("build_plate_bindings")) {
            if (std::any_of(plates.begin(), plates.end(), [&](const json &choice) {
                    return choice.at("build_plate_uid") == plate.at("build_plate_uid");
                }) && material_supports_plate(profile, plate)) {
                supported.push_back(plate.at("build_plate_uid"));
            }
        }
        choices.push_back({{"name", name}, {"material_type", native_profile_material_type(profile, name)},
            {"vendor", ""}, {"available", true}, {"machine_compatible", true},
            {"supported_build_plate_uids", std::move(supported)}});
    }
    return choices;
}


std::string source_process_name(const json &request, const json &source,
                                NativeProfileCatalog &catalog) {
    const auto choices = process_choices(source, catalog);
    const auto requested = request.find("native_print_profile_name");
    if (requested != request.end()) {
        if (!requested->is_string() || requested->get<std::string>().empty()) {
            invalid("native_print_profile_name must be non-empty text");
        }
        if (source.at("availability").value("process", std::string()) != "available" &&
            source.contains("compatibility_project")) {
            // Retained projects have their own exact provenance check below;
            // their recorded process is not an indexed native preset file.
            return requested->get<std::string>();
        }
        for (const auto &choice : choices) {
            if (choice.at("name") != *requested) continue;
            if (!choice.at("available").get<bool>()) {
                invalid("native process '" + requested->get<std::string>() + "': " +
                        choice.at("unavailable_reason").get<std::string>());
            }
            return requested->get<std::string>();
        }
        invalid("native process source has no exact native profile named '" +
                requested->get<std::string>() + "'");
    }
    const auto default_name = default_process_name(source, choices);
    if (default_name.empty()) {
        if (source.contains("compatibility_project")) {
            return required_string(source.at("compatibility_project"),
                                   "source_profile_name", "compatibility source");
        }
        invalid("built-in source has no unique native default process; select exact "
                "native_print_profile_name from print_profile_options");
    }
    return default_name;
}

const json &require_target_machine_binding(const json &canonical, const json &target,
                                    const std::string &slicer_id,
                                    const std::string &application_version,
                                    const std::string &machine_uid,
                                    const std::string &nozzle_uid,
                                    const std::string &source_machine_profile_name) {
    const std::string selection = slicer_id + " " + application_version + " " +
        machine_uid + " " + nozzle_uid;
    bool has_canonical_machine_nozzle = false;
    const auto machines = canonical.find("machines");
    if (machines != canonical.end() && machines->is_array()) {
        for (const auto &machine : *machines) {
            if (!machine.is_object() ||
                machine.value("machine_uid", std::string()) != machine_uid) {
                continue;
            }
            const auto nozzles = machine.find("supported_nozzle_uids");
            has_canonical_machine_nozzle = nozzles != machine.end() && nozzles->is_array() &&
                std::find(nozzles->begin(), nozzles->end(), nozzle_uid) != nozzles->end();
            break;
        }
    }
    if (!has_canonical_machine_nozzle) {
        invalid("no FatCat canonical machine/nozzle identity for " + selection);
    }

    const auto bindings = target.find("machine_bindings");
    if (bindings != target.end() && bindings->is_array()) {
        for (const auto &binding : *bindings) {
            if (binding.is_object() &&
                binding.value("machine_uid", std::string()) == machine_uid &&
                binding.value("nozzle_uid", std::string()) == nozzle_uid &&
                binding.value("source_profile_name", std::string()) ==
                    source_machine_profile_name) {
                return binding;
            }
        }
    }
    invalid("no FatCat target machine binding for " + selection +
            " (native profile '" + source_machine_profile_name + "')");
}

void resolve_source_group_sizes(detail::MaterialContext &materials, const json &project, const json &request,
                                const std::filesystem::path &data_root) {
    std::set<std::string> names;
    const auto collect = [&names](const json &source) {
        const auto ids = source.find("filament_settings_id");
        if (ids == source.end() || !ids->is_array()) return;
        for (const auto &id : *ids) if (id.is_string()) names.insert(id.get<std::string>());
    };
    collect(project);
    if (request.contains("merge_sources")) {
        for (const auto &source : request.at("merge_sources")) {
            if (source.contains("project_settings")) collect(source.at("project_settings"));
        }
    }
    if (names.empty()) return;
    NativeProfileCatalog catalog(data_root / "native_project_sources");
    for (const auto &source : catalog.index().at("sources")) {
        if (source.at("slicer_id") != request.at("slicer_id") ||
            source.at("application_version") != request.at("application_version")) continue;
        for (const auto &option : source.at("filament_profile_options")) {
            const auto name = option.at("name").get<std::string>();
            if (names.erase(name) == 0) continue;
            materials.record_profile(catalog.resolve(option.at("path").get<std::string>()), name);
        }
        if (names.empty()) break;
    }
}

void reject_tool_overflow(json &selection, const json &plate, std::size_t slots,
                          std::size_t limit, bool includes_ams = false) {
    selection["ready"] = false;
    selection["issues"].push_back(detail::tool_capacity_issue(plate, slots, limit, includes_ams));
}

json compose_builtin_project(const json &input_request, const json &canonical,
                             const json &target, const std::filesystem::path &data_root,
                             bool material_selection_only = false) {
    auto field_context = detail::MaterialContext::for_target(target);
    if (input_request.value("project_source", std::string()) != "fatcat_native") {
        invalid("a missing project_json requires project_source='fatcat_native'");
    }
    const std::string slicer_id = required_string(input_request, "slicer_id", "request");
    const std::string application_version =
        required_string(input_request, "application_version", "request");
    const std::string machine_uid = required_string(input_request, "machine_uid", "request");
    const std::string nozzle_uid = required_string(input_request, "nozzle_uid", "request");
    const auto &contract = target.at("target_contract");
    if (contract.value("slicer_id", std::string()) != slicer_id ||
        contract.value("application_version", std::string()) != application_version) {
        invalid("request slicer/version does not match the pinned target data");
    }

    NativeProfileCatalog catalog(data_root);
    const json &index = catalog.index();
    const auto matches = matching_source_rows(index, slicer_id, application_version,
                                              machine_uid, nozzle_uid);
    if (matches.size() != 1) {
        invalid("no unique built-in native source for " + slicer_id + " " +
                application_version + " " + machine_uid + " " + nozzle_uid);
    }
    const json &source = *matches.front();
    const std::string source_machine_profile_name = required_string(
        source, "source_machine_profile_name", "built-in native source");
    const auto &binding = require_target_machine_binding(canonical, target, slicer_id, application_version,
                                   machine_uid, nozzle_uid,
                                   source_machine_profile_name);
    const auto &availability = source.at("availability");
    if (availability.value("machine", std::string()) != "available") {
        invalid("built-in native machine source is unavailable for " +
                source.value("source_machine_profile_name", machine_uid) + ": " +
                availability.value("reason", std::string("exact native machine source missing")));
    }
    const auto &materials = required_array(input_request, "source_materials", "built-in request");
    if (materials.empty()) invalid("source_materials must contain at least one selected material");
    const bool per_material_selection = std::any_of(materials.begin(), materials.end(),
        [](const json &material) { return material.contains("native_filament_profile_name"); });
    const std::string process_name = source_process_name(input_request, source, catalog);
    const bool compatibility = availability.value("process", std::string()) != "available" &&
                               source.contains("compatibility_project");
    bool retained_materials = compatibility &&
        availability.value("material", std::string()) != "available" &&
        !per_material_selection &&
        !input_request.contains("native_filament_profile_names") &&
        !input_request.contains("material_uid") && !input_request.contains("material_uids");
    json process;
    json provenance;
    if (compatibility) {
        const auto &record = source.at("compatibility_project");
        if (process_name != required_string(record, "source_profile_name", "compatibility source")) {
            invalid("requested process does not match the recorded compatibility source");
        }
        const auto &payload = catalog.read(required_string(record, "path", "compatibility source"));
        provenance = payload.at("source");
        for (const auto *key : {"source_slicer_id", "source_application_version", "source_profile_name"}) {
            if (provenance.at(key) != record.at(key)) invalid("compatibility provenance differs from source index");
        }
        if (provenance.at("machine_uid") != machine_uid || provenance.at("nozzle_uid") != nozzle_uid) {
            invalid("compatibility source hardware identity differs from selected native source");
        }
        process = payload.at("project_settings");
        // Preserve the recorded project's slots through the shared composer.
        // Exact native material profiles replace them only when available.
        process = detail::compose_source_project(process,
            {{"source_materials", materials}, {"filament_slot_mode", "compact"},
             {"preserve_source_material_settings", true}}, target);
    } else {
        const auto &options = profile_options(source, "print_profile_options", "native source");
        const auto &option = find_profile_option(options, process_name, "native process source");
        process = catalog.resolve(required_string(option, "path", "native process source"));
    }

    const auto machine_path = required_string(source, "machine_profile_path", "native source");
    const json machine = catalog.resolve(machine_path);
    json plate_project = json::object();
    if (compatibility) merge_profile_settings(plate_project, process);
    merge_profile_settings(plate_project, machine, true);
    if (!compatibility) merge_profile_settings(plate_project, process);
    const auto plates = offered_build_plates(canonical, binding, target);
    if (!input_request.contains("build_plate_uid") && !plate_project.contains("curr_bed_type") &&
        plates.size() == 1) {
        plate_project["curr_bed_type"] = plates.front().at("name");
    }
    const auto defaults = target.find("native_project_defaults");
    if (!plate_project.contains("curr_bed_type") && defaults != target.end() &&
            defaults->contains("curr_bed_type")) {
        plate_project["curr_bed_type"] = defaults->at("curr_bed_type");
    }
    if (!plate_project.contains("curr_bed_type") && machine.contains("default_bed_type")) {
        const auto &name = machine.at("default_bed_type");
        if (std::any_of(plates.begin(), plates.end(), [&](const json &p) { return p.at("name") == name; }))
            plate_project["curr_bed_type"] = name;
    }
    const json plate = detail::resolve_source_plate(plate_project, input_request, target);
    plate_project["curr_bed_type"] = plate.at("project_value");

    std::vector<std::string> material_names;
    std::vector<json> material_profiles;
    material_names.reserve(materials.size());
    material_profiles.reserve(materials.size());
    auto choices = material_choices(source, target, plates, plate, catalog,
                                    source_machine_profile_name);
    auto selection = detail::resolve_native_material_selection(
        input_request, source, target, materials, plate, choices, plates);
    if (retained_materials || (compatibility && !selection.at("ready").get<bool>())) {
        const auto &identities = required_array(process, "filament_settings_id", "retained material source");
        const auto &types = required_array(process, "filament_type", "retained material source");
        if (identities.size() != materials.size() || types.size() != materials.size()) {
            invalid("retained material source slots differ from the selected palette");
        }
        auto retained_source = source;
        retained_source["default_filament_profile_names"] = identities;
        auto retained_selection = detail::resolve_native_material_selection(
            input_request, retained_source, target, materials, plate,
            retained_material_choices(process, target, plates), plates);
        // An unsuccessful fallback must not hide native alternatives or the
        // compatible plates that can resolve the original selection.
        if (retained_materials || retained_selection.at("ready").get<bool>()) {
            retained_materials = true;
            selection = std::move(retained_selection);
        }
    }
    const auto tool_capacity = detail::hotend_tool_capacity(machine);
    if (const auto limit = detail::material_slot_tool_limit(machine);
        limit && materials.size() > *limit) {
        reject_tool_overflow(selection, plate, materials.size(), *limit,
                             tool_capacity && *limit > *tool_capacity);
    }
    json material_settings = json::object();
    if (selection.at("ready").get<bool>() && retained_materials) {
        const auto &identities = process.at("filament_settings_id");
        for (const auto &name : identities) material_names.push_back(name.get<std::string>());
    } else if (selection.at("ready").get<bool>()) {
        for (const auto &selected : selection.at("materials")) {
            const auto name = selected.at("selected_profile_name").get<std::string>();
            const auto &option = find_profile_option(
                profile_options(source, "filament_profile_options", "native source"),
                name, "native material source");
            material_names.push_back(name);
            material_profiles.push_back(catalog.resolve(
                required_string(option, "path", "native material source")));
        }
        for (std::size_t slot = 0; slot < material_profiles.size(); ++slot) {
            field_context.compose_profile_segments(material_profiles[slot]);
            field_context.record_profile(material_profiles[slot], material_names[slot]);
        }
        // A compatible preset in each slot is insufficient: their shared
        // settings must also compose. Prepare once for preflight and export.
        try {
            material_settings = compose_material_settings(material_profiles, material_names,
                target.at("package_dialect").at("filament_snapshot"), field_context, catalog.field_inventory(source));
        } catch (const ProjectSettingsError &error) {
            selection["ready"] = false;
            selection["issues"].push_back({
                {"code", "native_material_settings_incompatible"},
                {"material_index", nullptr}, {"material_name", ""}, {"material_type", ""},
                {"build_plate_uid", plate.at("build_plate_uid")},
                {"message", std::string("Selected native filament profiles cannot be combined: ") +
                    error.what() + ". Select profiles with compatible shared settings or "
                    "provide an exported native project configuration for these materials."},
            });
        }
    }
    if (material_selection_only) return selection;
    if (!selection.at("ready").get<bool>()) {
        throw ProjectSettingsError(selection.at("issues").front().at("message").get<std::string>(),
                                   selection.dump());
    }

    json project = std::move(plate_project);
    project.update(material_settings);
    if (tool_capacity && !project.contains("extruder_nozzle_count")) {
        // Offline machine presets without inventory start with every slot populated.
        // The preset declares one common volume type or a default per physical slot.
        const auto &types = machine.at("default_nozzle_volume_type");
        if (!types.is_array() || (types.size() != 1 && types.size() != *tool_capacity))
            invalid("native nozzle volume defaults do not match tool capacity");
        project["extruder_nozzle_count"] = json::array({std::to_string(*tool_capacity)});
        project["extruder_nozzle_volume_type"] = types.size() == 1 ?
            json(json::array_t(*tool_capacity, types.front())) : types;
        project["extruder_nozzle_diameter"] = json::array_t(*tool_capacity, machine.at("nozzle_diameter").front());
        std::map<std::string, std::size_t> installed;
        for (const auto &type : project.at("extruder_nozzle_volume_type"))
            ++installed[type.get<std::string>()];
        std::string stats;
        for (const auto &[type, count] : installed) {
            if (!stats.empty()) stats += '|';
            stats += type + "#" + std::to_string(count);
        }
        project["extruder_nozzle_stats"] = json::array({stats});
    }
    if (tool_capacity && materials.size() > *tool_capacity && !project.contains("extruder_ams_count")) {
        // Offline automatic mapping needs the AMS inventory to share its nozzle.
        const auto overflow = materials.size() - *tool_capacity;
        const auto units = 1 + (overflow - 1) / detail::slots_per_ams;
        project["extruder_ams_count"] = json::array({"1#0|4#" + std::to_string(units)});
    }

    for (const auto *key : {"printer_model", "nozzle_diameter"}) {
        if (!machine.contains(key) || !project.contains(key) ||
            machine.at(key) != project.at(key)) {
            invalid(std::string("selected process/material source conflicts with native hardware at '") + key + "'");
        }
    }
    project["name"] = "project_settings";
    project["from"] = "project";
    if (compatibility && process.contains("version")) project["version"] = process.at("version");
    else if (contract.contains("saved_project_format_version")) project["version"] = contract.at("saved_project_format_version");
    project["printer_settings_id"] = source.at("source_machine_profile_name");
    project["print_settings_id"] = process_name;
    project["filament_settings_id"] = material_names;
    project["default_print_profile"] = process_name;
    project["default_filament_profile"] = material_names;
    if (!compatibility && defaults != target.end())
        detail::complete_native_flush_defaults(project, *defaults, materials.size());
    project["print_compatible_printers"] = json::array({source.at("source_machine_profile_name")});
    for (const auto *key : {"type", "instantiation", "inherits", "include", "setting_id",
                            "compatible_printers", "compatible_prints"}) {
        project.erase(key);
    }

    project = json::parse(assemble_project_template(project.dump(), std::nullopt, "{}"));
    json request = input_request;
    if (slicer_id == "OrcaSlicer") {
        auto process_settings = request.value("process_settings", json::object());
        if (!process_settings.is_object()) {
            invalid("request.process_settings must be an object");
        }
        if (!request.contains("precise_outer_wall") &&
            !process_settings.contains("precise_outer_wall")) {
            process_settings["precise_outer_wall"] = "0";
        }
        request["process_settings"] = std::move(process_settings);
    }
    request.erase("project_source");
    request.erase("native_print_profile_name");
    request.erase("native_filament_profile_names");
    request.erase("material_uid");
    request.erase("material_uids");
    if (request.contains("hardware_mode") && request.at("hardware_mode") != "preserve_source") {
        invalid("built-in native sources require hardware_mode='preserve_source'");
    }
    request["hardware_mode"] = "preserve_source";
    if (slicer_id == "OrcaSlicer" && !compatibility) {
        request["source_slicer"] = slicer_id;
        request["source_version"] = application_version;
    }
    if (request.contains("material_mode") && request.at("material_mode") != "preserve_template") {
        invalid("built-in native sources require material_mode='preserve_template'");
    }
    request["material_mode"] = "preserve_template";
    if (request.contains("preserve_source_material_settings") &&
        request.at("preserve_source_material_settings") != true) {
        invalid("built-in native sources preserve the explicitly selected native material settings");
    }
    request["preserve_source_material_settings"] = true;
    auto composed = json::parse(detail::compose_project_with_context(
        std::move(project), std::move(request), canonical, target, field_context));
    if (compatibility) composed["process_source"] = provenance;
    if (retained_materials) {
        auto material_provenance = provenance;
        material_provenance["filament_settings_id"] = material_names;
        composed["material_source"] = std::move(material_provenance);
    } else {
        composed["material_source"] = {{"source_slicer_id", slicer_id},
            {"source_application_version", application_version},
            {"filament_settings_id", material_names}};
    }
    return composed;
}

json offered_build_plates(const json &canonical, const json &binding, const json &target) {
    json plates = json::array();
    const auto &machines = canonical.at("machines");
    const auto machine = std::find_if(machines.begin(), machines.end(), [&](const json &m) {
        return m.at("machine_uid") == binding.at("machine_uid");
    });
    const auto &supported = binding.contains("supported_build_plate_uids") ?
        binding.at("supported_build_plate_uids") : machine->at("supported_build_plate_uids");
    for (const auto &plate : target.at("build_plate_bindings")) {
        if (std::find(supported.begin(), supported.end(), plate.at("build_plate_uid")) != supported.end()) {
            plates.push_back({{"build_plate_uid", plate.at("build_plate_uid")}, {"name", plate.at("project_value")}});
        }
    }
    return plates;
}

bool contains_plate(const json &plates, const json &uid) {
    return std::any_of(plates.begin(), plates.end(), [&](const json &plate) {
        return plate.at("build_plate_uid") == uid;
    });
}

json process_choices(const json &source, NativeProfileCatalog &catalog) {
    const auto machine = catalog.resolve(required_string(source, "machine_profile_path", "native source"));
    const auto name = required_string(source, "source_machine_profile_name", "native source");
    json choices = json::array();
    for (const auto &option : profile_options(source, "print_profile_options", "native source")) {
        json choice = {{"name", option.at("name")}, {"available", option.contains("path")}};
        if (option.contains("path")) {
            try {
                const auto profile = catalog.resolve(required_string(option, "path", "native process"));
                if (profile.contains("layer_height")) choice["layer_height"] = profile.at("layer_height");
                const auto profile_name = option.at("name").get<std::string>();
                auto alias = profile.value("alias", profile_name.substr(0, profile_name.find('@')));
                const auto last = alias.find_last_not_of(" \t");
                alias = last == std::string::npos ? "" : alias.substr(0, last + 1);
                choice["alias"] = alias;
                choice["available"] = preset_compatible_with_printer(
                    profile, machine, name, catalog.field_inventory(source).at("fields"));
                if (!choice["available"].get<bool>()) {
                    choice["unavailable_reason"] = "native process profile is not compatible with '" + name + "'";
                }
            } catch (const ProjectSettingsError &error) {
                choice["available"] = false;
                choice["unavailable_reason"] = error.what();
            }
        } else {
            choice["unavailable_reason"] = option.value("unavailable_reason", "native profile file is unavailable");
        }
        choices.push_back(std::move(choice));
    }
    return choices;
}

std::optional<double> native_layer_height(const json &value) {
    const auto numeric = value.is_string()
        ? json::parse(value.get<std::string>(), nullptr, false) : value;
    if (!numeric.is_number()) return std::nullopt;
    const double height = numeric.get<double>();
    return std::isfinite(height) ? std::optional<double>(height) : std::nullopt;
}

std::string default_process_name(const json &source, const json &choices) {
    const auto preferred = source.value("default_print_profile_name", std::string());
    const json *previous = nullptr;
    for (const auto &choice : choices) {
        if (choice.at("name") != preferred) continue;
        if (choice.at("available").get<bool>()) return preferred;
        previous = &choice;
    }
    // Match the native preference order after compatibility filtering: preset
    // alias, layer height, then the first compatible name in lexical order.
    // The incompatible preferred preset contributes identity only, never data.
    const auto alias = previous ? previous->value("alias", std::string()) : std::string();
    const auto height = native_layer_height(previous ? previous->value("layer_height", json()) : json());
    std::string selected;
    int best = -1;
    for (const auto &choice : choices) {
        if (!choice.at("available").get<bool>()) continue;
        const auto name = choice.at("name").get<std::string>();
        const auto candidate_height = native_layer_height(choice.value("layer_height", json()));
        const int rank = (!alias.empty() && choice.value("alias", std::string()) == alias ? 2 : 0) +
            (height && candidate_height && std::abs(*height - *candidate_height) < 0.0005 ? 1 : 0);
        if (rank > best || (rank == best && name < selected)) {
            selected = name;
            best = rank;
        }
    }
    return selected;
}

json material_choices(const json &source, const json &target, const json &plates,
                      const json &selected_plate, NativeProfileCatalog &catalog,
                      const std::string &machine_name) {
    const auto machine = catalog.resolve(required_string(source, "machine_profile_path", "native source"));
    json choices = json::array();
    for (const auto &option : profile_options(source, "filament_profile_options", "native source")) {
        const auto name = required_string(option, "name", "native material");
        json choice = {{"name", name}, {"available", false}};
        if (!option.contains("path")) {
            choice["unavailable_reason"] = option.value("unavailable_reason", "native profile file is unavailable");
            choice["source_unavailable"] = true;
            choices.push_back(std::move(choice));
            continue;
        }
        json profile;
        std::string type;
        bool machine_compatible = false;
        try {
            profile = catalog.resolve(required_string(option, "path", "native material"));
            type = native_profile_material_type(profile, name);
            machine_compatible = preset_compatible_with_printer(
                profile, machine, machine_name, catalog.field_inventory(source).at("fields"));
        } catch (const ProjectSettingsError &error) {
            choice["unavailable_reason"] = error.what();
            choice["source_unavailable"] = true;
            choices.push_back(std::move(choice));
            continue;
        }
        choice["material_type"] = type;
        const auto vendors = profile.value("filament_vendor", json::array());
        choice["vendor"] = vendors.is_array() && !vendors.empty() && vendors.front().is_string()
            ? vendors.front().get<std::string>() : std::string();
        choice["machine_compatible"] = machine_compatible && !type.empty();
        choice["supported_build_plate_uids"] = json::array();
        for (const auto &plate : target.at("build_plate_bindings")) {
            const auto uid = plate.at("build_plate_uid");
            if (contains_plate(plates, uid) && material_supports_plate(profile, plate)) {
                choice["supported_build_plate_uids"].push_back(uid);
            }
        }
        if (!machine_compatible) {
            choice["unavailable_reason"] = "native profile is incompatible with the selected machine";
        } else if (type.empty()) {
            choice["unavailable_reason"] = "native profile has no material type";
        } else if (!selected_plate.is_null() && !material_supports_plate(profile, selected_plate)) {
            choice["unavailable_reason"] = "native profile does not support the selected build plate";
        } else {
            choice["available"] = true;
        }
        choices.push_back(std::move(choice));
    }
    return choices;
}

json resolve_prusa_materials(const json &input, const json &target,
                            const std::filesystem::path &source_root) {
    auto request = input;
    const auto overflow = detail::prusa::validate_builtin_material_selection(request, target, source_root);
    auto source = detail::prusa::options(request, target, source_root);
    const auto &materials = required_array(request, "source_materials", "material selection");
    const auto &plates = source.at("build_plates");
    const auto uid = request.value("build_plate_uid",
        plates.front().at("build_plate_uid").get<std::string>());
    if (!contains_plate(plates, uid)) invalid("build_plate_uid is not offered by this native configuration");
    json plate = {{"build_plate_uid", uid}, {"project_value", uid}};
    json profiles = source.at("filament_profiles");
    for (auto &profile : profiles) {
        profile["vendor"] = "";
        profile["machine_compatible"] = profile.at("available");
        profile["supported_build_plate_uids"] = json::array({uid});
    }
    // Prusa's existing preset selection accepts one name or native capacity.
    // Preserve that public contract while resolving the caller's logical slots.
    if (request.contains("native_filament_profile_names")) {
        const auto names = request.at("native_filament_profile_names");
        if (overflow && names.size() > 1 && names.size() < materials.size()) {
            // An over-capacity request has no native preset for the extra slots.
            request.erase("native_filament_profile_names");
        } else if (names.is_array() && !names.empty() && names.size() != materials.size()) {
            json logical = json::array();
            for (std::size_t slot = 0; slot < materials.size(); ++slot) {
                logical.push_back(names.at(names.size() == 1 ? 0 : slot));
            }
            request["native_filament_profile_names"] = std::move(logical);
        }
    }
    auto selection = detail::resolve_native_material_selection(
        request, source, target, materials, plate, profiles, plates);
    if (overflow) reject_tool_overflow(selection, plate, materials.size(), *overflow);
    return selection;
}

}  // namespace

std::string resolve_project_materials(std::string_view request_json,
                                     const std::filesystem::path &data_root) {
    try {
        const auto request = json::parse(request_json);
        const auto target = json::parse(metadata_target_data(
            required_string(request, "slicer_id", "material selection"),
            required_string(request, "application_version", "material selection"), data_root));
        const auto source_root = data_root / "native_project_sources";
        if (detail::prusa::is_target(target)) {
            return resolve_prusa_materials(request, target, source_root).dump();
        }
        const auto canonical = read_json(safe_path(data_root, "translations/canonical.json"),
                                         "canonical data");
        return compose_builtin_project(request, canonical, target, source_root, true).dump();
    } catch (const ProjectSettingsError &) {
        throw;
    } catch (const json::exception &error) {
        invalid(std::string("invalid material selection JSON: ") + error.what());
    } catch (const std::filesystem::filesystem_error &error) {
        invalid(std::string("native material selection file access failed: ") + error.what());
    }
}

std::string metadata_target_catalog(const std::filesystem::path &data_root) {
    const auto index = read_json(safe_path(data_root, "translations/supported-targets.json"),
                                 "supported targets");
    json targets = json::array();
    for (const auto &target : required_array(index, "targets", "supported targets")) {
        targets.push_back({
            {"slicer_id", required_string(target, "slicer_id", "target")},
            {"application_version", required_string(target, "application_version", "target")},
        });
    }
    return json{{"schema_version", 1}, {"targets", std::move(targets)}}.dump();
}

std::string native_project_options(std::string_view request_json,
                                   const std::filesystem::path &data_root) {
    try {
        const auto request = json::parse(request_json);
        if (!request.is_object()) invalid("options request must be a JSON object");
        const auto slicer = required_string(request, "slicer_id", "options request");
        const auto version = required_string(request, "application_version", "options request");
        const auto machine_uid = required_string(request, "machine_uid", "options request");
        const auto nozzle_uid = required_string(request, "nozzle_uid", "options request");
        const auto target = json::parse(metadata_target_data(slicer, version, data_root));
        if (detail::prusa::is_target(target)) {
            return detail::prusa::options(request, target, data_root / "native_project_sources").dump();
        }
        const auto canonical = read_json(safe_path(data_root, "translations/canonical.json"),
                                         "canonical data");
        NativeProfileCatalog catalog(data_root / "native_project_sources");
        const auto matches = matching_source_rows(catalog.index(), slicer, version,
                                                  machine_uid, nozzle_uid);
        if (matches.size() != 1) invalid("no unique native source for requested machine/nozzle");
        const auto &source = *matches.front();
        const auto machine_name = required_string(source, "source_machine_profile_name", "native source");
        const auto &binding = require_target_machine_binding(canonical, target, slicer, version, machine_uid,
                                       nozzle_uid, machine_name);

        auto plates = offered_build_plates(canonical, binding, target);
        json selected_plate;
        if (request.contains("build_plate_uid")) {
            const auto uid = required_string(request, "build_plate_uid", "options request");
            if (!contains_plate(plates, uid)) invalid("build_plate_uid is not supported by the requested target/machine");
            selected_plate = detail::resolve_source_plate(json::object(), request, target);
        }
        auto processes = process_choices(source, catalog);
        const auto default_process = default_process_name(source, processes);
        auto materials = material_choices(source, target, plates, selected_plate, catalog, machine_name);
        json default_materials = json::array();
        for (const auto &name : source.value("default_filament_profile_names", json::array())) {
            if (std::any_of(materials.begin(), materials.end(), [&](const json &choice) {
                    return choice.at("name") == name && choice.value("machine_compatible", false);
                })) default_materials.push_back(name);
        }
        json result = {{"schema_version", 1}, {"slicer_id", slicer},
            {"application_version", version}, {"machine_uid", machine_uid},
            {"nozzle_uid", nozzle_uid}, {"source_machine_profile_name", machine_name},
            {"availability", source.at("availability")},
            {"process_settings_contract", target.at("process_settings_contract")},
            {"build_plates", std::move(plates)},
            {"print_profiles", std::move(processes)}, {"filament_profiles", std::move(materials)},
            {"default_print_profile_name", default_process},
            {"default_filament_profile_names", std::move(default_materials)}};
        if (source.contains("compatibility_project")) {
            const auto &record = source.at("compatibility_project");
            result["compatibility_source"] = {
                {"source_slicer_id", record.at("source_slicer_id")},
                {"source_application_version", record.at("source_application_version")},
                {"source_profile_name", record.at("source_profile_name")}};
        }
        return result.dump();
    } catch (const ProjectSettingsError &) {
        throw;
    } catch (const json::exception &error) {
        invalid(std::string("invalid native options JSON: ") + error.what());
    } catch (const std::filesystem::filesystem_error &error) {
        invalid(std::string("native options file access failed: ") + error.what());
    }
}

std::string native_project_source(std::string_view request_json,
                                  const std::filesystem::path &data_root) {
    try {
        const auto request = json::parse(request_json);
        const auto slicer = required_string(request, "slicer_id", "native source request");
        const auto version = required_string(request, "application_version", "native source request");
        const auto nozzle = required_string(request, "nozzle_uid", "native source request");
        const bool by_uid = request.contains("machine_uid");
        const bool by_name = request.contains("source_machine_profile_name");
        if (by_uid == by_name) {
            invalid("native source request requires exactly one machine_uid or source_machine_profile_name");
        }
        const char *selector = by_uid ? "machine_uid" : "source_machine_profile_name";
        const auto identity = required_string(request, selector, "native source request");
        auto matches = [&](const json &source) {
            return source.is_object() && source.value(selector, std::string()) == identity &&
                source.value("nozzle_uid", std::string()) == nozzle;
        };
        if (slicer == "PrusaSlicer") {
            if (!detail::supports_target(slicer, version)) invalid("unsupported PrusaSlicer version");
            const auto catalog = detail::prusa::catalog(data_root);
            json selected;
            for (const auto &source : catalog.at("sources")) {
                if (!matches(source)) continue;
                if (!selected.is_null()) invalid("no unique native source for requested machine/nozzle");
                selected = source;
            }
            if (selected.is_null()) invalid("no unique native source for requested machine/nozzle");
            selected["filament_slot_policy"] = catalog.at("filament_slot_policy");
            return selected.dump();
        }
        NativeProfileCatalog catalog(data_root);
        const json *selected = nullptr;
        for (const auto &source : catalog.index().at("sources")) {
            if (!matches(source) || source.value("slicer_id", std::string()) != slicer ||
                source.value("application_version", std::string()) != version) continue;
            if (selected) invalid("no unique native source for requested machine/nozzle");
            selected = &source;
        }
        if (!selected) invalid("no unique native source for requested machine/nozzle");
        return public_source_record(*selected, catalog).dump();
    } catch (const ProjectSettingsError &) {
        throw;
    } catch (const json::exception &error) {
        invalid(std::string("invalid native source request JSON: ") + error.what());
    } catch (const std::filesystem::filesystem_error &error) {
        invalid(std::string("native source file access failed: ") + error.what());
    }
}

std::string native_project_source_catalog(
    std::string_view slicer_id,
    std::string_view application_version,
    const std::filesystem::path &data_root) {
    try {
        if (slicer_id == "PrusaSlicer") {
            if (!detail::supports_target(slicer_id, application_version)) invalid("unsupported PrusaSlicer version");
            return detail::prusa::catalog(data_root).dump();
        }
        NativeProfileCatalog catalog(data_root);
        const auto &index = catalog.index();
        json sources = json::array();
        for (const auto &source : index.at("sources")) {
            if (!source.is_object() ||
                source.value("slicer_id", std::string()) != slicer_id ||
                source.value("application_version", std::string()) != application_version) {
                continue;
            }
            sources.push_back(public_source_record(source, catalog));
        }
        return json{{"schema_version", 1},
                    {"slicer_id", slicer_id},
                    {"application_version", application_version},
                    {"sources", std::move(sources)}}.dump();
    } catch (const ProjectSettingsError &) {
        throw;
    } catch (const json::exception &error) {
        invalid(std::string("invalid native source catalog JSON: ") + error.what());
    } catch (const std::filesystem::filesystem_error &error) {
        invalid(std::string("native source catalog file access failed: ") + error.what());
    }
}

std::string compose_builtin_project_settings(
    std::string_view request_json,
    std::string_view canonical_json,
    std::string_view target_json,
    const std::filesystem::path &data_root) {
    try {
        const auto request = json::parse(request_json);
        const auto canonical = json::parse(canonical_json);
        const auto target = json::parse(target_json);
        if (detail::prusa::is_target(target)) {
            if (request.contains("source_materials") && !request.at("source_materials").empty()) {
                const auto selection = resolve_prusa_materials(request, target, data_root);
                if (!selection.at("ready").get<bool>()) {
                    throw ProjectSettingsError(
                        selection.at("issues").front().at("message").get<std::string>(), selection.dump());
                }
            }
            return detail::prusa::compose_builtin(request, target, data_root).dump();
        }
        if (!request.is_object() || !canonical.is_object() || !target.is_object()) {
            invalid("built-in project source inputs must be JSON objects");
        }
        return compose_builtin_project(request, canonical, target, data_root).dump();
    } catch (const ProjectSettingsError &) {
        throw;
    } catch (const json::exception &error) {
        invalid(std::string("invalid built-in project source JSON: ") + error.what());
    } catch (const std::filesystem::filesystem_error &error) {
        invalid(std::string("native project source file access failed: ") + error.what());
    }
}

std::string metadata_target_data(std::string_view slicer_id,
                                 std::string_view application_version,
                                 const std::filesystem::path &data_root) {
    const auto index = read_json(safe_path(data_root, "translations/supported-targets.json"),
                                 "supported targets");
    json selected;
    for (const auto &entry : index.at("targets")) {
        if (entry.at("slicer_id") != std::string(slicer_id) ||
            (!application_version.empty() && entry.at("application_version") != std::string(application_version))) continue;
        if (!selected.is_null()) invalid("packaged slicer/version selection is not unique");
        selected = entry;
    }
    if (selected.is_null()) invalid("unsupported metadata target version: " + std::string(slicer_id) + " " + std::string(application_version));
    const auto target = read_json(safe_path(data_root,
        "translations/targets/" + required_string(selected, "filename", "supported target")), "packaged target");
    const auto &contract = target.at("target_contract");
    if (contract.at("slicer_id") != selected.at("slicer_id") ||
        contract.at("application_version") != selected.at("application_version")) {
        invalid("packaged target identity does not match its index entry");
    }
    return target.dump();
}

std::string native_field_inventory(std::string_view slicer_id,
                                    std::string_view application_version,
                                    const std::filesystem::path &data_root) {
    const auto target = json::parse(metadata_target_data(slicer_id, application_version, data_root));
    const auto &identity = target.at("target_contract");
    const auto &contract = target.at("process_settings_contract");
    if (detail::prusa::is_target(target)) {
        const auto schema = read_json(data_root / "native_project_sources/prusa-3/schema.json", "Prusa native schema");
        json fields = json::object();
        std::size_t supported = 0;
        for (const auto *group : {"print", "printer", "filament"}) {
            for (const auto &definition : schema.at(group).at("items")) {
                const auto name = definition.at("name").get<std::string>();
                const bool accepted = std::string(group) == "print" && contract.at("fields").contains(name);
                if (accepted) ++supported;
                fields[std::string(group) + "." + name] = {
                    {"definitions", json::array({definition})},
                    {"profile_groups", json::array({group})},
                    {"process_override_status", accepted ? "supported" : "sdk_not_supported"}};
                if (std::string(group) == "filament") {
                    fields[std::string(group) + "." + name]["material_override_status"] =
                        target.at("material_settings_contract").at("fields").contains(name) ? "supported" : "sdk_not_supported";
                }
            }
        }
        return json{{"slicer_id", identity.at("slicer_id")},
            {"application_version", identity.at("application_version")},
            {"source", contract.at("source")}, {"fields", fields},
            {"process_settings_contract", contract},
            {"material_settings_contract", target.at("material_settings_contract")},
            {"summary", {{"observed_native_fields", fields.size()},
                {"supported", supported}, {"sdk_not_supported", fields.size() - supported}, {"unverified", 0}}}}.dump();
    }
    const auto index = read_json(safe_path(data_root, "translations/supported-targets.json"),
                                 "supported targets");
    json result;
    for (const auto &row : index.at("targets")) {
        if (row.at("slicer_id") == identity.at("slicer_id") &&
            row.at("application_version") == identity.at("application_version")) {
            result = read_json(safe_path(data_root, "translations/native-fields/" +
                required_string(row, "filename", "target")), "native field inventory");
            break;
        }
    }
    if (result.is_null()) invalid("native field inventory is unavailable for selected target");
    if (result.at("slicer_id") != identity.at("slicer_id") ||
        result.at("application_version") != identity.at("application_version") ||
        result.at("source") != contract.at("source")) {
        invalid("native field inventory provenance differs from process contract; refresh both together");
    }
    json summary = {{"observed_native_fields", result.at("fields").size()},
        {"supported", 0}, {"sdk_not_supported", 0}, {"unverified", 0},
        {"process_profile_observed_fields", 0}, {"process_profile_supported_fields", 0}};
    for (auto &[key, field] : result.at("fields").items()) {
        bool native_present = field.contains("native_export_shape");
        if (contract.at("source").value("exact_application_definitions", false) &&
            field.contains("definitions")) {
            for (const auto &definition : field.at("definitions")) {
                if (!definition.contains("conditions")) native_present = true;
            }
        }
        const bool supported = contract.at("fields").contains(key);
        const std::string status = supported ? "supported" :
            native_present ? "sdk_not_supported" : "unverified";
        field["process_override_status"] = status;
        summary[status] = summary.at(status).get<std::size_t>() + 1;
        const auto groups = field.value("profile_groups", json::array());
        if (std::find(groups.begin(), groups.end(), json("process")) != groups.end()) {
            summary["process_profile_observed_fields"] =
                summary.at("process_profile_observed_fields").get<std::size_t>() + 1;
            if (supported) summary["process_profile_supported_fields"] =
                summary.at("process_profile_supported_fields").get<std::size_t>() + 1;
        }
    }
    result["summary"] = std::move(summary);
    result["process_settings_contract"] = contract;
    result["input_aliases"] = json::object();
    for (const auto &[alias, key] : contract.at("aliases").items()) {
        result["input_aliases"][alias] = {{"status", "converted"}, {"native_field", key}};
    }
    result["status_definitions"] = {
        {"supported", "Accepted native field in FatCat's explicit process override API"},
        {"converted", "Reviewed input alias or value mapping in process_settings_contract"},
        {"sdk_not_supported", "Native evidence exists, but this process override API does not accept the field; other FatCat APIs may own it"},
        {"target_not_supported", "Used only for a canonical enum token excluded by an exact native parse map; legacy replacements and feature interactions remain outside scope"},
        {"unverified", "Native support is not established for this version; absent keys have this status too"}};
    return result.dump();
}

std::string compose_builtin_project_settings(std::string_view request_json,
                                             const std::filesystem::path &data_root) {
    const auto request = json::parse(request_json);
    const auto target = metadata_target_data(request.at("slicer_id").get<std::string>(),
        request.at("application_version").get<std::string>(), data_root);
    return compose_builtin_project_settings(request_json,
        read_text(safe_path(data_root, "translations/canonical.json")), target,
        data_root / "native_project_sources");
}

std::string compose_project_settings_from_data(std::string_view project_json,
    std::string_view request_json, const std::filesystem::path &data_root) {
    auto request = json::parse(request_json);
    const auto target_text = metadata_target_data(request.at("slicer_id").get<std::string>(),
        request.at("application_version").get<std::string>(), data_root);
    auto target = json::parse(target_text);
    if (detail::prusa::is_target(target)) {
        return detail::prusa::compose(json::parse(project_json), request, target).dump();
    }
    auto field_context = detail::MaterialContext::for_target(target);
    resolve_source_group_sizes(field_context, json::parse(project_json), request, data_root);
    if (request.contains("merge_sources") && request.contains("source_materials")) {
        const auto &palette = required_array(request, "source_materials", "merged request");
        std::set<std::size_t> present;
        std::set<std::string> source_ids;
        for (const auto &source : request.at("merge_sources")) {
            source_ids.insert(source.at("source_id").get<std::string>());
            for (const auto &slot : source.at("slots")) {
                const auto id = slot.at("source_slot_id").get<std::size_t>();
                if (id >= palette.size()) invalid("merged source slot is outside the selected palette");
                present.insert(id);
            }
        }
        bool missing_pair = false;
        for (const auto row : present) {
            for (const auto column : present) {
                bool supplied = false;
                for (const auto &source : request.at("merge_sources")) {
                    bool has_row = false, has_column = false;
                    for (const auto &slot : source.at("slots")) {
                        has_row = has_row || slot.at("source_slot_id") == row;
                        has_column = has_column || slot.at("source_slot_id") == column;
                    }
                    supplied = supplied || (has_row && has_column);
                }
                missing_pair = missing_pair || !supplied;
            }
        }
        const bool native_transition_defaults =
            target.at("package_dialect").contains("flush_volume_defaults");
        if (present.size() != palette.size() ||
            (missing_pair && !native_transition_defaults)) {
            // Complete absent selections with the same packaged native-source
            // synthesis used by ordinary exports. Actual source slots remain
            // authoritative; the carrier has no geometry and retains the
            // source process instead of introducing a replacement process.
            json native_request = {
                {"project_source", "fatcat_native"},
                {"slicer_id", request.at("slicer_id")},
                {"application_version", request.at("application_version")},
                {"machine_uid", request.at("machine_uid")},
                {"nozzle_uid", request.at("nozzle_uid")},
                {"source_materials", palette}, {"filament_slot_mode", "compact"}
            };
            if (request.contains("build_plate_uid")) native_request["build_plate_uid"] = request.at("build_plate_uid");
            const auto native_result = json::parse(compose_builtin_project_settings(native_request.dump(), data_root));
            const auto defaults = json::parse(native_result.at("project_settings_json").get<std::string>());
            const auto first = json::parse(project_json);
            for (const auto *key : {"printer_model", "nozzle_diameter"}) {
                if (first.at(key) != defaults.at(key)) invalid("missing palette completion hardware differs from source");
            }
            const auto &snapshot = target.at("package_dialect").at("filament_snapshot");
            const auto slicer = request.at("slicer_id").get<std::string>();
            json hints = request;
            const auto &first_source = request.at("merge_sources").front();
            for (const char *key : {"source_slicer", "source_version"})
                if (first_source.contains(key)) hints[key] = first_source.at(key);
            const auto producer = field_context.target().source(first, hints);
            const bool native_source = detail::ProjectLayout::describes(first, hints, producer);
            auto normalized = native_source ? first : detail::prepare_source_merge_project(first, snapshot, field_context);
            if (native_source) detail::normalize_native_slot_encodings(normalized, producer, field_context);
            // Retain the source process and hardware, including unknown fields.
            // Only fields declared by the target as material-slot data come
            // from the native defaults; this is not another process authority.
            json carrier = normalized;
            std::set<std::string> slot_keys;
            if (native_source) {
                // The carrier borrows hardware and process settings, but all its material
                // data (including variant owners and device widths) comes from the new presets.
                const detail::ProjectLayout original_layout(normalized, producer, field_context, palette.size());
                for (const auto &[key, field] : original_layout.fields) slot_keys.insert(key);
                const auto native_version = request.at("application_version").get<std::string>();
                const detail::ProjectLayout default_layout(defaults, {slicer, native_version}, field_context, palette.size());
                for (const auto &[key, field] : default_layout.fields) slot_keys.insert(key);
            } else {
                const auto merge_dialect = detail::source_merge_dialect(target.at("package_dialect"), normalized, field_context);
                for (const auto &rule : merge_dialect.at("filament_snapshot").at("array_rules"))
                    for (const auto &key : rule.at("keys")) slot_keys.insert(key.get<std::string>());
            }
            for (const auto &key : slot_keys) {
                if (defaults.contains(key)) carrier[key] = defaults.at(key);
                else carrier.erase(key);
            }
            const auto difference_key = snapshot.at("difference_list_key").get<std::string>();
            if (defaults.contains(difference_key)) carrier[difference_key] = defaults.at(difference_key);
            const auto offset = snapshot.at("filament_slot_offset").get<std::size_t>();
            const auto tail = snapshot.at("trailing_entry_count").get<std::size_t>();
            if (normalized.contains(difference_key) && carrier.contains(difference_key)) {
                auto &entries = carrier.at(difference_key);
                const auto &original = normalized.at(difference_key);
                for (std::size_t i = 0; i < offset; ++i) entries.at(i) = original.at(i);
                for (std::size_t i = 0; i < tail; ++i) entries.at(entries.size() - tail + i) = original.at(original.size() - tail + i);
            }
            if (first.contains("inherits_group") && !first.at("inherits_group").empty()) {
                const auto &original = first.at("inherits_group");
                if (!original.is_array() || original.size() != first.at("filament_settings_id").size() + 2) {
                    invalid("source inherits_group does not match its material slots");
                }
                json inheritance = json::array({original.front()});
                for (const auto &material : defaults.at("filament_settings_id")) inheritance.push_back(material);
                inheritance.push_back(original.back());
                carrier["inherits_group"] = std::move(inheritance);
            }
            std::string id = "native-material-defaults";
            while (source_ids.count(id)) id += "-";
            json slots = json::array();
            for (std::size_t index = 0; index < palette.size(); ++index) {
                if (present.count(index)) continue;
                slots.push_back({{"source_slot_id", index}, {"source_slot_index", index},
                    {"slot_name", palette.at(index).value("name", std::string())},
                    {"preview_color", palette.at(index).at("colour")},
                    {"material_id", defaults.at("filament_settings_id").at(index)}});
            }
            if (!slots.empty()) {
                json native_source_row = {{"source_id", id}, {"project_settings", carrier}, {"slots", slots}};
                if (native_source) {
                    native_source_row["source_slicer"] = slicer;
                    native_source_row["source_version"] = request.at("application_version");
                }
                request["merge_sources"].push_back(std::move(native_source_row));
                resolve_source_group_sizes(field_context, carrier, native_request, data_root);
            }
            // Native transition defaults supply only pairs absent from every
            // source, while source transition values and conflicts survive.
            if (!native_transition_defaults) request["merge_default_project"] = defaults;
        }
    }
    return detail::compose_project_with_context(json::parse(project_json), std::move(request),
        read_json(safe_path(data_root, "translations/canonical.json"), "canonical data"), target, field_context);
}

std::string compose_model_metadata_from_data(std::string_view project_json,
    std::string_view request_json, const std::filesystem::path &data_root) {
    const auto request = detail::parse_json_object<MetadataComponentsError>(request_json, "metadata request");
    return compose_model_metadata(project_json, request_json,
        metadata_target_data(request.at("slicer_id").get<std::string>(),
            request.at("application_version").get<std::string>(), data_root));
}

}  // namespace fatcat
