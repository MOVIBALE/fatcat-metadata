#include "material_context.h"
#include "project_layout.h"

#include <algorithm>
#include <charconv>

namespace fatcat::detail {
namespace {

std::optional<MaterialLayout> segmented_layout(const nlohmann::json &steps,
                                              std::size_t count, std::size_t values) {
    if (!steps.is_array() || (steps.size() != count && steps.size() != 1)) return std::nullopt;
    MaterialLayout result;
    result.native_groups = true;
    std::size_t offset = 0;
    for (std::size_t slot = 0; slot < count; ++slot) {
        const auto &step = steps.at(steps.size() == 1 ? 0 : slot);
        const auto text = step.is_string() ? step.get<std::string>() : step.dump();
        std::size_t width = 0;
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, width);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !width) return std::nullopt;
        if (steps.size() == 1 && count > 1 && width != 1) return std::nullopt;
        // PresetBundle splits each option independently. A flat column has one
        // entry per spool even when another column carries all its flow modes.
        if (values == count) width = 1;
        if (values == 1 && count > 1) {
            if (width != 1) return std::nullopt;
            result.slots.push_back({0, 1});
        } else {
            if (width > values - offset) return std::nullopt;
            result.slots.push_back({offset, width});
            offset += width;
        }
    }
    if (offset != values && !(offset == 0 && values == 1)) return std::nullopt;
    return result;
}

}  // namespace

MaterialContext::MaterialContext(const nlohmann::json &snapshot) {
    for (const auto &rule : snapshot.at("array_rules")) {
        if (rule.value("merged_only", false)) continue;
        for (const auto &key : rule.at("keys")) {
            rules_[key.get<std::string>()] = {
                rule.value("material_source_override", false),
                rule.value("selection", std::string()), rule.value("group_size", std::size_t{1}),
                rule.value("segment_lengths", std::string()), rule.value("pad_with_schema_default", false)};
        }
    }
    const auto defaults = snapshot.find("native_schema_defaults");
    if (defaults != snapshot.end()) defaults_ = defaults->value("values", nlohmann::json::object());
}

MaterialContext MaterialContext::for_target(const nlohmann::json &target) {
    MaterialContext result(target.at("package_dialect").at("filament_snapshot"));
    result.target_ = TargetDialect::from_target(target);
    return result;
}

NativeSlotDomain MaterialContext::source_domain(const SourceDialect &source, std::string_view key) const {
    const auto role = native_slot_domain(source.slicer, source.version, key);
    if (role != NativeSlotDomain::unknown) return role;
    // A snapshot can declare additional material options for its own producer.
    // The same key in a foreign project can be an opaque vendor extension.
    if (source.slicer != target_.application.slicer ||
        (!source.version.empty() && source.version != target_.application.version)) return role;
    const auto rule = rules_.find(key);
    return rule != rules_.end() && rule->second.material_source_override ? NativeSlotDomain::material : role;
}

bool MaterialContext::is_material(std::string_view key) const {
    const auto rule = rules_.find(key);
    if (rule != rules_.end()) {
        return rule->second.material_source_override || rule->second.selection == "slot_index" ||
               key == "filament_colour" || key == "filament_multi_colour";
    }
    return is_material_domain(native_slot_domain(target_.application.slicer, target_.application.version, key));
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
        const auto rule = rules_.find(key);
        // Native project choices retain existing entries and initialize each new slot separately.
        if (rule != rules_.end() && rule->second.pad_with_schema_default &&
            value != project.end() && value->is_array() && fallback.size() == 1) {
            value->get_ref<nlohmann::json::array_t &>().resize(count, fallback.front());
            continue;
        }
        if (value == project.end() || (value->is_array() && value->empty())) {
            auto values = nlohmann::json::array();
            std::size_t rows = count;
            if (rule != rules_.end() && !rule->second.segment_lengths.empty() &&
                project.contains("filament_flow_support") && project.contains(rule->second.segment_lengths)) {
                rows = 0;
                for (const auto &range : layout(project, "filament_flow_support", count).slots)
                    rows += range.size;
            }
            for (std::size_t row = 0; row < rows; ++row) {
                for (const auto &entry : fallback) values.push_back(entry);
            }
            project[key] = std::move(values);
        } else {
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

void MaterialContext::compose_profile_segments(nlohmann::json &profile) const {
    const auto axis = rules_.find("filament_flow_support");
    if (axis == rules_.end() || axis->second.segment_lengths.empty()) return;
    // Snapmaker PresetBundle::full_fff_config stores every declared flow mode.
    // Missing rows repeat the first value, in the original preset order.
    auto &labels = profile["filament_flow_support"];
    if (labels.is_null() || (labels.is_array() && labels.empty())) labels = {"standard"};
    if (!labels.is_array() || !std::all_of(labels.begin(), labels.end(), [](const auto &v) {
            return v.is_string() && !v.template get_ref<const std::string &>().empty();
        })) throw ProjectSettingsError("invalid filament_flow_support in native material preset");
    const auto width = labels.size();
    profile[axis->second.segment_lengths] = {std::to_string(width)};
    for (const auto &[key, rule] : rules_) {
        if (rule.segment_lengths.empty() || key == "filament_flow_support") continue;
        auto found = profile.find(key);
        if (found == profile.end() || (found->is_array() && found->empty())) {
            if (!defaults_.contains(key)) continue;
            profile[key] = defaults_.at(key);
            found = profile.find(key);
        }
        if (!found->is_array() || found->empty())
            throw ProjectSettingsError("expected a native filament flow vector for " + key);
        const auto first = found->front();
        found->get_ref<nlohmann::json::array_t &>().resize(width, first);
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
        throw_slot_layout_error(target_.application, count, count, key, SlotDomain::material,
            value != project.end() && value->is_array() ? value->size() : 0,
            "source values do not match the native preset or declared slot groups", rules_.count(key) != 0);
    };
    if (value == project.end() || !value->is_array() || value->empty() || count == 0) return fail();
    if (key == "filament_flow_step_size" && rules_.count(key) && value->size() == 1 &&
        (value->front() == "1" || value->front() == 1)) {
        MaterialLayout result;
        result.slots.assign(count, {0, 1});
        return result;
    }
    const auto rule = rules_.find(key);
    if (rule != rules_.end() && !rule->second.segment_lengths.empty()) {
        const auto steps = project.find(rule->second.segment_lengths);
        if (steps != project.end()) {
            auto result = segmented_layout(*steps, count, value->size());
            return result ? std::move(*result) : fail();
        }
    }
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
                native_slot_domain(target_.application.slicer, target_.application.version, key) == NativeSlotDomain::variant) {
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
