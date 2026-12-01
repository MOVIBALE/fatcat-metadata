#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

namespace fatcat::detail {

enum class NativeSlotDomain { unknown, material, variant, device, fixed, ambiguous };

constexpr bool is_material_domain(NativeSlotDomain domain) {
    return domain == NativeSlotDomain::material || domain == NativeSlotDomain::variant ||
           domain == NativeSlotDomain::device;
}

// For an unknown version use only a consistent role among that slicer's indexed definitions.
NativeSlotDomain native_slot_domain(std::string_view slicer, std::string_view version,
                                    std::string_view key);
// Return canonical public identifiers for diagnostics; never echo unknown input values.
std::string_view known_native_release(std::string_view slicer, std::string_view version);
bool shared_bambu_orca_format(std::string_view version);
bool legacy_orca_slot_format(std::string_view version);
bool legacy_orca_printer_option(std::string_view key);
bool known_native_slicer(std::string_view slicer);
bool known_native_field(std::string_view key);
enum class NativeVectorEncoding { none, comma, strings };
NativeVectorEncoding native_vector_encoding(std::string_view key);

// The width of one device field in an exact native filament preset (or parent).
// A user preset, an ambiguous native name or an unindexed release has no entry.
std::optional<std::size_t> native_device_width(std::string_view slicer, std::string_view version,
                                               std::string_view profile, std::string_view key);

// An ID can occur in several unrelated system presets. Return a width only if all
// matching presets agree for this field, across the catalog or for the named printer.
std::optional<std::size_t> native_device_id_width(std::string_view slicer, std::string_view version,
                                                  std::string_view filament_id, std::string_view key,
                                                  std::string_view printer = {});

}  // namespace fatcat::detail
