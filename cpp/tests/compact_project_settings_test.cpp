#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "fatcat/project_settings.h"

namespace {
using json = nlohmann::json;

json read_json(const std::string &path) {
    std::ifstream stream(std::string(FATCAT_TEST_REPOSITORY_ROOT) + "/" + path);
    if (!stream) {
        throw std::runtime_error("cannot read fixture " + path);
    }
    return json::parse(stream);
}

json device(const std::string &slicer, const std::string &machine,
            const std::string &nozzle = "nozzle:0.4mm") {
    const std::string version = slicer == "BambuStudio" ? "02.09.02.62" : "2.5.3";
    const std::string target_name = slicer == "BambuStudio"
        ? "bambu-studio-02.09.02.62.json" : "orca-slicer-2.5.3.json";
    const auto target = read_json(
        "compatibility/current-src/translations/targets/" + target_name);
    const auto binding = std::find_if(
        target.at("machine_bindings").begin(), target.at("machine_bindings").end(),
        [&](const json &candidate) {
            return candidate.at("machine_uid") == machine &&
                   candidate.at("nozzle_uid") == nozzle;
        });
    if (binding == target.at("machine_bindings").end()) {
        throw std::runtime_error("missing public target machine binding");
    }

    const std::size_t count = nozzle == "nozzle:0.2mm" &&
                                      machine == "bambu-lab:p1s"
                                  ? 9
                                  : 8;
    const std::size_t group_width = machine == "bambu-lab:p1s" ? 2 : 1;
    json project = {
        {"printer_settings_id", binding->at("source_profile_name")},
        {"printer_model", binding->at("printer_model")},
        {"printer_variant", binding->at("printer_variant")},
        {"nozzle_diameter", binding->at("nozzle_diameter")},
        {"printable_area", binding->at("printable_area")},
        {"printable_height", binding->at("printable_height")},
        {"print_settings_id", "Synthetic Standard Process"},
        {"version", version},
        {"default_filament_profile", json::array({"Synthetic default", "keep-extra"})},
        {"filament_settings_id", json::array()},
        {"filament_type", json::array()},
        {"filament_vendor", json::array()},
        {"filament_colour", json::array()},
        {"filament_multi_colour", json::array()},
        {"filament_flow_ratio", json::array()},
        {"filament_max_volumetric_speed", json::array()},
        {"nozzle_temperature", json::array()},
        {"nozzle_temperature_initial_layer", json::array()},
        {"flush_volumes_vector", json::array()},
        {"flush_volumes_matrix", json::array()},
        {"filament_self_index", json::array()},
        {"filament_extruder_variant", json::array()},
        {"different_settings_to_system", json::array({"synthetic-process"})},
    };
    for (std::size_t slot = 0; slot < count; ++slot) {
        const bool petg = nozzle == "nozzle:0.2mm" &&
                          machine == "bambu-lab:p1s" && slot == 0;
        const std::string profile = machine == "bambu-lab:a1" &&
                                            nozzle == "nozzle:0.2mm" && slot == 0
                                        ? "Bambu PLA Basic @BBL A1"
                                        : "Synthetic " + std::string(petg ? "PETG" : "PLA") +
                                              " slot " + std::to_string(slot);
        project["filament_settings_id"].push_back(profile);
        project["filament_type"].push_back(petg ? "PETG" : "PLA");
        project["filament_vendor"].push_back("Synthetic Vendor");
        project["filament_colour"].push_back("#AABBCC");
        project["filament_multi_colour"].push_back("#AABBCC");
        for (std::size_t variant = 0; variant < group_width; ++variant) {
            const std::string flow = petg ? "0.95" : "0.98";
            project["filament_flow_ratio"].push_back(flow);
            project["filament_max_volumetric_speed"].push_back(petg ? "1" : "2");
            project["nozzle_temperature"].push_back(petg ? "250" : "220");
            project["nozzle_temperature_initial_layer"].push_back(petg ? "255" : "225");
            project["filament_self_index"].push_back(std::to_string(slot + 1));
            project["filament_extruder_variant"].push_back("0");
            project["flush_volumes_vector"].push_back("flush-" + std::to_string(slot * group_width + variant));
        }
        project["different_settings_to_system"].push_back("");
    }
    project["different_settings_to_system"].push_back("synthetic-machine-tail");
    const std::size_t matrix_cell_width = machine == "bambu-lab:p1s" ? 2 : 1;
    for (std::size_t pair = 0; pair < count * count; ++pair) {
        for (std::size_t variant = 0; variant < matrix_cell_width; ++variant) {
            project["flush_volumes_matrix"].push_back(
                "matrix-" + std::to_string(pair * matrix_cell_width + variant));
        }
    }
    return {
        {"slicer_id", slicer},
        {"application_version", version},
        {"machine_uid", machine},
        {"nozzle_uid", nozzle},
        {"base_project", std::move(project)},
    };
}

json sequence(std::size_t count, const std::string &prefix) {
    json values = json::array();
    for (std::size_t i = 0; i < count; ++i) {
        values.push_back(prefix + std::to_string(i));
    }
    return values;
}

json repeated(std::size_t count, const json &value) {
    json values = json::array();
    for (std::size_t i = 0; i < count; ++i) {
        values.push_back(value);
    }
    return values;
}

json selection(const json &item, std::size_t count, std::size_t default_source = 1) {
    return {
        {"slicer_id", item.at("slicer_id")},
        {"application_version", item.at("application_version")},
        {"machine_uid", item.at("machine_uid")},
        {"nozzle_uid", item.at("nozzle_uid")},
        {"build_plate_uid", "plate:textured-pei"},
        {"material_mode", "preserve_template"},
        {"filament_slot_mode", "compact"},
        {"default_filament_source_slot", default_source},
        {"filament_colour", repeated(count, "#AABBCC")},
        {"filament_multi_colour", repeated(count, "#001122")},
    };
}

json compose(const json &source, const json &request) {
    const std::string filename = request.at("slicer_id") == "BambuStudio"
        ? "bambu-studio-02.09.02.62.json" : "orca-slicer-2.5.3.json";
    const auto output = fatcat::compose_project_settings(
        source.dump(), request.dump(),
        read_json("compatibility/current-src/translations/canonical.json").dump(),
        read_json("compatibility/current-src/translations/targets/" + filename).dump());
    return json::parse(json::parse(output).at("project_settings_json").get<std::string>());
}

void expect(bool condition, const std::string &message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

template <typename Function>
void expect_error(Function &&function, const std::string &needle) {
    try {
        function();
    } catch (const fatcat::ProjectSettingsError &error) {
        expect(std::string(error.what()).find(needle) != std::string::npos,
               std::string("wrong rejection: ") + error.what());
        return;
    }
    throw std::runtime_error("missing rejection for " + needle);
}

json source_for(const json &item) {
    json source = item.at("base_project");
    source["curr_bed_type"] = "Textured PEI Plate";
    return source;
}

void default_arrays_keep_current_full_count_but_repeat_default_when_reduced() {
    const json item = device("BambuStudio", "bambu-lab:a1-mini");
    json source = source_for(item);
    source["filament_settings_id"] = sequence(8, "profile-");
    source["nozzle_temperature"] = sequence(8, "temp-");
    source["filament_flow_ratio"] = sequence(8, "flow-");
    source["filament_custom_unknown"] = sequence(8, "unknown-");
    source["unknown_double"] = sequence(16, "unknown-");
    source["unknown_square"] = sequence(64, "unknown-");
    source["retraction_distances_when_cut"] = sequence(8, "tool-");
    for (const std::size_t count : {1, 2, 6, 8}) {
        const auto request = selection(item, count);
        const auto out = compose(source, request);
        expect(out.at("filament_settings_id") == (count == 8 ? source.at("filament_settings_id") : repeated(count, "profile-1")),
               "compact ordinary identities must use the explicit default, except already-M arrays");
        expect(out.at("nozzle_temperature") == (count == 8 ? source.at("nozzle_temperature") : repeated(count, "temp-1")),
               "ordinary temperatures must not take the first M entries");
        expect(out.at("filament_flow_ratio") == (count == 8 ? source.at("filament_flow_ratio") : repeated(count, "flow-1")),
               "single-variant flow follows ordinary default semantics");
        expect(out.at("filament_colour") == request.at("filament_colour") &&
                   out.at("filament_multi_colour") == request.at("filament_multi_colour"),
               "compact main and multi colours must remain independent requested values");
        for (const auto *key : {"filament_custom_unknown", "unknown_double", "unknown_square",
                                "retraction_distances_when_cut", "printer_settings_id", "print_settings_id"}) {
            expect(out.at(key) == source.at(key), std::string("compact inferred ownership for ") + key);
        }
        expect(out.at("different_settings_to_system").size() == count + 2,
               "compact difference count must follow M, not the source N");
        expect(out.at("default_filament_profile") == source.at("default_filament_profile"),
               "default source must not implicitly change the machine default profile");
    }
}

void hardware_groups_and_temperatures_have_different_source_selection() {
    for (const auto *slicer : {"BambuStudio", "OrcaSlicer"}) {
        for (const auto *machine : {"bambu-lab:a1-mini", "bambu-lab:a1", "bambu-lab:p1s"}) {
            const json item = device(slicer, machine);
            json source = source_for(item);
            source["filament_flow_ratio"] = sequence(16, "flow-");
            source["nozzle_temperature"] = sequence(16, "temp-");
            source["nozzle_temperature_initial_layer"] = sequence(16, "initial-");
            source["flush_volumes_vector"] = sequence(16, "flush-");
            const bool p1s = std::string(machine) == "bambu-lab:p1s";
            const bool first_flow = std::string(slicer) == "OrcaSlicer" && !p1s;
            for (const std::size_t count : {1, 2, 6, 8}) {
                const auto out = compose(source, selection(item, count));
                json flow = json::array(), temperature = json::array(), flush = json::array();
                for (std::size_t i = 0; i < count; ++i) {
                    flow.push_back("flow-" + std::to_string(2 * i));
                    flush.push_back("flush-" + std::to_string(2 * i));
                    temperature.push_back("temp-2");
                    if (!first_flow) {
                        flow.push_back("flow-" + std::to_string(2 * i + 1));
                        flush.push_back("flush-" + std::to_string(2 * i + 1));
                    }
                    if (p1s) {
                        temperature.push_back("temp-3");
                    }
                }
                expect(out.at("filament_flow_ratio") == flow, "known flow groups lost their slot or variant");
                expect(out.at("flush_volumes_vector") == flush, "known flush groups lost their slot or variant");
                expect(out.at("nozzle_temperature") == temperature,
                       "temperatures must repeat the default-source values with the declared hardware variants");
            }
        }
    }
}

void two_nozzle_matrix_planes_project_top_left_rows_and_columns() {
    const json item = device("BambuStudio", "bambu-lab:p1s");
    json source = source_for(item);
    source["filament_dev_ams_drying_temperature"] = sequence(32, "dry-");
    source["filament_dev_ams_drying_time"] = sequence(32, "time-");
    source["filament_dev_ams_drying_ams_limitations"] = sequence(16, "limit-");
    source["flush_volumes_matrix"] = sequence(128, "matrix-");
    const auto out = compose(source, selection(item, 2));
    expect(out.at("filament_dev_ams_drying_temperature") == sequence(8, "dry-") &&
               out.at("filament_dev_ams_drying_time") == sequence(8, "time-") &&
               out.at("filament_dev_ams_drying_ams_limitations") == sequence(4, "limit-"),
           "AMS drying K4/K2 groups must retain complete first-M groups");
    expect(out.at("flush_volumes_matrix") == json::array({
               "matrix-0", "matrix-1", "matrix-8", "matrix-9",
               "matrix-64", "matrix-65", "matrix-72", "matrix-73"}),
           "each nozzle plane must project its top-left row-major matrix independently");
}

void two_nozzle_matrix_planes_project_through_merge_entrypoint() {
    const json item = device("BambuStudio", "bambu-lab:p1s");
    json source = source_for(item);
    source["flush_volumes_matrix"] = sequence(128, "matrix-");
    const json request = {
        {"slicer_id", item.at("slicer_id")},
        {"application_version", item.at("application_version")},
        {"machine_uid", item.at("machine_uid")},
        {"nozzle_uid", item.at("nozzle_uid")},
        {"build_plate_uid", "plate:textured-pei"},
        {"material_mode", "preserve_template"},
        {"merge_sources", json::array({{
             {"source_id", "synthetic-source"},
             {"slots", json::array({
                  {{"source_slot_id", 10}, {"slot_name", "First"},
                   {"material_id", "material:first"}, {"preview_color", "#AA0000"}},
                  {{"source_slot_id", 20}, {"slot_name", "Second"},
                   {"material_id", "material:second"}, {"preview_color", "#0000AA"}},
              })},
         }})},
    };
    const auto out = compose(source, request);
    expect(out.at("flush_volumes_matrix") == json::array({
               "matrix-0", "matrix-1", "matrix-8", "matrix-9",
               "matrix-64", "matrix-65", "matrix-72", "matrix-73"}),
           "merged source composition must preserve row-major nozzle planes");
}

void custom_variant_and_device_groups_follow_the_same_selected_materials() {
    const json item = device("BambuStudio", "bambu-lab:h2c");
    json source = {
        {"version", "02.09.02.62"}, {"printer_model", "Bambu Lab H2C"},
        {"nozzle_diameter", {"0.4", "0.4"}}, {"curr_bed_type", "Textured PEI Plate"},
        {"filament_settings_id", {"Custom A", "Custom B", "Custom C"}},
        {"filament_type", {"PLA", "PLA", "PETG"}},
        {"filament_colour", {"#001122", "#334455", "#667788"}},
        {"filament_self_index", {"1", "2", "2", "2", "3", "3"}},
        {"filament_extruder_variant", {"Direct Drive Standard", "Direct Drive Standard",
                                       "Direct Drive High Flow", "Direct Drive E3D High Flow",
                                       "Direct Drive Standard", "Direct Drive High Flow"}},
        {"nozzle_temperature", {"207", "211", "212", "213", "221", "222"}},
        {"filament_dev_ams_drying_temperature", {"30", "45", "46", "47", "48", "50", "51"}},
        {"filament_dev_value_count", {"filament_dev_ams_drying_temperature:1,4,2"}},
        {"filament_retract_length_toolchange", {"nil", "nil", "nil"}},
        {"printer_extruder_id", {"1", "1", "1", "2", "2"}},
        {"flush_volumes_vector", {"80", "90", "100", "110", "120", "130"}},
        {"flush_volumes_matrix", {"0", "101", "102", "110", "0", "112", "120", "121", "0",
                                  "0", "201", "202", "210", "0", "212", "220", "221", "0"}},
        {"inherits_group", {"process", "base-a", "base-b", "base-c", "printer"}},
        {"different_settings_to_system", {"layer_height", "", "", "", "nozzle_diameter"}},
    };
    json request = selection(item, 2, 0);
    request["filament_source_slots"] = {1, 0};
    request["filament_colour"] = request["filament_multi_colour"] = {"#334455", "#001122"};
    request["source_materials"] = {
        {{"name", "B"}, {"colour", "#334455"}},
        {{"name", "A"}, {"colour", "#001122"}},
    };
    request["preserve_source_material_settings"] = true;
    for (const auto *mode : {"preserve_source", "target_binding"}) {
        request["hardware_mode"] = mode;
        const auto out = compose(source, request);
        expect(out.at("filament_self_index") == json::array({"1", "1", "1", "2"}) &&
               out.at("nozzle_temperature") == json::array({"211", "212", "213", "207"}),
               std::string(mode) + " lost the selected material's full variant group");
        expect(out.at("filament_dev_ams_drying_temperature") == json::array({"45", "46", "47", "48", "30"}) &&
               out.at("filament_dev_value_count") == json::array({"filament_dev_ams_drying_temperature:4,1"}),
               std::string(mode) + " failed to rewrite the device field and its width directory together");
        expect(out.at("filament_retract_length_toolchange") == json::array({"nil", "nil"}) &&
               out.at("printer_extruder_id") == source.at("printer_extruder_id"),
               std::string(mode) + " mixed nullable slot values or physical extruders with variant rows");
        expect(out.at("flush_volumes_matrix") == json::array({"0", "110", "101", "0", "0", "210", "201", "0"}),
               std::string(mode) + " failed to project both axes in both nozzle planes");
    }
    source["filament_dev_value_count"] = {"filament_dev_ams_drying_temperature:1,0,2"};
    try {
        compose(source, request);
    } catch (const fatcat::ProjectSettingsError &error) {
        expect(!error.diagnostic_json().empty(), "invalid device widths need a structured diagnostic");
        const auto detail = json::parse(error.diagnostic_json());
        expect(detail.at("kind") == "template_layout_error" && detail.at("source_slots") == 3 &&
               detail.at("target_slots") == 2 && detail.at("source_version") == source.at("version"),
               "the C++ diagnostic must distinguish source and target layouts");
        return;
    }
    throw std::runtime_error("a zero width in a device directory was accepted");
}

void material_sources_copy_whole_groups_and_preserve_unselected_tail() {
    for (const auto *slicer : {"BambuStudio", "OrcaSlicer"}) {
        const json item = device(slicer, "bambu-lab:p1s");
        json source = source_for(item);
        source["filament_settings_id"] = sequence(8, "profile-");
        source["filament_flow_ratio"] = sequence(16, "flow-");
        source["nozzle_temperature"] = sequence(16, "temp-");
        source["flush_volumes_vector"] = sequence(16, "flush-");
        source["default_filament_profile"] = json::array({"existing-default", "keep-extra"});
        json request = selection(item, 2);
        request["filament_source_slots"] = json::array({7, nullptr});
        auto out = compose(source, request);
        expect(out.at("filament_settings_id") == json::array({"profile-7", "profile-1"}) &&
                   out.at("filament_flow_ratio") == json::array({"flow-14", "flow-15", "flow-2", "flow-3"}) &&
                   out.at("nozzle_temperature") == json::array({"temp-14", "temp-15", "temp-2", "temp-3"}),
               "material choice must use the whole selected source group");
        expect(out.at("flush_volumes_vector") == sequence(4, "flush-"),
               "material choice must not remap a flushing vector");
        expect(out.at("default_filament_profile") == json::array({"profile-7", "keep-extra"}),
               "the first explicit material source must supply its actual profile identity");
        request["filament_slot_mode"] = "preserve";
        request.erase("default_filament_source_slot");
        out = compose(source, request);
        json expected_ids = source.at("filament_settings_id");
        expected_ids[0] = "profile-7";
        json expected_flow = source.at("filament_flow_ratio");
        expected_flow[0] = "flow-14";
        expected_flow[1] = "flow-15";
        expect(out.at("filament_settings_id") == expected_ids && out.at("filament_flow_ratio") == expected_flow,
               "preserve material choice must retain every unselected source slot and variant");
        expect(out.at("different_settings_to_system").size() == 10, "preserve source choice dropped a tail");
    }
}

void mixed_nine_slot_source_preserves_or_explicitly_rebuilds_materials() {
    const json item = device("BambuStudio", "bambu-lab:p1s", "nozzle:0.2mm");
    const json source = source_for(item);
    expect(source.at("filament_type").at(0) == "PETG", "mixed fixture lost its actual PETG source");
    for (const std::size_t count : {1, 2, 6, 8, 9}) {
        json request = selection(item, count);
        const auto out = compose(source, request);
        expect(out.at("filament_type") == (count == 9 ? source.at("filament_type") : repeated(count, "PLA")),
               "compact must not guess the default from source slot zero");
        expect(out.at("filament_settings_id") == (count == 9 ? source.at("filament_settings_id") : repeated(count, source.at("filament_settings_id").at(1))),
               "compact must preserve exact material preset identities");
        request["material_mode"] = "target_native_preset";
        request["material_uid"] = "material:pla";
        expect(compose(source, request).at("filament_type") == repeated(count, "PLA"),
               "explicit native PLA selection must rebuild even a mixed PETG source");
    }
    json request = selection(item, 2);
    request["filament_source_slots"] = json::array({nullptr, 0});
    const auto out = compose(source, request);
    expect(out.at("filament_type") == json::array({"PLA", "PETG"}), "actual PETG source was not adopted");
    expect(out.at("default_filament_profile").at(0) == source.at("filament_settings_id").at(0),
           "default profile must use the actual PETG source, without profile-name fabrication");
}

void difference_rows_follow_each_field_and_keep_the_actual_machine_tail() {
    const json item = device("BambuStudio", "bambu-lab:p1s");
    json source = source_for(item);
    source["filament_flow_ratio"] = sequence(16, "flow-");
    source["nozzle_temperature"] = sequence(16, "temp-");
    source["filament_density"] = sequence(8, "density-");
    source["different_settings_to_system"] = json::array({
        "process-existing", "nozzle_temperature;filament_flow_ratio;unknown0",
        "filament_density;unknown1", "removed2", "removed3", "removed4",
        "removed5", "removed6", "removed7", "machine-existing"});
    json request = selection(item, 2);
    request["layer_height"] = "0.16";
    request["prime_tower_width"] = "35";
    const auto out = compose(source, request);
    const auto &diff = out.at("different_settings_to_system");
    expect(diff.size() == 4 && diff.at(3) == "machine-existing", "removed material row masqueraded as machine tail");
    expect(diff.at(1) == "filament_density;filament_flow_ratio;filament_multi_colour;unknown0;unknown1" &&
               diff.at(2) == "filament_density;filament_multi_colour;unknown1",
           "material registration must follow actual field sources and identity differences: " +
               diff.at(1).dump() + ", " + diff.at(2).dump());
    const auto process = diff.at(0).get<std::string>();
    for (const auto *key : {"process-existing", "layer_height", "prime_tower_width", "filament_colour", "filament_flow_ratio", "flush_volumes_matrix"}) {
        expect(process.find(key) != std::string::npos, std::string("missing changed field registration: ") + key);
    }
    expect(process.find("machine-existing") == std::string::npos, "machine settings were frozen into the process entry");
}

void cut_retraction_is_an_explicit_policy_and_preserves_tool_count() {
    const json item = device("OrcaSlicer", "bambu-lab:p1s");
    json source = source_for(item);
    source["filament_long_retractions_when_cut"] = sequence(16, "cut-");
    source["filament_retraction_distances_when_cut"] = sequence(16, "distance-");
    source["long_retractions_when_cut"] = json::array({"1", "1"});
    source["retraction_distances_when_cut"] = json::array({"18", "19"});
    json request = selection(item, 2);
    const auto untouched = compose(source, request);
    expect(untouched.at("filament_long_retractions_when_cut") == sequence(4, "cut-") &&
               untouched.at("long_retractions_when_cut") == source.at("long_retractions_when_cut"),
           "cut policy must not be forced for other callers");
    request["disable_cut_retraction"] = true;
    const auto out = compose(source, request);
    expect(out.at("filament_long_retractions_when_cut") == json::array({"nil", "nil"}) &&
               out.at("filament_retraction_distances_when_cut") == json::array({"nil", "nil"}),
           "explicit cut policy must write M nil entries");
    expect(out.at("long_retractions_when_cut") == json::array({"0", "0"}) &&
               out.at("retraction_distances_when_cut") == source.at("retraction_distances_when_cut"),
           "cut policy must preserve tool count and other machine retraction settings");
    source.erase("filament_long_retractions_when_cut");
    expect(!compose(source, request).contains("filament_long_retractions_when_cut"),
           "cut policy must not invent missing override fields");
}

void expanded_material_archive_palette_uses_default_groups_without_inventing_matrix() {
    const json item = device("BambuStudio", "bambu-lab:p1s");
    json source = source_for(item);
    source["filament_settings_id"] = sequence(8, "profile-");
    source["filament_flow_ratio"] = sequence(16, "flow-");
    source["nozzle_temperature"] = sequence(16, "temp-");
    source["filament_dev_ams_drying_temperature"] = sequence(32, "dry-");
    source["flush_volumes_matrix"] = sequence(64, "matrix-");
    source["different_settings_to_system"] = json::array({
        "process-existing", "unused-zero", "filament_flow_ratio;source-default", "unused-two",
        "unused-three", "unused-four", "unused-five", "unused-six", "unused-seven", "machine-existing"});
    json request = selection(item, 10);
    request["filament_source_slots"] = repeated(10, nullptr);
    request["filament_source_slots"][9] = 0;
    const auto out = compose(source, request);
    json expected_flow = json::array(), expected_temp = json::array(), expected_dry = json::array();
    for (std::size_t slot = 0; slot < 10; ++slot) {
        const std::size_t from = slot == 9 ? 0 : 1;
        expected_flow.push_back("flow-" + std::to_string(2 * from));
        expected_flow.push_back("flow-" + std::to_string(2 * from + 1));
        expected_temp.push_back("temp-" + std::to_string(2 * from));
        expected_temp.push_back("temp-" + std::to_string(2 * from + 1));
        for (std::size_t variant = 0; variant < 4; ++variant) {
            expected_dry.push_back("dry-" + std::to_string(4 * from + variant));
        }
    }
    expect(out.at("filament_flow_ratio") == expected_flow && out.at("nozzle_temperature") == expected_temp &&
               out.at("filament_dev_ams_drying_temperature") == expected_dry,
           "M>N must repeat the actual default source groups and honor explicit source choices");
    expect(out.at("filament_settings_id").size() == 10 && out.at("filament_settings_id").at(8) == "profile-1" &&
               out.at("filament_settings_id").at(9) == "profile-0", "expanded identities have wrong sources");
    expect(out.at("flush_volumes_matrix") == source.at("flush_volumes_matrix"),
           "M>N must keep the legacy source matrix rather than invent values");
    const auto &diff = out.at("different_settings_to_system");
    expect(diff.size() == 12 && diff.at(11) == "default_filament_profile;machine-existing",
           "expanded layout must retain the actual machine entry and register its requested default-profile change");
    expect(diff.at(9).get<std::string>().find("filament_flow_ratio") != std::string::npos &&
               diff.at(9).get<std::string>().find("source-default") != std::string::npos,
           "new material slots must carry their actual default-source registrations");
}

void preserve_material_selection_retains_unselected_difference_entries_exactly() {
    const json item = device("OrcaSlicer", "bambu-lab:p1s");
    json source = source_for(item);
    source["different_settings_to_system"] = json::array({
        "existing_process", "filament_density", "source-one", "filament_colour;untouched2",
        "filament_multi_colour;untouched3", "flush_volumes_vector;untouched4",
        "filament_colour;nozzle_temperature;untouched5", "untouched6", "untouched7", "machine-tail"});
    json request = selection(item, 2);
    request["filament_slot_mode"] = "preserve";
    request.erase("default_filament_source_slot");
    request["filament_source_slots"] = json::array({1, nullptr});
    const auto out = compose(source, request);
    for (std::size_t index = 3; index < 9; ++index) {
        expect(out.at("different_settings_to_system").at(index) == source.at("different_settings_to_system").at(index),
               "preserve material selection changed difference entry " + std::to_string(index) + ": " +
                   out.at("different_settings_to_system").at(index).dump() + " != " +
                   source.at("different_settings_to_system").at(index).dump());
    }
    expect(out.at("different_settings_to_system").at(9) ==
               "default_filament_profile;machine-tail",
           "the machine tail must be retained when the selected default profile identity changes");
}

void expanded_m16_palette_does_not_reinterpret_two_source_variants_as_slots() {
    for (const auto *slicer : {"BambuStudio", "OrcaSlicer"}) {
        const json item = device(slicer, "bambu-lab:p1s");
        json source = source_for(item);
        source["nozzle_temperature"] = sequence(16, "temp-");
        source["nozzle_temperature_initial_layer"] = sequence(16, "initial-");
        source["filament_flow_ratio"] = sequence(16, "flow-");
        json request = selection(item, 16);
        request["filament_source_slots"] = repeated(16, nullptr);
        request["filament_source_slots"][15] = 7;
        const auto out = compose(source, request);
        for (const auto &[key, prefix] : std::vector<std::pair<std::string, std::string>>{
                 {"nozzle_temperature", "temp-"}, {"nozzle_temperature_initial_layer", "initial-"},
                 {"filament_flow_ratio", "flow-"}}) {
            json expected = json::array();
            for (std::size_t slot = 0; slot < 16; ++slot) {
                const auto from = slot == 15 ? 7 : 1;
                expected.push_back(prefix + std::to_string(from * 2));
                expected.push_back(prefix + std::to_string(from * 2 + 1));
            }
            expect(out.at(key) == expected,
                   "M=2N must repeat actual source groups instead of treating two variants as sixteen source slots: " + key);
        }
        expect(out.at("filament_settings_id").size() == 16 &&
                   out.at("different_settings_to_system").size() == 18,
               "M16 expansion must produce sixteen materials and the corresponding difference layout");
        expect(out.at("flush_volumes_matrix") == source.at("flush_volumes_matrix"),
               "M16 expansion must retain the original matrix");
    }
}

void expanded_m32_palette_does_not_reinterpret_four_source_variants_as_slots() {
    const json item = device("BambuStudio", "bambu-lab:a1-mini");
    json source = source_for(item);
    source["filament_dev_ams_drying_temperature"] = sequence(32, "dry-");
    source["filament_dev_ams_drying_time"] = sequence(32, "time-");
    const auto out = compose(source, selection(item, 32, 2));
    for (const auto &[key, prefix] : std::vector<std::pair<std::string, std::string>>{
             {"filament_dev_ams_drying_temperature", "dry-"}, {"filament_dev_ams_drying_time", "time-"}}) {
        json expected = json::array();
        for (std::size_t slot = 0; slot < 32; ++slot) {
            for (std::size_t variant = 0; variant < 4; ++variant) {
                expected.push_back(prefix + std::to_string(8 + variant));
            }
        }
        expect(out.at(key) == expected,
               "M=4N must repeat the selected source's four drying values for every output slot: " + key);
    }
    expect(out.at("filament_settings_id").size() == 32 &&
               out.at("different_settings_to_system").size() == 34,
           "M32 expansion must preserve material and difference counts");
    expect(out.at("flush_volumes_matrix") == source.at("flush_volumes_matrix"),
           "M32 expansion must retain the original matrix");
}

void unchanged_compact_colours_keep_their_original_material_registrations() {
    const json item = device("BambuStudio", "bambu-lab:a1-mini");
    json source = source_for(item);
    source["different_settings_to_system"] = json::array({
        "existing_process", "filament_colour;filament_multi_colour;unknown0", "unknown1",
        "unknown2", "unknown3", "unknown4", "unknown5", "unknown6", "unknown7", "actual_machine_tail"});
    json request = selection(item, 8);
    request["filament_colour"] = source.at("filament_colour");
    request["filament_multi_colour"] = source.at("filament_multi_colour");
    for (const bool request_multi : {true, false}) {
        if (!request_multi) {
            request.erase("filament_multi_colour");
        }
        const auto out = compose(source, request);
        expect(out.at("filament_colour") == source.at("filament_colour") &&
                   out.at("filament_multi_colour") == source.at("filament_multi_colour"),
               "an unchanged compact colour request must retain its values");
        for (std::size_t entry = 1; entry < 10; ++entry) {
            expect(out.at("different_settings_to_system").at(entry) == source.at("different_settings_to_system").at(entry),
                   "unchanged colours must retain source material overrides and the actual tail");
        }
    }
}

void native_material_compaction_still_obeys_the_explicit_final_cut_policy() {
    for (const auto *slicer : {"BambuStudio", "OrcaSlicer"}) {
        const json item = device(slicer, "bambu-lab:p1s");
        json source = source_for(item);
        expect(source.at("filament_type") == repeated(8, "PLA"), "native compact fixture must contain actual PLA sources");
        source["long_retractions_when_cut"] = json::array({"1", "1"});
        json request = selection(item, 2);
        request["material_mode"] = "target_native_preset";
        request["material_uid"] = "material:pla";
        request["disable_cut_retraction"] = true;
        const auto out = compose(source, request);
        expect(out.at("filament_long_retractions_when_cut") == json::array({"nil", "nil"}) &&
                   out.at("filament_retraction_distances_when_cut") == json::array({"nil", "nil"}),
               "native material application must not undo the caller's explicit compact cut policy");
        expect(out.at("long_retractions_when_cut") == json::array({"0", "0"}),
               "native cut policy must preserve the machine tool count while disabling cut retraction");
        const auto &diff = out.at("different_settings_to_system");
        expect(diff.size() == 4, "native compact difference entries must follow the final slot count");
        for (std::size_t slot = 1; slot <= 2; ++slot) {
            const auto entry = diff.at(slot).get<std::string>();
            expect(entry.find("filament_long_retractions_when_cut") != std::string::npos &&
                       entry.find("filament_retraction_distances_when_cut") != std::string::npos,
                   "native difference cleanup must retain the final explicit cut overrides");
        }
        expect(diff.at(3).get<std::string>().find("long_retractions_when_cut") != std::string::npos,
               "native cut policy must register the actual machine override");
    }
}

void flush_pairs_and_material_variants_track_their_respective_sources() {
    const json item = device("OrcaSlicer", "bambu-lab:p1s");
    json source = source_for(item);
    source["different_settings_to_system"] = json::array({
        "process-existing", "flush_volumes_vector;long_retractions_when_ec;unknown0",
        "filament_density;unknown1", "unused2", "unused3", "unused4", "unused5", "unused6",
        "nozzle_temperature;filament_flow_ratio;unknown7", "actual_machine_tail"});
    source["long_retractions_when_ec"] = sequence(16, "retraction-");
    json request = selection(item, 2);
    request["filament_source_slots"] = json::array({7, nullptr});
    request["filament_colour"] = repeated(2, "#123456");
    const auto out = compose(source, request);
    expect(out.at("different_settings_to_system").at(1) ==
               "filament_colour;filament_flow_ratio;filament_multi_colour;flush_volumes_vector;nozzle_temperature;unknown0;unknown7",
           "slot 0 retains its flush marker and uses the retraction marker from selected material 7: " +
               out.at("different_settings_to_system").at(1).dump());
    expect(out.at("flush_volumes_vector") == json::array({source.at("flush_volumes_vector").at(0), source.at("flush_volumes_vector").at(1),
                                                           source.at("flush_volumes_vector").at(2), source.at("flush_volumes_vector").at(3)}),
           "routing source tracking must not change its actual values");
    expect(out.at("long_retractions_when_ec") == json({"retraction-14", "retraction-15", "retraction-2", "retraction-3"}),
           "both retraction variants must follow their selected materials");
}

void explicit_default_material_identity_follows_the_final_material_mode() {
    for (const auto *slicer : {"BambuStudio", "OrcaSlicer"}) {
        const json item = device(slicer, "bambu-lab:a1", "nozzle:0.2mm");
        const json source = source_for(item);
        expect(source.at("filament_settings_id").at(0) == "Bambu PLA Basic @BBL A1",
               "the regression requires the actual source preset without a nozzle suffix");
        json request = selection(item, 2, 0);
        request["filament_source_slots"] = json::array({0, nullptr});
        const auto preserved = compose(source, request);
        expect(preserved.at("default_filament_profile").at(0) == "Bambu PLA Basic @BBL A1",
               "preserve mode must use the actual explicitly selected source identity");
        request["material_mode"] = "target_native_preset";
        request["material_uid"] = "material:pla";
        const auto native = compose(source, request);
        const auto expected = "Bambu PLA Basic @BBL A1 0.2 nozzle";
        expect(native.at("filament_settings_id") == json::array({expected, expected}),
               "native material identity must use the exact nozzle-specific preset");
        expect(native.at("default_filament_profile").at(0) == expected,
               "an explicit default material selection must follow the final native identity, not the prior source name");
    }
}

void real_mixed_source_groups_register_overrides_against_the_output_identity() {
    const json item = device("BambuStudio", "bambu-lab:p1s", "nozzle:0.2mm");
    const json source = source_for(item);
    expect(source.at("filament_flow_ratio").at(0) == "0.95" &&
               source.at("filament_flow_ratio").at(2) == "0.98" &&
               source.at("filament_max_volumetric_speed").at(0) == "1" &&
               source.at("filament_max_volumetric_speed").at(2) == "2",
           "the real mixed fixture must retain its distinct PETG and PLA parameters");
    expect(source.at("different_settings_to_system").at(1) == "" &&
               source.at("different_settings_to_system").at(2) == "",
           "the real source starts without material override tokens");
    json request = selection(item, 2, 1);
    request["filament_source_slots"] = json::array({nullptr, 0});
    request["disable_cut_retraction"] = true;
    const auto out = compose(source, request);
    expect(out.at("filament_type") == json::array({"PLA", "PETG"}) &&
               out.at("filament_flow_ratio") == json::array({"0.95", "0.95", "0.95", "0.95"}) &&
               out.at("filament_max_volumetric_speed") == json::array({"1", "1", "1", "1"}),
           "mixed compaction must retain its intended cross-source values");
    expect(out.at("filament_self_index") == json::array({"1", "1", "2", "2"}),
           "mixed material selection must not redirect the output slot's variant routing");
    const auto pla = out.at("different_settings_to_system").at(1).get<std::string>();
    const auto petg = out.at("different_settings_to_system").at(2).get<std::string>();
    expect(pla.find("filament_flow_ratio") != std::string::npos &&
               pla.find("filament_max_volumetric_speed") != std::string::npos,
           "the PLA identity needs explicit overrides for values adopted from the PETG source group");
    expect(petg.find("filament_flow_ratio") == std::string::npos &&
               petg.find("filament_max_volumetric_speed") == std::string::npos,
           "the PETG identity must not gain overrides for its own unchanged group values");
    expect(pla.find("nozzle_temperature") == std::string::npos,
           "default-selected PLA temperatures must not gain an unrelated override");
}

void material_override_comparison_checks_complete_groups_and_actual_values() {
    const json item = device("BambuStudio", "bambu-lab:p1s");
    json source = source_for(item);
    source["different_settings_to_system"] = repeated(10, "");
    source["filament_flow_ratio"] = repeated(16, "0.95");
    source["filament_flow_ratio"][1] = "0.96";
    source["filament_flow_ratio"][3] = "0.97";
    source["filament_dev_ams_drying_temperature"] = repeated(32, "40");
    source["filament_dev_ams_drying_temperature"][3] = "43";
    source["filament_dev_ams_drying_temperature"][7] = "44";
    source["filament_max_volumetric_speed"] = repeated(16, "5");
    source["filament_density"] = sequence(8, "density-");
    source["filament_custom_unknown"] = sequence(16, "unknown-");
    json request = selection(item, 2, 1);
    auto out = compose(source, request);
    const auto first = out.at("different_settings_to_system").at(1).get<std::string>();
    expect(first.find("filament_flow_ratio") != std::string::npos &&
               first.find("filament_dev_ams_drying_temperature") != std::string::npos,
           "a difference only in the last K2/K4 variant must register the complete material field");
    expect(first.find("filament_max_volumetric_speed") == std::string::npos &&
               first.find("filament_density") == std::string::npos &&
               first.find("filament_custom_unknown") == std::string::npos,
           "equal groups, default-source values and unknown fields must not gain invented registrations");
    expect(out.at("filament_density") == json::array({"density-1", "density-1"}) &&
               out.at("filament_custom_unknown") == source.at("filament_custom_unknown"),
           "registration must not alter ordinary default selection or unknown arrays");
    request["filament_source_slots"] = json::array({0, nullptr});
    out = compose(source, request);
    const auto explicitly_selected = out.at("different_settings_to_system").at(1).get<std::string>();
    expect(explicitly_selected.find("filament_flow_ratio") == std::string::npos &&
               explicitly_selected.find("filament_dev_ams_drying_temperature") == std::string::npos,
           "a complete group copied from the selected identity must not gain a new override");

    const json orca = device("OrcaSlicer", "bambu-lab:a1-mini");
    source = source_for(orca);
    source["different_settings_to_system"] = repeated(10, "");
    source["filament_flow_ratio"] = repeated(16, "0.95");
    source["filament_flow_ratio"][1] = "0.96";
    source["filament_flow_ratio"][3] = "0.97";
    out = compose(source, selection(orca, 2, 1));
    expect(out.at("filament_flow_ratio") == json::array({"0.95", "0.95"}) &&
               out.at("different_settings_to_system").at(1).get<std::string>().find("filament_flow_ratio") == std::string::npos,
           "discarded hardware variants must not generate an override for identical effective values");
}

void filament_variant_routing_uses_output_slots_not_material_sources() {
    for (const auto *slicer : {"BambuStudio", "OrcaSlicer"}) {
        for (const auto *machine : {"bambu-lab:a1-mini", "bambu-lab:a1", "bambu-lab:p1s"}) {
            const json item = device(slicer, machine);
            const json source = source_for(item);
            const std::size_t width = std::string(machine) == "bambu-lab:p1s" ? 2 : 1;
            for (const std::size_t count : {2, 8, 10, 16, 32}) {
                json request = selection(item, count, 1);
                request["filament_source_slots"] = repeated(count, nullptr);
                request["filament_source_slots"][0] = 7;
                request["filament_source_slots"][count - 1] = 0;
                const auto out = compose(source, request);
                json expected = json::array();
                for (std::size_t slot = 0; slot < count; ++slot) {
                    for (std::size_t variant = 0; variant < width; ++variant) {
                        expected.push_back(std::to_string(slot + 1));
                    }
                }
                expect(out.at("filament_self_index") == expected,
                       "compact routing must name every output slot at the effective hardware width, independent of material sources");
                expect(out.at("filament_self_index").size() == out.at("filament_extruder_variant").size(),
                       "routing and extruder variant arrays must describe the same effective groups");
                if (count == 2) {
                    request["material_mode"] = "target_native_preset";
                    request["material_uid"] = "material:pla";
                    expect(compose(source, request).at("filament_self_index") == expected,
                           "native material initialization must retain the final output routing");
                    request["material_mode"] = "preserve_template";
                    request.erase("material_uid");
                    request["filament_slot_mode"] = "preserve";
                    expected = json::array();
                    for (std::size_t slot = 0; slot < 8; ++slot) {
                        for (std::size_t variant = 0; variant < width; ++variant) {
                            expected.push_back(std::to_string(slot + 1));
                        }
                    }
                    expect(compose(source, request).at("filament_self_index") == expected,
                           "preserve material selection must retain every source slot's own routing and unselected tail");
                }
            }
        }
    }
}

void orca_251_preserved_source_projects_native_axes_before_process_overrides() {
    json source = {
        {"version", "02.08.01.55"}, {"source_slicer", "OrcaSlicer"}, {"source_version", "2.5.1"},
        {"printer_model", "Bambu Lab P1S"}, {"nozzle_diameter", {"0.4"}},
        {"curr_bed_type", "Supertack Plate"}, {"filament_settings_id", sequence(9, "Material ")},
        {"filament_colour", repeated(9, "#ABCDEF")}, {"filament_vendor", sequence(9, "Vendor ")},
        {"filament_self_index", json::array()}, {"filament_extruder_variant", json::array()},
        {"different_settings_to_system", repeated(11, "")}, {"inherits_group", sequence(11, "Parent ")},
        {"additional_cooling_fan_speed", sequence(18, "")}, {"flush_volumes_matrix", sequence(81, "")},
        {"flush_volumes_vector", repeated(8, "140")},
    };
    for (int slot = 1; slot <= 9; ++slot) {
        for (const auto *variant : {"Direct Drive Standard", "Direct Drive High Flow"}) {
            source["filament_self_index"].push_back(std::to_string(slot));
            source["filament_extruder_variant"].push_back(variant);
        }
    }
    json request = {{"slicer_id", "OrcaSlicer"}, {"application_version", "2.5.3"},
                    {"hardware_mode", "preserve_source"}, {"material_mode", "preserve_template"},
                    {"preserve_source_material_settings", true}, {"filament_slot_mode", "compact"},
                    {"source_materials", repeated(7, json{{"colour", "#ABCDEF"}})},
                    {"filament_source_slots", {8, 7, 6, 5, 4, 3, 2}}, {"process_settings", {{"wall_loops", 4}}}};
    const auto result = compose(source, request);
    expect(result.at("filament_settings_id").size() == 7 && result.at("filament_vendor").back() == "Vendor 2",
           "material identities must follow the seven selected slots");
    expect(result.at("inherits_group").size() == 9 && result.at("inherits_group").at(1) == "Parent 9" &&
           result.at("different_settings_to_system").size() == 9 && result.at("wall_loops") == "4",
           "scoped registrations and process override must describe the output");
    expect(result.at("additional_cooling_fan_speed").size() == 14 &&
           result.at("additional_cooling_fan_speed").front() == "16" && result.at("filament_self_index").back() == "7",
           "both extruder variants must follow the selected material");
    expect(result.at("flush_volumes_matrix").size() == 49 && result.at("flush_volumes_matrix").at(1) == "79",
           "the flush matrix must project both selected axes");
    expect(result.at("flush_volumes_vector") == repeated(14, "140"), "the native flush default must cover all seven pairs");
    source["different_settings_to_system"].erase(1);
    try {
        compose(source, request);
    } catch (const fatcat::ProjectSettingsError &error) {
        const auto detail = json::parse(error.diagnostic_json());
        expect(detail.at("kind") == "template_layout_error" && detail.at("domain") == "scoped_metadata" &&
               detail.at("field") == "different_settings_to_system" && detail.at("source_version") == "2.5.1" &&
               detail.at("source_slots") == 9 && detail.at("target_slots") == 7 && detail.at("actual_length") == 10,
               "the public C++ composer must report the malformed input axis");
        return;
    }
    throw std::runtime_error("malformed scoped registrations were accepted");
}

json two_slot_project() {
    return {{"version", "02.08.01.55"}, {"filament_settings_id", {"A", "B"}},
            {"filament_type", {"PLA", "PLA"}}, {"filament_diameter", {"1.75", "1.75"}},
            {"filament_colour", {"#112233", "#445566"}}, {"filament_multi_colour", {"#112233", "#445566"}},
            {"nozzle_diameter", {"0.4"}}, {"enable_prime_tower", "1"}};
}

void add_two_variants(json &source) {
    source["filament_self_index"] = {"1", "1", "2", "2"};
    source["filament_extruder_variant"] = {"Direct Drive Standard", "Direct Drive High Flow",
                                           "Direct Drive Standard", "Direct Drive High Flow"};
}

json native_selection(const json &source, const std::vector<std::size_t> &slots) {
    json palette = json::array();
    for (auto slot : slots) palette.push_back({{"name", "Output"}, {"colour", source.at("filament_colour").at(slot)}});
    return {{"slicer_id", "OrcaSlicer"}, {"application_version", "2.5.3"}, {"hardware_mode", "preserve_source"},
            {"filament_slot_mode", "compact"}, {"preserve_source_material_settings", true},
            {"filament_source_slots", slots}, {"source_materials", palette}};
}

void expect_unresolved_field(const json &source, const json &request, const std::string &key) {
    try {
        compose(source, request);
    } catch (const fatcat::ProjectSettingsError &error) {
        const auto detail = json::parse(error.diagnostic_json());
        expect(detail.at("kind") == "template_layout_error" && detail.at("domain") == "unresolved_slot_axis" &&
               detail.at("field") == key && detail.at("source_slots") == 2 &&
               detail.at("target_slots") == request.at("source_materials").size(), "incorrect ambiguous-axis diagnostic");
        return;
    }
    throw std::runtime_error("silently kept unresolved field " + key);
}

void shared_values_are_expanded_only_when_a_material_changes() {
    auto source = two_slot_project();
    add_two_variants(source);
    source["nozzle_temperature"] = {"210"};
    source["additional_cooling_fan_speed"] = {"30"};
    for (const auto &slots : std::vector<std::vector<std::size_t>>{{0, 1}, {1, 0}}) {
        for (std::size_t petg = 0; petg < 2; ++petg) {
            auto request = native_selection(source, slots);
            request["source_slicer"] = "OrcaSlicer";
            request["filament_slot_mode"] = "preserve";
            request["preserve_source_material_settings"] = false;
            request["source_materials"][petg]["material_type"] = "PETG";
            const auto out = compose(source, request);
            json expanded = source;
            expanded["nozzle_temperature"] = repeated(4, "210");
            const auto control = compose(expanded, request);
            const json expected = petg == 0 ? json({"255", "255", "210", "210"}) : json({"210", "210", "255", "255"});
            expect(out.at("nozzle_temperature") == expected && out.at("nozzle_temperature") == control.at("nozzle_temperature"),
                   "a PETG override changed another slot or failed to cover every target variant");
            if (slots.front() == 0) expect(out.at("additional_cooling_fan_speed") == json({"30"}),
                                           "an unrelated shared field was rewritten");
        }
    }
}

void shared_saved_format_requires_agreement_before_projection() {
    auto source = two_slot_project();
    add_two_variants(source);
    const std::string key = "filament_bridge_speed";
    source[key] = {"11", "12", "21", "22"};
    auto request = native_selection(source, {1});
    expect_unresolved_field(source, request, key);
    request["source_slicer"] = "BambuStudio";
    expect(compose(source, request).at(key) == json({"21", "22"}), "the Bambu bridge axis did not follow slot 2");
    request["source_slicer"] = "OrcaSlicer";
    expect(compose(source, request).at(key) == source.at(key), "an explicit Orca source lost an opaque field");
    source.erase(key);
    source["nozzle_temperature"] = {"201", "202", "211", "212"};
    expect(compose(source, native_selection(source, {1})).at("nozzle_temperature") == json({"211", "212"}),
           "shared native axes should project without a producer hint");
}

void ownerless_new_orca_patch_still_checks_ambiguous_axes() {
    auto source = two_slot_project();
    source["initial_layer_fan_speed"] = {"11", "77"};
    for (const auto *version : {"2.5.2", "02.08.01.56"}) {
        source["version"] = version;
        for (const auto &slots : std::vector<std::vector<std::size_t>>{{1}, {1, 0}}) {
            auto request = native_selection(source, slots);
            request["source_slicer"] = "OrcaSlicer";
            expect_unresolved_field(source, request, "initial_layer_fan_speed");
        }
    }
}

void ownerless_orca_default_labels_follow_the_selected_slots() {
    auto source = two_slot_project();
    source["filament_extruder_variant"] = {"Direct Drive Standard"};
    auto request = native_selection(source, {1, 0});
    request["source_slicer"] = "OrcaSlicer";
    expect(compose(source, request).at("filament_extruder_variant") == repeated(2, "Direct Drive Standard"),
           "Orca's default variant label must cover both selected slots");
}

void native_string_vectors_and_aligned_thermal_edits() {
    const std::string high = "nozzle_temperature_range_high", low = "nozzle_temperature_range_low";
    auto source = two_slot_project();
    add_two_variants(source);
    source["nozzle_temperature"] = repeated(4, "210");
    auto edit = native_selection(source, {0, 1});
    edit["source_materials"][0]["material_type"] = "PETG";
    edit["preserve_source_material_settings"] = false;
    for (const auto &encoding : {std::string("225"), std::string("225, 225, 225, 225")}) {
        source[high] = encoding;
        auto known = edit;
        known["source_slicer"] = "OrcaSlicer";
        known["source_version"] = "2.5.1";
        const auto result = compose(source, known);
        expect(result.at(high) == json({"270", "270", "225", "225"}), "serialized upper limit must follow PETG variants");
        expect_unresolved_field(source, edit, high);
        auto future = edit;
        future["source_slicer"] = "OrcaSlicer";
        future["source_version"] = "2.5.2";
        expect_unresolved_field(source, future, high);
    }
    for (const auto &value : {json::array({"270", "270"}), json("270, 270")}) {
        source[high] = value;
        source[low] = {"230", "230"};
        auto result = compose(source, edit);
        expect(result.at(high) == value && result.at(low) == source.at(low), "aligned thermal fields keep their encoding");
        source[low] = "220,230";
        expect_unresolved_field(source, edit, low);
    }
    source[low] = repeated(2, "230");
    source[high] = repeated(2, " 270 ");
    expect(compose(source, edit).at(high) == source.at(high), "exact integer limits retain their spelling");
    for (const auto *token : {"2.7e2", "269.99999999999999", "270.0"}) {
        source[high] = repeated(2, token);
        expect_unresolved_field(source, edit, high);
    }
}

void native_string_labels_and_nozzle_route_bounds() {
    auto source = two_slot_project();
    auto request = native_selection(source, {1});
    request["source_slicer"] = "OrcaSlicer";
    request["source_version"] = "2.5.1";
    source["filament_extruder_variant"] = "Direct Drive Standard";
    source["filament_nozzle_map"] = "1";
    const auto selected = compose(source, request);
    expect(selected.at("filament_extruder_variant") == json::array({"Direct Drive Standard"}) &&
           selected.at("filament_nozzle_map") == json::array({"0"}), "short native string vectors must select slot two");
    source["filament_nozzle_map"] = {" 1 ", "\t0\r"};
    expect(compose(source, request) == selected, "padded array routes must select the same nozzle as CSV");
    source["filament_nozzle_map"] = {"0", "9"};
    expect_error([&] { compose(source, request); }, "filament_nozzle_map");
    for (auto &[key, value] : source.items()) {
        if (value.is_array() && value.size() == 2) value.erase(value.begin() + 1);
    }
    source["filament_nozzle_map"] = {"9"};
    request = native_selection(source, {0});
    request["source_slicer"] = "OrcaSlicer";
    expect_error([&] { compose(source, request); }, "filament_nozzle_map");
}

void identity_petg_edits_require_resolved_temperature_limits() {
    auto source = two_slot_project();
    add_two_variants(source);
    source["nozzle_temperature"] = repeated(4, "210");
    source["nozzle_temperature_range_low"] = repeated(2, "190");
    source["nozzle_temperature_range_high"] = repeated(2, "225");
    for (const auto *mode : {"compact", "preserve"}) {
        auto request = native_selection(source, {0, 1});
        request["filament_slot_mode"] = mode;
        expect(compose(source, request).at("nozzle_temperature_range_high") == repeated(2, "225"),
               "an unchanged material needs no unresolved-axis write");
        for (std::size_t slot = 0; slot < 2; ++slot) {
            auto edit = request;
            edit["preserve_source_material_settings"] = false;
            edit["source_materials"][slot]["material_type"] = "PETG";
            expect_unresolved_field(source, edit, "nozzle_temperature_range_high");
            edit["source_slicer"] = "OrcaSlicer";
            edit["source_version"] = "2.5.2";
            expect_unresolved_field(source, edit, "nozzle_temperature_range_high");
            for (const auto *producer : {"BambuStudio", "OrcaSlicer"}) {
                const bool orca = std::string_view(producer) == "OrcaSlicer";
                edit["source_slicer"] = producer;
                edit["source_version"] = orca ? "2.5.1" : "02.08.01.55";
                const auto out = compose(source, edit);
                json low = json::array(), high = json::array(), temperatures = json::array();
                for (std::size_t s = 0; s < 2; ++s) {
                    for (int i = 0; i < (orca ? 2 : 1); ++i) {
                        low.push_back(s == slot ? "230" : "190");
                        high.push_back(s == slot ? "270" : "225");
                    }
                    for (int i = 0; i < 2; ++i) temperatures.push_back(s == slot ? "255" : "210");
                }
                expect(out.at("nozzle_temperature") == temperatures && out.at("nozzle_temperature_range_low") == low &&
                       out.at("nozzle_temperature_range_high") == high, "thermal values must move with the selected PETG slot");
            }
        }
    }
    auto reorder = native_selection(source, {1, 0});
    reorder["preserve_source_material_settings"] = false;
    reorder["source_materials"][0]["material_type"] = "PETG";
    expect_unresolved_field(source, reorder, "nozzle_temperature_range_high");
    source.erase("filament_self_index");
    source.erase("filament_extruder_variant");
    source["nozzle_temperature"] = repeated(2, "210");
    auto ownerless = native_selection(source, {0, 1});
    ownerless["preserve_source_material_settings"] = false;
    ownerless["source_materials"][1]["material_type"] = "PETG";
    expect_unresolved_field(source, ownerless, "nozzle_temperature_range_high");
}

void orca_short_variant_prefixes_match_explicit_tables() {
    const std::string label = "Direct Drive Standard";
    auto source = two_slot_project();
    auto request = native_selection(source, {1});
    request["source_slicer"] = "OrcaSlicer";
    const auto control = [&] {
        auto full = source;
        full["filament_self_index"] = {"1", "2"};
        full["filament_extruder_variant"] = json::array({label, label});
        return compose(full, request);
    }();
    for (const auto &owners : {json({"1", "2"}), json({"1"})}) {
        source["filament_self_index"] = owners;
        source["filament_extruder_variant"] = json::array({label});
        expect(compose(source, request) == control, "a short owner or label prefix must select the same second slot");
    }
    source["filament_self_index"] = {"0"};
    expect_error([&] { compose(source, request); }, "filament_self_index");
    add_two_variants(source);
    source["filament_extruder_variant"] = json::array({label});
    expect_error([&] { compose(source, request); }, "filament_extruder_variant");
    source = {{"version", "02.08.01.55"}, {"filament_settings_id", sequence(9, "Material ")},
              {"filament_colour", repeated(9, "#112233")}, {"filament_extruder_variant", json::array({label, label})}};
    request = native_selection(source, {8, 0});
    request["source_slicer"] = "OrcaSlicer";
    auto reordered = compose(source, request);
    expect(reordered.at("filament_extruder_variant") == json({label, label}) &&
           reordered.at("filament_self_index") == json({"1", "2"}), "nine ownerless slots must complete their variant prefix");
}

void orca_zero_nozzle_routing_matches_an_explicit_zero_per_slot() {
    auto source = two_slot_project();
    source["filament_nozzle_map"] = {"0"};
    auto full = source;
    full["filament_nozzle_map"] = {"0", "0"};
    for (const auto &slots : std::vector<std::vector<std::size_t>>{{0, 1}, {1}, {1, 0}}) {
        auto request = native_selection(source, slots);
        request["source_slicer"] = "OrcaSlicer";
        request["filament_slot_mode"] = slots.front() == 0 ? "preserve" : "compact";
        expect(compose(source, request) == compose(full, request), "the first physical nozzle is a legal short route");
    }
    auto request = native_selection(source, {1});
    request["source_slicer"] = "OrcaSlicer";
    source["filament_nozzle_map"] = {"9"};
    expect_error([&] { compose(source, request); }, "filament_nozzle_map");
}

void orca_cli_archive_defaults_follow_selected_slots() {
    auto source = two_slot_project();
    add_two_variants(source);
    source["compatible_machine_expression_group"] = {"process", "A machine", "B machine", "printer"};
    source["filament_map"] = {"1"};
    source["filament_nozzle_map"] = {"1"};
    source["filament_volume_map"] = {"0"};
    source["nozzle_volume_type"] = {"Standard"};
    auto request = native_selection(source, {1, 0});
    request["source_slicer"] = "OrcaSlicer";
    const auto out = compose(source, request);
    expect(out.at("compatible_machine_expression_group") == json({"process", "B machine", "A machine", "printer"}),
           "machine expressions must retain both endpoints while reordering materials");
    expect(out.at("filament_map") == json({"1", "1"}) && out.at("filament_nozzle_map") == json({"0", "1"}) &&
           out.at("filament_volume_map") == json({"0", "0"}), "CLI routing defaults must follow the source slot");
}

void legacy_orca_difference_row_is_split_before_colour_edits() {
    auto source = two_slot_project();
    add_two_variants(source);
    source["version"] = "02.06.00.51";
    source["different_settings_to_system"] = {"wall_loops"};
    auto request = native_selection(source, {1});
    request["source_slicer"] = "OrcaSlicer";
    request["source_materials"][0]["colour"] = "#992323";
    const auto rows = compose(source, request).at("different_settings_to_system");
    expect(rows == json({"wall_loops", "filament_colour;filament_multi_colour", ""}),
           "the combined row must preserve the process token and register colour edits on the material");
}

void compact_source_requests_validate_meaningful_boundaries() {
    const json item = device("BambuStudio", "bambu-lab:a1-mini");
    const json source = source_for(item);
    json request = selection(item, 2);
    request.erase("default_filament_source_slot");
    expect_error([&] { compose(source, request); }, "default_filament_source_slot");
    request = selection(item, 2, 8);
    expect_error([&] { compose(source, request); }, "default_filament_source_slot");
    request = selection(item, 0);
    expect_error([&] { compose(source, request); }, "filament_colour");
    request = selection(item, 2);
    request["filament_source_slots"] = json::array({0});
    expect_error([&] { compose(source, request); }, "filament_source_slots");
    request["filament_source_slots"] = json::array({nullptr, 8});
    expect_error([&] { compose(source, request); }, "filament_source_slots");
    request["filament_source_slots"] = json::array({-1, nullptr});
    expect_error([&] { compose(source, request); }, "filament_source_slots");
    request = selection(item, 2);
    request["filament_slot_mode"] = "trim";
    expect_error([&] { compose(source, request); }, "filament_slot_mode");
    request = selection(item, 2);
    request["filament_multi_colour"] = json::array({"#ABCDEF"});
    expect_error([&] { compose(source, request); }, "filament_multi_colour");
    request = selection(item, 2);
    request["disable_cut_retraction"] = "1";
    expect_error([&] { compose(source, request); }, "disable_cut_retraction");
}
}  // namespace

int main() {
    const std::vector<std::pair<std::string, void (*)()>> tests = {
        {"ordinary defaults / M=1,2,6,8", default_arrays_keep_current_full_count_but_repeat_default_when_reduced},
        {"hardware groups and default temperatures", hardware_groups_and_temperatures_have_different_source_selection},
        {"K4 drying and two-nozzle matrix planes", two_nozzle_matrix_planes_project_top_left_rows_and_columns},
        {"merged two-nozzle matrix planes", two_nozzle_matrix_planes_project_through_merge_entrypoint},
        {"custom material axes through public C++ compose", custom_variant_and_device_groups_follow_the_same_selected_materials},
        {"material source groups and preserve tail", material_sources_copy_whole_groups_and_preserve_unselected_tail},
        {"mixed N=9 preserve/native separation", mixed_nine_slot_source_preserves_or_explicitly_rebuilds_materials},
        {"per-field difference provenance and machine tail", difference_rows_follow_each_field_and_keep_the_actual_machine_tail},
        {"optional cut policy and tool count", cut_retraction_is_an_explicit_policy_and_preserves_tool_count},
        {"M10/N8 material archive expansion", expanded_material_archive_palette_uses_default_groups_without_inventing_matrix},
        {"preserve untouched difference entries", preserve_material_selection_retains_unselected_difference_entries_exactly},
        {"M16 expansion retains source K2 groups", expanded_m16_palette_does_not_reinterpret_two_source_variants_as_slots},
        {"M32 expansion retains source K4 groups", expanded_m32_palette_does_not_reinterpret_four_source_variants_as_slots},
        {"unchanged compact colour registrations", unchanged_compact_colours_keep_their_original_material_registrations},
        {"native compact final cut policy", native_material_compaction_still_obeys_the_explicit_final_cut_policy},
        {"flush and retraction sources", flush_pairs_and_material_variants_track_their_respective_sources},
        {"explicit default follows final material identity", explicit_default_material_identity_follows_the_final_material_mode},
        {"real mixed-source material override registration", real_mixed_source_groups_register_overrides_against_the_output_identity},
        {"complete-group material value comparison", material_override_comparison_checks_complete_groups_and_actual_values},
        {"output slot variant routing", filament_variant_routing_uses_output_slots_not_material_sources},
        {"Orca 2.5.1 saved-format slot projection", orca_251_preserved_source_projects_native_axes_before_process_overrides},
        {"shared PETG overrides", shared_values_are_expanded_only_when_a_material_changes},
        {"shared producer format", shared_saved_format_requires_agreement_before_projection},
        {"ownerless unknown Orca patch", ownerless_new_orca_patch_still_checks_ambiguous_axes},
        {"ownerless default variant", ownerless_orca_default_labels_follow_the_selected_slots},
        {"identity PETG thermal limits", identity_petg_edits_require_resolved_temperature_limits},
        {"serialized thermal edits and aligned limits", native_string_vectors_and_aligned_thermal_edits},
        {"serialized labels and nozzle bounds", native_string_labels_and_nozzle_route_bounds},
        {"Orca short variant prefixes", orca_short_variant_prefixes_match_explicit_tables},
        {"Orca zero nozzle route", orca_zero_nozzle_routing_matches_an_explicit_zero_per_slot},
        {"Orca CLI archive defaults", orca_cli_archive_defaults_follow_selected_slots},
        {"legacy aggregated differences", legacy_orca_difference_row_is_split_before_colour_edits},
        {"request source validation", compact_source_requests_validate_meaningful_boundaries},
    };
    int failed = 0;
    for (const auto &[name, run] : tests) {
        try {
            run();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception &error) {
            ++failed;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    }
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
