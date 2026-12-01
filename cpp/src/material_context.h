#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "fatcat/project_settings.h"
#include "native_slot_schema.h"

namespace fatcat::detail {

struct MaterialRange {
    std::size_t begin;
    std::size_t size;
};

// All readers consume ranges, independently of how their boundaries were found.
struct MaterialLayout {
    std::vector<MaterialRange> slots;
    bool native_groups = false;

    nlohmann::json group(const nlohmann::json &values, std::size_t slot) const {
        const auto range = slots.at(slot);
        return nlohmann::json::array_t(values.begin() + range.begin,
                                      values.begin() + range.begin + range.size);
    }
};

struct MaterialFieldRule {
    bool material_source_override;
    std::string selection;
    std::size_t group_size;
    std::string segment_lengths;
    bool pad_with_schema_default;
};

struct SourceDialect {
    std::string slicer;
    std::string version;
};

struct TargetDialect {
    SourceDialect application;
    std::string saved_format;

    static TargetDialect from_target(const nlohmann::json &target);
    SourceDialect source(const nlohmann::json &project, const nlohmann::json &hints) const;
};

// Per-composition knowledge. Never serialized into a target or exported project.
class MaterialContext {
public:
    // The two snapshot-only compatibility APIs have no selected target.
    explicit MaterialContext(const nlohmann::json &snapshot);
    static MaterialContext for_target(const nlohmann::json &target);
    const TargetDialect &target() const { return target_; }
    NativeSlotDomain source_domain(const SourceDialect &source, std::string_view key) const;
    bool is_material(std::string_view key) const;
    bool copies_material(std::string_view key) const;
    void complete_defaults(nlohmann::json &project) const;
    const std::map<std::string, MaterialFieldRule, std::less<>> &rules() const { return rules_; }
    void compose_profile_segments(nlohmann::json &profile) const;
    void record_profile(const nlohmann::json &profile, const std::string &name);
    MaterialLayout layout(const nlohmann::json &project, const std::string &key,
                          std::size_t count, bool broadcast = false,
                          std::size_t declared_width = 1, bool variable = true) const;

private:
    std::map<std::string, MaterialFieldRule, std::less<>> rules_;
    std::map<std::string, std::map<std::string, std::size_t>> native_widths_;
    nlohmann::json defaults_;
    TargetDialect target_;
};

// Private overloads carry runtime knowledge while installed API signatures stay stable.
std::string compose_project_with_context(nlohmann::json project, nlohmann::json request,
    const nlohmann::json &canonical, const nlohmann::json &target,
    const MaterialContext &materials);
// Return the planned native slot count for validation after the caller's final overrides.
std::optional<std::size_t> apply_source_project_settings(nlohmann::json &project,
    const nlohmann::json &request, const nlohmann::json &target, const MaterialContext &materials);
nlohmann::json prepare_source_merge_project(const nlohmann::json &project,
    const nlohmann::json &snapshot, const MaterialContext &materials);
nlohmann::json source_merge_dialect(const nlohmann::json &dialect,
    const nlohmann::json &project, const MaterialContext &materials);

}  // namespace fatcat::detail
