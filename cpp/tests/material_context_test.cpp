#include <iostream>
#include <stdexcept>

#include "../src/material_context.h"

namespace {
using json = nlohmann::json;

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

void check_contract_and_layouts() {
    const json snapshot = {
        {"array_rules", json::array({
            {{"keys", {"safe_temperature"}}, {"material_source_override", true},
             {"selection", "default_or_group"}, {"group_size", 1}},
            {{"keys", {"filament_machine_setting"}}, {"material_source_override", false},
             {"selection", "group"}, {"group_size", 1}}
        })},
        {"native_schema_defaults", {{"values", {{"safe_temperature", {"native default"}}}}}}
    };
    const auto original = snapshot;
    fatcat::detail::MaterialContext context(snapshot);
    require(context.is_material("safe_temperature"), "declared non-prefix field must be material");
    require(!context.is_material("filament_machine_setting"), "explicit target role must override legacy prefix");
    require(!context.is_material("filament_custom_extension"), "a prefix alone cannot declare a material axis");
    context.record_profile({{"safe_temperature", {"a", "b"}}}, "PLA");
    context.record_profile(json::object(), "TPU");
    require(snapshot == original, "runtime profile knowledge must not mutate target data");

    json project = {{"filament_settings_id", {"PLA", "TPU"}},
                    {"safe_temperature", {"a", "b", "native default"}}};
    auto layout = context.layout(project, "safe_temperature", 2);
    require(layout.group(project.at("safe_temperature"), 0) == json({"a", "b"}), "native group retained");
    require(layout.group(project.at("safe_temperature"), 1) == json({"native default"}), "omitted preset field uses schema boundary");

    project["safe_temperature"] = {"edited a", "edited b"};
    layout = context.layout(project, "safe_temperature", 2);
    require(layout.group(project.at("safe_temperature"), 1) == json({"edited b"}), "edited uniform source wins over catalog shape");
    project["safe_temperature"] = {"shared"};
    layout = context.layout(project, "safe_temperature", 2, true);
    require(layout.group(project.at("safe_temperature"), 1) == json({"shared"}), "singleton broadcasts only when requested");

    project["filament_settings_id"] = {"unknown", "TPU"};
    project["safe_temperature"] = {"a", "b", "c"};
    bool rejected = false;
    try {
        context.layout(project, "safe_temperature", 2);
    } catch (const fatcat::ProjectSettingsError &error) {
        rejected = std::string(error.what()).find("safe_temperature") != std::string::npos;
    }
    require(rejected, "unknown uneven groups must fail with the affected field");
}

void check_source_versions() {
    using fatcat::detail::MaterialContext;
    const json target = {
        {"target_contract", {{"slicer_id", "OrcaSlicer"}, {"application_version", "2.4.2"},
                             {"saved_project_format_version", "02.06.00.51"}}},
        {"package_dialect", {{"filament_snapshot", {{"array_rules", json::array()}}}}}
    };
    const auto materials = MaterialContext::for_target(target);
    const auto &dialect = materials.target();
    const json project = {{"version", "02.06.00.51"}};
    require(dialect.source(project, {}).version == "2.4.2", "Orca saved format must resolve without hints");
    require(dialect.source(project, {{"source_slicer", "FlashStudio"}}).version == "1.7.23",
            "a foreign source uses its own registration for the same saved format");
    require(dialect.source(project, {{"source_version", "2.2.4"}}).version == "2.2.4",
            "an explicit legacy producer outranks the saved format");
    require(dialect.source({{"version", "unindexed"}}, {}).version == "unindexed",
            "an unrecognized version must not acquire the selected release");
    using fatcat::detail::known_native_release;
    using fatcat::detail::native_slot_domain;
    using Domain = fatcat::detail::NativeSlotDomain;
    const json shared = {{"version", "02.08.01.55"}};
    require(known_native_release("OrcaSlicer", "02.08.01.55") == "02.08.01.55" &&
            known_native_release("BambuStudio", "2.8.1.55") == "02.08.01.55" &&
            dialect.source(shared, {{"source_slicer", "OrcaSlicer"}}).version == "02.08.01.55" &&
            dialect.source(shared, {{"source_slicer", "OrcaSlicer"}, {"source_version", "2.5.3"}}).version == "2.5.3" &&
            dialect.source(shared, {}).slicer.empty() && dialect.source(shared, {}).version == "02.08.01.55",
            "a shared Orca format retains its identity until the application release is supplied");
    require(native_slot_domain("", "2.8.1.55", "filament_bridge_speed") == Domain::ambiguous &&
            native_slot_domain("", "2.8.1.55", "additional_cooling_fan_speed") == Domain::ambiguous &&
            native_slot_domain("", "2.8.1.55", "nozzle_temperature") == Domain::variant,
            "headless projects must use the two exact releases' shared axes");
    using fatcat::detail::native_device_width;
    const auto drying = "filament_dev_ams_drying_temperature";
    require(native_device_width("", "02.08.01.55", "Bambu PLA Basic @BBL P1S 0.4 nozzle", drying) == 4 &&
            native_device_width("BambuStudio", "02.08.01.55", "Bambu ABS @base", drying) == 4 &&
            !native_device_width("", "02.08.01.55", "Bambu ABS @base", drying),
            "headless device widths must be proven in both catalogs");
    require(native_slot_domain("OrcaSlicer", "2.5.1", "additional_cooling_fan_speed") == Domain::variant &&
            native_slot_domain("OrcaSlicer", "2.4.2", "additional_cooling_fan_speed") == Domain::material,
            "each Orca release must use its own cooling fan axis");
    require(native_slot_domain("OrcaSlicer", "2.5.1", "filament_dev_ams_drying_temperature") == Domain::device,
            "Orca 2.5.1 declares independent device vectors");
    require(known_native_release("OrcaSlicer", "2.5.2").empty() &&
            native_slot_domain("OrcaSlicer", "2.5.2", "filament_settings_id") == Domain::material &&
            native_slot_domain("OrcaSlicer", "2.5.2", "nozzle_temperature") == Domain::variant &&
            native_slot_domain("OrcaSlicer", "2.5.2", "nozzle_diameter") == Domain::fixed &&
            native_slot_domain("OrcaSlicer", "2.5.2", "initial_layer_fan_speed") == Domain::ambiguous &&
            native_slot_domain("OrcaSlicer", "2.5.2", "additional_cooling_fan_speed") == Domain::ambiguous &&
            native_slot_domain("OrcaSlicer", "2.5.2", "synthetic_extension") == Domain::unknown,
            "an unindexed Orca patch must use only consistent source roles");
}
}  // namespace

int main() {
    try {
        check_contract_and_layouts();
        check_source_versions();
        std::cout << "PASS material contracts, native/default/uniform/broadcast boundaries\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
