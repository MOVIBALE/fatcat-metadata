#pragma once

#include "material_context.h"

#include <optional>

namespace fatcat::detail {

// Upper physical head ID for a single-extruder changer, including unoccupied slots.
std::optional<std::size_t> hotend_tool_capacity(const nlohmann::json &project);
inline constexpr std::size_t slots_per_ams = 4;
std::optional<std::size_t> material_slot_tool_limit(const nlohmann::json &project);
nlohmann::json tool_capacity_issue(const nlohmann::json &plate, std::size_t slots,
                                   std::size_t limit, bool includes_ams = false);
// Complete the Bambu per-slot inventory and return installed physical slots with their volume types.
std::map<std::size_t, std::size_t> normalize_hotend_inventory(nlohmann::json &project, std::size_t capacity);

enum class SlotDomain { material, variant, owner, device, directory, scoped, pairs, matrix, unresolved };

[[noreturn]] void throw_slot_layout_error(const SourceDialect &source, std::size_t source_slots,
                                          std::size_t target_slots, std::string_view key, SlotDomain domain,
                                          std::size_t actual, std::string_view reason, bool declared_field = false);

struct SlotField {
    SlotDomain domain;
    // An empty range table for a device means the source did not prove its boundaries.
    MaterialLayout layout;
};

struct SlotPlan {
    std::vector<std::size_t> source_slots;
    bool identity(std::size_t source_count) const;
};

// Describes one immutable input. Each source in a merge has its own layout.
class ProjectLayout {
public:
    ProjectLayout(const nlohmann::json &project, SourceDialect source,
                  const MaterialContext &materials, std::size_t target_slots = 0);

    std::size_t count = 0;
    std::size_t extruders = 1;
    SourceDialect source;
    std::map<std::string, SlotField, std::less<>> fields;
    std::vector<std::string> directory;

    static bool describes(const nlohmann::json &project, const nlohmann::json &request,
                          const SourceDialect &source);
    bool native_variants() const { return native_variants_; }
    const MaterialLayout &ranges(const std::string &key) const;
    const nlohmann::json &field_values(const nlohmann::json &project, const std::string &key) const;
    MaterialRange range(const std::string &key, std::size_t slot) const;
    nlohmann::json remap_components(const nlohmann::json &value,
                                    const std::vector<std::vector<std::size_t>> &outputs_by_source) const;
    void project(nlohmann::json &out, const nlohmann::json &input, const SlotPlan &plan) const;
    [[noreturn]] void fail(std::string_view key, SlotDomain domain, std::size_t length,
                           std::string_view reason) const;

private:
    std::size_t target_slots_;
    bool native_variants_ = false;
    std::map<std::string, std::size_t> lengths_;
    std::map<std::string, nlohmann::json> decoded_unresolved_;
};

std::string encode_device_widths(const std::string &key, const MaterialLayout &ranges);
bool allows_uniform_short_variant(std::string_view key, const nlohmann::json &value);
void normalize_native_slot_encodings(nlohmann::json &project, const SourceDialect &source,
                                     const MaterialContext &materials);
void validate_native_slot_output(const nlohmann::json &project, const SourceDialect &source,
                                 const MaterialContext &materials, std::size_t expected_slots);
void mark_slot_difference(nlohmann::json &project, std::size_t slot, const std::string &key);

}  // namespace fatcat::detail
