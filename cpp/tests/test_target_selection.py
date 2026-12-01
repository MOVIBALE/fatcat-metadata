"""Exercise both packaged targets through the installed C++ extension."""

import json
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

import fatcat_metadata as fatcat
TARGETS = (
    ("BambuStudio", "02.09.02.62"),
    ("OrcaSlicer", "2.5.3"),
)


def material_profile(target, binding):
    profile_key = binding["material_profile_key"]
    profile = next(
        item for item in target["material_profiles"]
        if item["material_profile_key"] == profile_key
    )
    parameter_set = next(
        item for item in target["target_parameter_sets"]
        if item["target_parameter_set_key"]
        == profile["target_parameter_set_key"]
    )
    return {
        **profile,
        "managed_parameter_keys": parameter_set["managed_parameter_keys"],
        "target_parameters": parameter_set["target_parameters"],
    }


def project():
    return {
        "printer_settings_id": "Tuned A1 mini",
        "printer_model": "Bambu Lab A1 mini",
        "printer_variant": "0.4",
        "nozzle_diameter": ["0.4"],
        "curr_bed_type": "Textured PEI Plate",
        "filament_settings_id": ["Custom PLA", "Custom PLA 2", "Tail PLA", "Tail PETG"],
        "filament_type": ["PLA", "PLA", "PLA", "PETG"],
        "filament_vendor": ["Custom", "Custom", "Tail Vendor", "Tail Vendor"],
        "filament_colour": ["#123456", "#234567", "#345678", "#456789"],
        "nozzle_temperature": ["217", "213", "219", "242"],
        "filament_flow_ratio": ["0.93", "0.94", "0.95", "0.97"],
        "filament_retraction_length": ["0.6", "0.7", "0.8", "1.2"],
        "different_settings_to_system": ["", "", "", "", "", ""],
        "outer_wall_speed": "47",
        "normal_acceleration": "1234",
        "unknown_nested": {"preserve": True},
    }


def project_request(slicer, version):
    return {
        "slicer_id": slicer,
        "application_version": version,
        "machine_uid": "bambu-lab:a1-mini",
        "nozzle_uid": "nozzle:0.4mm",
        "build_plate_uid": "plate:textured-pei",
        "material_mode": "preserve_template",
        "layer_height": "0.12",
        "filament_colour": ["#ABCDEF", "#FEDCBA"],
    }


def model_request(slicer, version):
    return {
        "slicer_id": slicer,
        "application_version": version,
        "assembly_id": 7,
        "instance_id": "0",
        "identify_id": "1",
        "source_file": "example.3mf",
        "parts": [{
            "part_id": 11, "name": "Artwork", "material_index": 0,
            "source_object_id": 0, "source_volume_id": 0,
            "matrix": "1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1",
            "source_offset_x": "0", "source_offset_y": "0", "source_offset_z": "0",
        }, {
            "part_id": 42, "name": "Tail slot", "material_index": 2,
            "source_object_id": 0, "source_volume_id": 1,
            "matrix": "1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1",
            "source_offset_x": "0", "source_offset_y": "0", "source_offset_z": "0",
        }],
        "plate": {
            "plater_id": "1", "plater_name": "", "locked": False,
            "bed_type": "Textured PEI Plate", "filament_map_mode": "Auto For Flush",
            "resources": {
                "thumbnail_file": "Metadata/plate_1.png",
                "thumbnail_no_light_file": "Metadata/plate_no_light_1.png",
                "top_file": "Metadata/top_1.png", "pick_file": "Metadata/pick_1.png",
            },
        },
        "component_inputs": {
            "wipe_tower_placement": {
                "schema_version": 1,
                "enabled": False,
                "available": False,
                "adapted": False,
                "requires_manual_adjustment": False,
                "warning_code": None,
                "reason": "disabled",
                "model_translation_mm": [0.0, 0.0],
                "tower": None,
            }
        },
    }


class TargetSelectionTests(unittest.TestCase):
    def test_single_assembly_item_matches_plate_instance_and_preserves_other_xml(self):
        request = model_request(*TARGETS[0])
        request["instance_id"] = 3
        transform = [1, 0, 0, 0, 1, 0, 0, 0, 1, 12.5, -3, 0.75]
        plain = fatcat.compose_model_metadata(project(), request)
        placement = {"transform": transform, "offset_mm": [0, 0, 0]}
        placed = fatcat.compose_model_metadata(project(), {**request, **placement})

        def model_xml(result):
            return next(p["content"] for p in result["parts"] if p["role"] == "model_settings")

        xml = model_xml(placed)
        root = ET.fromstring(xml)
        self.assertEqual([node.tag for node in root][-2:], ["plate", "assemble"])
        item, = root.findall("assemble/assemble_item")
        ids = {node.get("key"): node.get("value") for node in root.findall("plate/model_instance/metadata")}
        self.assertEqual(item.attrib, {"object_id": ids["object_id"], "instance_id": ids["instance_id"],
                                      "transform": "1 0 0 0 1 0 0 0 1 12.5 -3 0.75", "offset": "0 0 0"})
        self.assertEqual((item.get("object_id"), item.get("instance_id")), ("7", "3"))
        self.assertNotIn("<assemble", model_xml(plain))
        self.assertEqual("".join(line for line in xml.splitlines(keepends=True)
                                 if "<assemble" not in line and "</assemble>" not in line), model_xml(plain))
        encoded = fatcat.compose_model_metadata(json.dumps(project()), json.dumps({**request, **placement}))
        self.assertEqual(model_xml(json.loads(encoded)), xml)

    def test_single_assembly_rejects_incomplete_or_invalid_placement(self):
        request = model_request(*TARGETS[0])
        placement = {"transform": [1, 0, 0, 0, 1, 0, 0, 0, 1, 10, 20, 30], "offset_mm": [0, 0, 0]}
        for key, values in placement.items():
            incomplete = {**request, **placement}
            del incomplete[key]
            with self.subTest(missing=key), self.assertRaisesRegex(ValueError, key):
                fatcat.compose_model_metadata(project(), incomplete)
            for bad in (values[:-1], values + [0], None, [*values[:-1], "0"], [*values[:-1], True]):
                with self.subTest(field=key, value=bad), self.assertRaisesRegex(ValueError, key):
                    fatcat.compose_model_metadata(project(), {**request, **placement, key: bad})
            for bad in (float("nan"), float("inf"), -float("inf")):
                invalid = {**request, **placement, key: [*values[:-1], bad]}
                with self.subTest(field=key, value=bad):
                    with self.assertRaisesRegex(ValueError, "JSON"):
                        fatcat.compose_model_metadata(project(), invalid)
                    with self.assertRaisesRegex(ValueError, "JSON"):
                        fatcat.compose_model_metadata(json.dumps(project()), json.dumps(invalid))

    def test_prusa_single_model_keeps_native_project_placement(self):
        target = {"slicer_id": "PrusaSlicer", "application_version": "3.0.0-alpha15"}
        final = fatcat.compose_project_settings({
            **target, "project_source": "fatcat_native", "machine_uid": "prusa:mk4s", "nozzle_uid": "nozzle:0.4mm",
            "source_materials": [{"name": "PLA", "material_type": "PLA", "colour": "#112233"}],
        })["project_settings"]
        request = {**target, "assembly_id": 7, "parts": [{"part_id": 11, "material_index": 0}]}
        plain = fatcat.compose_model_metadata(final, request)
        self.assertEqual(fatcat.compose_model_metadata(final, {**request, "offset_mm": [1, 2, 3]}), plain)
        self.assertEqual([p["role"] for p in plain["parts"]], ["project_settings"])

    def test_manual_plate_heads_follow_final_slots_in_single_and_merged_models(self):
        slicer, version = TARGETS[0]
        final = fatcat.compose_project_settings({
            "project_source": "fatcat_native", "slicer_id": slicer, "application_version": version,
            "machine_uid": "bambu-lab:x2d", "nozzle_uid": "nozzle:0.4mm",
            "build_plate_uid": "plate:textured-pei", "filament_slot_mode": "compact",
            "source_materials": [{"name": "PLA", "colour": colour} for colour in
                                 ("#FF0000", "#FFFF00", "#0000FF", "#000000", "#FFFFFF")],
        })["project_settings"]
        request = model_request(slicer, version)

        def contents(request):
            return {p["role"]: p["content"] for p in
                    fatcat.compose_model_metadata(final, request)["parts"] if "content" in p}

        single = contents(request)
        for merged in (False, True):
            with self.subTest(merged=merged):
                if merged:
                    # The imported first plate already has a different manual map.
                    source_xml = ET.fromstring(single["model_settings"])
                    source_plate = source_xml.find("plate")
                    source_plate.find("metadata[@key='filament_map_mode']").set("value", "Manual")
                    ET.SubElement(source_plate, "metadata", key="filament_maps", value="2 1 1 1 1")
                    request = {key: request[key] for key in
                               ("slicer_id", "application_version", "plate", "component_inputs")}
                    request["objects"] = [{
                        "model_index": 1, "assembly_id": 8, "source_assembly_id": 7,
                        "instance_id": "0", "identify_id": "1", "face_count": 20,
                        "parts": [{"part_id": 12, "source_part_id": 11}],
                        "source_slot_output_indexes": [4, 3, 2, 1, 0],
                        "source_model_settings_xml": ET.tostring(source_xml, encoding="unicode"),
                        "source_root_metadata": {"Application": f"BambuStudio-{version}"},
                        "transform": [1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0],
                        "offset_mm": [0, 0, 0],
                    }]
                default = contents(request)
                manual = contents({**request, "plate": {**request["plate"],
                                                        "filament_maps": [1, 1, 1, 2, 1]}})
                before = ET.fromstring(default.pop("model_settings"))
                after = ET.fromstring(manual.pop("model_settings"))
                self.assertEqual(manual, default)
                for node, mode, maps in ((before, "Manual" if merged else "Auto For Flush",
                                          ["2 1 1 1 1"] if merged else []),
                                         (after, "Manual", ["1 1 1 2 1"])):
                    self.assertEqual([e.get("value") for e in node.findall(
                        "./plate/metadata[@key='filament_map_mode']")], [mode])
                    self.assertEqual([e.get("value") for e in node.findall(
                        "./plate/metadata[@key='filament_maps']")], maps)
                self.assertEqual([e.attrib for e in before.findall(".//object//metadata")],
                                 [e.attrib for e in after.findall(".//object//metadata")])

    def test_manual_plate_heads_reject_invalid_maps_and_unsupported_targets(self):
        request = model_request(*TARGETS[0])
        final = project()  # One physical nozzle, four final material slots.
        for maps in (None, "1 1 1 1", [], [1, 1], [1]*5, [0]*4, [-1]*4, [2]*4,
                     ["1"]*4, [True]*4, [1.0]*4):
            with self.subTest(maps=maps), self.assertRaisesRegex(ValueError, "filament_maps"):
                fatcat.compose_model_metadata(final, {**request, "plate": {**request["plate"],
                                                                          "filament_maps": maps}})
        request["plate"]["filament_maps"] = [1]*4
        with self.assertRaisesRegex(ValueError, "nozzle_diameter"):
            fatcat.compose_model_metadata({k: v for k, v in final.items() if k != "nozzle_diameter"},
                                          request)
        for slicer, version in (TARGETS[1], ("PrusaSlicer", "3.0.0-alpha15")):
            with self.subTest(slicer=slicer), self.assertRaisesRegex(ValueError, "filament_maps"):
                fatcat.compose_model_metadata(final, {**request, "slicer_id": slicer,
                                                      "application_version": version})

    def test_native_material_uses_each_packaged_target_without_clearing_unmanaged_tuning(self):
        for slicer, version in TARGETS:
            with self.subTest(target=slicer):
                original = project()
                original["filament_type"] = ["PLA"] * 4
                request = project_request(slicer, version)
                request["material_mode"] = "target_native_preset"
                request["material_uid"] = "material:pla"
                result = json.loads(fatcat.compose_project_settings(json.dumps(original), json.dumps(request)))
                final = json.loads(result["project_settings_json"])
                filename = "orca-slicer-2.5.3.json" if slicer == "OrcaSlicer" else "bambu-studio-02.09.02.62.json"
                target_path = Path(fatcat.__file__).parent / "fatcat_metadata_data/translations/targets" / filename
                target = json.loads(target_path.read_text(encoding="utf-8"))
                material = target["material_bindings"][0]
                profile = material_profile(target, material)
                self.assertEqual(final["filament_settings_id"], [material["native_profile_id"]] * 4)
                for key in ("nozzle_temperature", "filament_flow_ratio"):
                    self.assertEqual(final[key], profile["target_parameters"][key]["values"] * 4)
                self.assertEqual(final["outer_wall_speed"], "47")
                self.assertEqual(final["normal_acceleration"], "1234")
                self.assertEqual(final["unknown_nested"], {"preserve": True})

    def test_both_targets_preserve_material_parameters_and_unused_slots(self):
        original = project()
        for slicer, version in TARGETS:
            with self.subTest(target=slicer):
                result = json.loads(fatcat.compose_project_settings(
                    json.dumps(original), json.dumps(project_request(slicer, version)),
                ))
                final = json.loads(result["project_settings_json"])
                self.assertEqual(final["filament_colour"], ["#ABCDEF", "#FEDCBA", "#345678", "#456789"])
                self.assertEqual(final["layer_height"], "0.12")
                for key in (
                    "filament_settings_id", "filament_type", "filament_vendor",
                    "nozzle_temperature", "filament_flow_ratio",
                    "filament_retraction_length", "unknown_nested", "outer_wall_speed",
                    "normal_acceleration",
                ):
                    self.assertEqual(final[key], original[key], key)
                self.assertEqual(result["wipe_tower_dialect"]["x_key"], "wipe_tower_x")
                patched = json.loads(fatcat.patch_wipe_tower(
                    result["project_settings_json"],
                    json.dumps({"positions": [{"plate_index": 0, "x_mm": 20, "y_mm": 30}]}),
                    json.dumps(result["wipe_tower_dialect"]),
                ))
                self.assertEqual(patched["wipe_tower_x"], ["20"])

    def test_orca_rectangular_tower_uses_the_native_wall_setting(self):
        request = project_request("OrcaSlicer", "2.5.3")
        template = {**project(), "wipe_tower_wall_type": "rib", "prime_volume": "45"}
        result = json.loads(fatcat.compose_project_settings(json.dumps(template), json.dumps(request)))
        selector = {key: request[key] for key in ("slicer_id", "application_version")}
        layout = json.loads(fatcat.read_project_layout(result["project_settings_json"], json.dumps(selector)))
        self.assertIn("rectangle", layout["tower_wall_types"])
        self.assertTrue(layout["uses_rib_wall"])
        rectangular = json.loads(fatcat.patch_wipe_tower(
            result["project_settings_json"], json.dumps({"wall_type": "rectangle"}),
            json.dumps(result["wipe_tower_dialect"]),
        ))
        self.assertEqual(rectangular["wipe_tower_wall_type"], "rectangle")
        self.assertEqual(rectangular["prime_volume"], "45")
        self.assertIn("wipe_tower_wall_type", rectangular["different_settings_to_system"][0].split(";"))

    def test_model_metadata_uses_the_same_explicit_target(self):
        # Revisit Bambu in the same process to catch leaked target state.
        for slicer, version in (*TARGETS, TARGETS[0]):
            with self.subTest(target=slicer):
                result = json.loads(fatcat.compose_model_metadata(
                    json.dumps(project()), json.dumps(model_request(slicer, version)),
                ))
                root = {item["name"]: item["value"] for item in result["root_model"]["metadata"]}
                parts = {
                    item["path"]: item["content"]
                    for item in result["parts"]
                    if "content" in item
                }
                headers = {
                    item.attrib["key"]: item.attrib["value"]
                    for item in ET.fromstring(parts["Metadata/slice_info.config"])
                    .findall("header/header_item")
                }
                if slicer == "OrcaSlicer":
                    self.assertEqual(root["Application"], "BambuStudio-02.08.01.55")
                    self.assertEqual(root["OrcaSlicer"], version)
                    self.assertEqual(headers["X-BBL-Client-Version"], "02.08.01.55")
                    self.assertEqual(headers["OrcaSlicer-Version"], version)
                else:
                    self.assertEqual(root["Application"], "BambuStudio-" + version)
                    self.assertNotIn("OrcaSlicer", root)
                    self.assertNotIn("OrcaSlicer-Version", headers)
                self.assertEqual(root["BambuStudio:3mfVersion"], "1")
                part = ET.fromstring(parts["Metadata/model_settings.config"]).find("object/part")
                self.assertEqual(part.attrib["id"], "11")
                self.assertEqual(part.find("metadata[@key='extruder']").attrib["value"], "1")
                tail_part = ET.fromstring(parts["Metadata/model_settings.config"]).find("object/part[@id='42']")
                self.assertEqual(tail_part.find("metadata[@key='extruder']").attrib["value"], "3")

    def test_missing_unknown_and_wrong_version_targets_do_not_choose_bambu(self):
        for composer, request in (
            (fatcat.compose_project_settings, project_request("BambuStudio", "02.09.02.62")),
            (fatcat.compose_model_metadata, model_request("BambuStudio", "02.09.02.62")),
        ):
            for change in ({"slicer_id": "Unknown"}, {"application_version": "0.0"}):
                invalid = {**request, **change}
                with self.subTest(composer=composer.__name__, change=change):
                    with self.assertRaisesRegex(ValueError, "metadata target"):
                        composer(json.dumps(project()), json.dumps(invalid))
            for missing_key in ("slicer_id", "application_version"):
                invalid = {
                    key: value for key, value in request.items()
                    if key != missing_key
                }
                with self.subTest(composer=composer.__name__, missing=missing_key):
                    with self.assertRaises(ValueError):
                        composer(json.dumps(project()), json.dumps(invalid))


if __name__ == "__main__":
    unittest.main()
