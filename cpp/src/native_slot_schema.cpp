#include "native_slot_schema.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>

namespace fatcat::detail {
namespace {

using View = std::string_view;
struct Release { View slicer, version, saved_format; };
struct FieldMasks { std::uint16_t material, variant, device, fixed; };
struct Field { View name; std::uint8_t masks; };
using Widths = std::array<std::uint8_t, 8>;
struct ProfileSlot { std::uint16_t suffix; std::uint8_t releases; };
struct ProfileStem { View name; std::uint16_t begin, size; };

#include "native_slot_schema_data.h"

// The native 3MF tag and an executable may pad version components differently.
// Compare whole components, preserving build numbers and prerelease suffixes.
View version_component(View &text) {
    const auto dot = text.find('.');
    View component = text.substr(0, dot);
    text = dot == View::npos ? View{} : text.substr(dot + 1);
    while (component.size() > 1 && component[0] == '0' &&
           component[1] >= '0' && component[1] <= '9') {
        component.remove_prefix(1);
    }
    return component;
}

bool same_version(View a, View b) {
    if (a.empty() || a.back() == '.') return false;
    while (!a.empty() && !b.empty()) {
        if (version_component(a) != version_component(b)) return false;
    }
    return a.empty() && b.empty();
}

std::optional<std::size_t> release_index(View slicer, View version) {
    std::optional<std::size_t> by_format;
    bool ambiguous = false;
    for (std::size_t i = 0; i < std::size(releases); ++i) {
        const auto &r = releases[i];
        if (slicer != r.slicer) continue;
        if (same_version(version, r.version)) return i;
        if (!r.saved_format.empty() && same_version(version, r.saved_format)) {
            ambiguous = by_format.has_value();
            by_format = i;
        }
    }
    return ambiguous ? std::nullopt : by_format;
}

template<class T, std::size_t N>
const T *lookup_name(const T (&table)[N], View name) {
    const auto found = std::lower_bound(std::begin(table), std::end(table), name,
        [](const T &entry, View value) { return entry.name < value; });
    return found != std::end(table) && found->name == name ? found : nullptr;
}

template<std::size_t N>
std::optional<std::size_t> device_width(View slicer, View version, View key, const ProfileStem *stem,
                                       View suffix, const View (&suffixes)[N], const ProfileSlot *entries) {
    const auto release = release_index(slicer, version);
    if (!stem || !release || *release >= release_widths[0].size()) return std::nullopt;
    const auto field = std::lower_bound(std::begin(device_keys), std::end(device_keys), key);
    if (field == std::end(device_keys) || *field != key) return std::nullopt;
    const auto suffix_entry = std::lower_bound(std::begin(suffixes), std::end(suffixes), suffix);
    if (suffix_entry == std::end(suffixes) || *suffix_entry != suffix) return std::nullopt;
    const auto suffix_id = static_cast<std::size_t>(suffix_entry - std::begin(suffixes));
    const auto first = entries + stem->begin;
    const auto last = first + stem->size;
    const auto entry = std::lower_bound(first, last, suffix_id,
        [](const ProfileSlot &value, std::size_t id) { return value.suffix < id; });
    if (entry == last || entry->suffix != suffix_id) return std::nullopt;
    const auto &widths = width_classes[release_widths[entry->releases][*release]];
    const std::size_t width = widths[field - std::begin(device_keys)];
    return width ? std::optional<std::size_t>(width) : std::nullopt;
}

}  // namespace

View known_native_release(View slicer, View version) {
    const auto release = release_index(slicer, version);
    return release ? releases[*release].version : View{};
}

bool known_native_slicer(View slicer) {
    return std::any_of(std::begin(releases), std::end(releases), [&](const Release &r) { return r.slicer == slicer; });
}

bool known_native_field(View key) {
    return lookup_name(fields, key) != nullptr;
}

NativeSlotDomain native_slot_domain(View slicer, View version, View key) {
    const auto release = release_index(slicer, version);
    const auto *field = lookup_name(fields, key);
    if (!field) return NativeSlotDomain::unknown;
    const auto &masks = field_masks[field->masks];
    unsigned mask = 0;
    if (release) {
        mask = 1u << *release;
    } else {
        std::size_t count = 0;
        for (std::size_t i = 0; i < std::size(releases); ++i) {
            if (releases[i].slicer == slicer) {
                mask |= 1u << i;
                ++count;
            }
        }
        if (count < 2) return NativeSlotDomain::unknown;
        // Bambu accepts options introduced after its earliest indexed format.
        // Orca changed several existing axes; infer only its all-release intersection.
        if (slicer == "BambuStudio") {
            mask &= masks.material | masks.variant | masks.device | masks.fixed;
            if (!mask) return NativeSlotDomain::unknown;
        }
    }
    if ((masks.material & mask) == mask) return NativeSlotDomain::material;
    if ((masks.variant & mask) == mask) return NativeSlotDomain::variant;
    if ((masks.device & mask) == mask) return NativeSlotDomain::device;
    if ((masks.fixed & mask) == mask) return NativeSlotDomain::fixed;
    if (!release && slicer == "OrcaSlicer" && ((masks.material | masks.variant | masks.device) & mask))
        return NativeSlotDomain::ambiguous;
    return NativeSlotDomain::unknown;
}

std::optional<std::size_t> native_device_width(View slicer, View version, View profile, View key) {
    const auto separator = profile.find(" @");
    const auto *stem = lookup_name(profile_stems, profile.substr(0, separator));
    const auto suffix = separator == View::npos ? View{} : profile.substr(separator + 2);
    if (separator != View::npos && suffix.empty()) return std::nullopt;
    return device_width(slicer, version, key, stem, suffix, profile_suffixes, profile_entries);
}

std::optional<std::size_t> native_device_id_width(View slicer, View version, View filament_id, View key,
                                                  View printer) {
    // Orca library profiles cross vendor boundaries. Its ID table is global.
    const auto *machine = lookup_name(filament_id_stems, slicer == "OrcaSlicer" ? View{} : printer);
    return device_width(slicer, version, key, machine, filament_id, filament_id_suffixes, filament_id_entries);
}

}  // namespace fatcat::detail
