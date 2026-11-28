#include "material_context.h"
#include "project_layout.h"


namespace fatcat::detail {
MaterialContext::MaterialContext(const nlohmann::json &snapshot) {
    for (const auto &rule : snapshot.at("array_rules")) {
        if (rule.value("merged_only", false)) continue;
        for (const auto &key : rule.at("keys")) {
            rules_[key.get<std::string>()] = {
                rule.value("material_source_override", false),
                rule.value("selection", std::string()), rule.value("group_size", std::size_t{1})};
        }
    }
    const auto defaults = snapshot.find("native_schema_defaults");
    if (defaults != snapshot.end()) defaults_ = defaults->value("values", nlohmann::json::object());
}

MaterialContext MaterialContext::for_target(const nlohmann::json &target) {
    MaterialContext result(target.at("package_dialect").at("filament_snapshot"));
    const auto &contract = target.at("target_contract");
    result.slicer_ = contract.value("slicer_id", std::string());
    result.version_ = contract.value("application_version", std::string());
    result.saved_format_ = contract.value("saved_project_format_version", std::string());
    return result;
}

NativeSlotDomain MaterialContext::slot_domain(std::string_view key, std::string_view source_slicer,
                                            std::string_view source_version) const {
    // Orca and Flash write their saved-project format number instead of the app release.
    if (slicer_ == source_slicer && !saved_format_.empty() && saved_format_ == source_version)
        return native_slot_domain(source_slicer, version_, key);
    return native_slot_domain(source_slicer, source_version, key);
}

bool MaterialContext::is_material(std::string_view key) const {
    const auto rule = rules_.find(key);
    if (rule != rules_.end()) {
        return rule->second.material_source_override || rule->second.selection == "slot_index" ||
               key == "filament_colour" || key == "filament_multi_colour";
    }
    const auto role = native_slot_domain(slicer_, version_, key);
    return role == NativeSlotDomain::material || role == NativeSlotDomain::variant ||
           role == NativeSlotDomain::device;
}

bool MaterialContext::copies_material(std::string_view key) const {
    const auto rule = rules_.find(key);
    return rule == rules_.end() ? is_material(key) : rule->second.material_source_override;
}

void MaterialContext::complete_defaults(nlohmann::json &project) const {
    const auto identities = project.find("filament_settings_id");
    if (identities == project.end() || !identities->is_array() || identities->empty()) return;
    const auto count = identities->size();
    for (const auto &[key, fallback] : defaults_.items()) {
        if (!copies_material(key) || !fallback.is_array() || fallback.empty()) continue;
        auto value = project.find(key);
        if (value == project.end() || (value->is_array() && value->empty())) {
            auto values = nlohmann::json::array();
            for (std::size_t slot = 0; slot < count; ++slot) {
                for (const auto &entry : fallback) values.push_back(entry);
            }
            project[key] = std::move(values);
        } else {
            const auto rule = rules_.find(key);
            // Native get_at() broadcasts a scalar default. Materialize it for
            // consumers that index the vector directly (e.g. tower planning).
            // Variant groups and explicit per-slot edits keep their own shape.
            if (rule != rules_.end() && rule->second.selection == "default" &&
                rule->second.group_size == 1 && fallback.size() == 1 &&
                value->is_array() && value->size() == 1) {
                *value = nlohmann::json::array_t(count, value->front());
            }
        }
    }
}

void MaterialContext::record_profile(const nlohmann::json &profile, const std::string &name) {
    auto resolved = defaults_.is_object() ? defaults_ : nlohmann::json::object();
    for (const auto &[key, value] : profile.items()) {
        if (!value.is_array() || !value.empty()) resolved[key] = value;
    }
    for (const auto &[key, value] : resolved.items()) {
        if (is_material(key) && value.is_array() && !value.empty()) {
            native_widths_[key][name] = value.size();
        }
    }
}

MaterialLayout MaterialContext::layout(const nlohmann::json &project, const std::string &key,
    std::size_t count, bool broadcast, std::size_t declared_width, bool variable) const {
    const auto value = project.find(key);
    const auto fail = [&]() -> MaterialLayout {
        throw_slot_layout_error({slicer_, version_}, count, count, key, SlotDomain::material,
            value != project.end() && value->is_array() ? value->size() : 0,
            "source values do not match the native preset or declared slot groups", rules_.count(key) != 0);
    };
    if (value == project.end() || !value->is_array() || value->empty() || count == 0) return fail();
    const auto widths = native_widths_.find(key);
    const auto identities = project.find("filament_settings_id");
    if (widths != native_widths_.end() && identities != project.end() &&
        identities->is_array() && identities->size() == count) {
        MaterialLayout result;
        std::size_t offset = 0;
        for (const auto &identity : *identities) {
            if (!identity.is_string()) break;
            const auto width = widths->second.find(identity.get<std::string>());
            if (width == widths->second.end() || width->second > value->size() - offset) break;
            result.slots.push_back({offset, width->second});
            offset += width->second;
        }
        if (result.slots.size() == count && offset == value->size()) {
            result.native_groups = true;
            return result;
        }
    }
    const bool singleton = broadcast && value->size() == 1;
    const auto rule = rules_.find(key);
    const auto width_hint = declared_width > 1 || rule == rules_.end() ? declared_width : rule->second.group_size;
    std::size_t width = 1;
    if (!singleton && value->size() != count) {
        if (key == "flush_volumes_vector" && value->size() == count * 2) width = 2;
        else if (width_hint > 1 && value->size() == count * width_hint) width = width_hint;
        else {
            // Unversioned archive contracts can still carry an explicit owner table.
            // Only a declared variant field shares that axis.
            const auto owners = project.find("filament_self_index");
            if (variable && owners != project.end() && owners->is_array() && owners->size() == value->size() &&
                native_slot_domain(slicer_, version_, key) == NativeSlotDomain::variant) {
                MaterialLayout owner_layout;
                std::size_t cursor = 0;
                for (std::size_t i = 0; i < count; ++i) {
                    const auto start = cursor;
                    while (cursor < owners->size() && owners->at(cursor) == std::to_string(i + 1)) ++cursor;
                    if (cursor == start) return fail();
                    owner_layout.slots.push_back({start, cursor - start});
                }
                if (cursor == value->size()) return owner_layout;
            }
            return fail();
        }
    }
    MaterialLayout result;
    for (std::size_t slot = 0; slot < count; ++slot) {
        result.slots.push_back({singleton ? 0 : slot * width, width});
    }
    return result;
}

}  // namespace fatcat::detail
