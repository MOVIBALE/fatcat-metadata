#include "native_slot_schema.h"

#include <algorithm>
#include <array>
#include <charconv>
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

unsigned release_mask(View slicer, View version) {
    unsigned by_format = 0;
    for (std::size_t i = 0; i < std::size(releases); ++i) {
        const auto &r = releases[i];
        if (slicer != r.slicer) continue;
        if (same_version(version, r.version)) return 1u << i;
        if (!r.saved_format.empty() && same_version(version, r.saved_format)) {
            by_format |= 1u << i;
        }
    }
    return by_format;
}

unsigned shared_release_mask(View version) {
    const auto bambu = release_mask("BambuStudio", version);
    const auto orca = release_mask("OrcaSlicer", version);
    return bambu && orca ? bambu | orca : 0;
}

// Without a producer, the preset or filament ID proves a device width only
// when both catalogs assign it the same width in this saved format.
template<class Lookup>
std::optional<std::size_t> producer_width(View slicer, Lookup lookup) {
    if (!slicer.empty()) return lookup(slicer);
    const auto bambu = lookup("BambuStudio");
    return bambu && bambu == lookup("OrcaSlicer") ? bambu : std::nullopt;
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
    const auto mask = release_mask(slicer, version);
    if (!stem || !mask) return std::nullopt;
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
    const auto &classes = release_widths[entry->releases];
    std::optional<std::size_t> width;
    for (std::size_t i = 0; i < classes.size(); ++i) {
        if (!(mask & (1u << i))) continue;
        const auto candidate = width_classes[classes[i]][field - std::begin(device_keys)];
        if (!candidate || (width && *width != candidate)) return std::nullopt;
        width = candidate;
    }
    return width;
}

}  // namespace

View known_native_release(View slicer, View version) {
    const auto mask = release_mask(slicer, version);
    for (std::size_t i = 0; i < std::size(releases); ++i) {
        if (mask & (1u << i)) {
            // A shared format identifies the common schema, not an application patch.
            return mask == (1u << i) ? releases[i].version : releases[i].saved_format;
        }
    }
    return {};
}

bool shared_bambu_orca_format(View version) { return shared_release_mask(version) != 0; }

bool legacy_orca_printer_option(View key) {
    return std::binary_search(std::begin(orca_242_printer_keys), std::end(orca_242_printer_keys), key);
}

bool legacy_orca_slot_format(View version) {
    // Public Orca versions have three components; its saved formats have four.
    // Only a complete numeric version can establish that an archive predates
    // the independent slot axes. Future or unrecognized versions use consensus.
    if (version.empty() || version.back() == '.') return false;
    std::array<unsigned, 4> parts{};
    std::size_t count = 0;
    while (!version.empty()) {
        const auto part = version_component(version);
        if (part.empty() || count == parts.size()) return false;
        const auto end = part.data() + part.size();
        const auto parsed = std::from_chars(part.data(), end, parts[count++]);
        if (parsed.ec != std::errc{} || parsed.ptr != end) return false;
    }
    return (count == 3 && parts < std::array<unsigned, 4>{2, 4, 2, 0}) ||
           (count == 4 && parts < std::array<unsigned, 4>{2, 6, 0, 51});
}

bool known_native_slicer(View slicer) {
    return std::any_of(std::begin(releases), std::end(releases), [&](const Release &r) { return r.slicer == slicer; });
}

bool known_native_field(View key) {
    return lookup_name(fields, key) != nullptr;
}

NativeVectorEncoding native_vector_encoding(View key) {
    if (std::binary_search(std::begin(strings_slot_vectors), std::end(strings_slot_vectors), key))
        return NativeVectorEncoding::strings;
    if (std::binary_search(std::begin(comma_slot_vectors), std::end(comma_slot_vectors), key))
        return NativeVectorEncoding::comma;
    return NativeVectorEncoding::none;
}

NativeSlotDomain native_slot_domain(View slicer, View version, View key) {
    const auto release = release_mask(slicer, version);
    const auto *field = lookup_name(fields, key);
    if (!field) return NativeSlotDomain::unknown;
    const auto &masks = field_masks[field->masks];
    unsigned mask = 0;
    if (slicer.empty()) {
        mask = shared_release_mask(version);
        if (!mask) return NativeSlotDomain::unknown;
    } else if (release) {
        mask = release;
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
    if ((!release || (mask & (mask - 1))) && (slicer.empty() || slicer == "OrcaSlicer") &&
        ((masks.material | masks.variant | masks.device) & mask))
        return NativeSlotDomain::ambiguous;
    return NativeSlotDomain::unknown;
}

std::optional<std::size_t> native_device_width(View slicer, View version, View profile, View key) {
    const auto separator = profile.find(" @");
    const auto *stem = lookup_name(profile_stems, profile.substr(0, separator));
    const auto suffix = separator == View::npos ? View{} : profile.substr(separator + 2);
    if (separator != View::npos && suffix.empty()) return std::nullopt;
    return producer_width(slicer, [&](View producer) {
        return device_width(producer, version, key, stem, suffix, profile_suffixes, profile_entries);
    });
}

std::optional<std::size_t> native_device_id_width(View slicer, View version, View filament_id, View key,
                                                  View printer) {
    // Orca library profiles cross vendor boundaries. Its ID table is global.
    return producer_width(slicer, [&](View producer) {
        const auto *machine = lookup_name(filament_id_stems, producer == "OrcaSlicer" ? View{} : printer);
        return device_width(producer, version, key, machine, filament_id, filament_id_suffixes, filament_id_entries);
    });
}

}  // namespace fatcat::detail
