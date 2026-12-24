"""Bambu P3C native hardware, bed selection and independent material slots."""

import json
import unittest
from xml.etree import ElementTree

import fatcat_metadata as fatcat
from test_target_selection import model_request


def request(diameter="0.4", kinds=("PLA",)):
    return {
        "project_source": "fatcat_native", "slicer_id": "BambuStudio",
        "application_version": "02.09.02.62", "machine_uid": "bambu-lab:p3c",
        "nozzle_uid": f"nozzle:{diameter}mm",
        "source_materials": [{"name": f"Colour {i + 1}", "material_type": kind,
                              "colour": f"#{i + 1:02X}2244"}
                             for i, kind in enumerate(kinds)],
    }


def snapmaker_u1_request(count, slicer="SnapmakerOrca", application_version="2.4.2"):
    return {
        "project_source": "fatcat_native", "slicer_id": slicer,
        "application_version": application_version, "machine_uid": "snapmaker:u1",
        "nozzle_uid": "nozzle:0.4mm", "build_plate_uid": "plate:textured-pei",
        "source_materials": [
            {"name": f"U1 Colour {index + 1}", "material_type": "PLA",
             "colour": f"#{(index * 0x123457 + 0x102030) & 0xFFFFFF:06X}"}
            for index in range(count)
        ],
    }


def inventory_model_requests(project):
    single = model_request("BambuStudio", "02.09.02.62")
    single["parts"][1]["material_index"] = 1
    parts = fatcat.compose_model_metadata(project, single)["parts"]
    source_xml = next(p["content"] for p in parts if p["role"] == "model_settings")
    merged = {key: single[key] for key in ("slicer_id", "application_version", "plate", "component_inputs")}
    merged["objects"] = [{
        "model_index": i + 1, "assembly_id": 8 + i, "source_assembly_id": 7,
        "instance_id": "0", "identify_id": str(i + 1), "face_count": 12,
        "parts": [{"part_id": 100 + i, "source_part_id": part["part_id"]}],
        "source_slot_output_indexes": [0, 1], "source_model_settings_xml": source_xml,
        "source_root_metadata": {"Application": "BambuStudio-02.09.02.62"},
        "transform": [1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0], "offset_mm": [0, 0, 0],
    } for i, part in enumerate(single["parts"])]
    return {"single": single, "merged": merged}


def written_inventory(project, model, encoding):
    if encoding == "json":
        result = json.loads(fatcat.compose_model_metadata(json.dumps(project), json.dumps(model)))
    else:
        result = fatcat.compose_model_metadata(project, model)
    return json.loads(next(p["content"] for p in result["parts"] if p["role"] == "project_settings"))


class P3CNativeSourceTests(unittest.TestCase):
    def test_completed_inventory_is_serialized_by_all_four_entry_points(self):
        base = fatcat.compose_project_settings(request("0.2", ("PLA", "PLA")))["project_settings"]
        models = inventory_model_requests(base)
        for slots, diameters, heads, expected_slots, expected_diameters in (
            ([0, 6], None, [7, 1], ["0", "6"], ["0.2", "0.2"]),
            ([0, 6], ["0.20"], [7, 1], ["0", "6"], ["0.2", "0.2"]),
            (None, [], [2, 1], ["0", "1"], ["0.2", "0.2"]),
            ([], ["0.200", "0.6"], [2, 1], ["0", "1"], ["0.200", "0.6"]),
            (["6"], [0.2, 0.6], [2, 1], ["0", "1"], ["0.2", "0.6"]),
            (["6", "3", "0"], [None], [2, 1], ["0", "1"], ["0.2", "0.2"]),
        ):
            project = {**base, "extruder_nozzle_count": [2], "extruder_nozzle_volume_type": ["High Flow", "Standard"]}
            for key, values in (("extruder_nozzle_slot", slots), ("extruder_nozzle_diameter", diameters)):
                if values is None:
                    project.pop(key, None)
                else:
                    project[key] = values
            for path, model in models.items():
                model = {**model, "plate": {**model["plate"], "filament_maps": heads}}
                for encoding in ("dict", "json"):
                    with self.subTest(slots=slots, diameters=diameters, path=path, encoding=encoding):
                        out = written_inventory(project, model, encoding)
                        self.assertEqual(out["extruder_nozzle_slot"], expected_slots)
                        self.assertEqual(out["extruder_nozzle_diameter"], expected_diameters)
                        self.assertEqual(out["extruder_nozzle_count"], ["2"])
                        self.assertEqual(out["extruder_nozzle_volume_type"], ["High Flow", "Standard"])
                        self.assertEqual(out["filament_nozzle_map"], [str(head - 1) for head in heads])
                        self.assertEqual(out["filament_volume_map"], ["0", "1"])

    def test_typed_changer_options_and_missing_nominal_diameter_use_native_strings(self):
        base = fatcat.compose_project_settings(request("0.2", ("PLA", "PLA")))["project_settings"]
        model = inventory_model_requests(base)["single"]
        model["plate"]["filament_maps"] = [7, 1]
        for nominal, expected in ((0.2, "0.2"), (None, "0.20"), ("nil", "0.20")):
            with self.subTest(nominal=nominal):
                project = {**base, "handle_hotend_as_extruder": True, "extruder_max_nozzle_count": [7],
                           "nozzle_diameter": [nominal], "extruder_nozzle_count": [2], "extruder_nozzle_slot": [0, 6],
                           "extruder_nozzle_volume_type": ["Standard"] * 2, "extruder_nozzle_diameter": ["0.20"]}
                out = written_inventory(project, model, "dict")
                self.assertEqual(out["handle_hotend_as_extruder"], "1")
                self.assertEqual(out["extruder_max_nozzle_count"], ["7"])
                self.assertEqual(out["nozzle_diameter"], [expected])
                self.assertEqual(out["extruder_nozzle_diameter"], [expected, expected])

    def test_conflicting_or_invalid_inventory_diameters_fail_at_all_four_entry_points(self):
        base = fatcat.compose_project_settings(request("0.2", ("PLA", "PLA")))["project_settings"]
        models = inventory_model_requests(base)
        for nominal, entries in (
            ("0.2", ["0.6"]), ("0.2", ["0.2", "0.2", "0.4"]), (None, []), (None, ["0.2", "0.6"]),
            ("0.2", ["0", "0.2"]), ("0.2", ["-0.4"]), ("0.2", ["0.2", None]),
            ("0.2", ["nan", "0.2"]), ("0.2", ["0.4mm"]), ("0.2", "0.2"),
        ):
            project = {**base, "nozzle_diameter": [nominal], "extruder_nozzle_count": ["2"],
                       "extruder_nozzle_volume_type": ["Standard", "High Flow"], "extruder_nozzle_diameter": entries}
            for path, model in models.items():
                model = {**model, "plate": {**model["plate"], "filament_maps": [1, 2]}}
                for encoding in ("dict", "json"):
                    with self.subTest(nominal=nominal, entries=entries, path=path, encoding=encoding):
                        with self.assertRaisesRegex(ValueError, "extruder_nozzle_diameter"):
                            written_inventory(project, model, encoding)

    def test_manual_maps_follow_installed_physical_slots(self):
        base = fatcat.compose_project_settings(request("0.6", ("PLA", "PLA")))["project_settings"]
        standard, high = "Standard", "High Flow"
        for slots, types, heads, expected in (
            (["6", "0", "1", "2", "3", "4", "5"], [high] + [standard] * 6, [7, 1], ["1", "0"]),
            (["0", "6"], [standard, standard], [7, 1], ["0", "0"]),
            (["0", "6"], [standard, high], [1, 1], ["0", "0"]),
            (["6"], [high], [7, 7], ["1", "1"]),
            # The native inventory parser assigns records in order, including repeated slot IDs.
            (["6", "0", "6"], [standard, standard, high], [7, 1], ["1", "0"]),
            (None, [high, standard], [2, 1], ["0", "1"]),
            (["6"], [high, standard], [2, 1], ["0", "1"]),
        ):
            project = {**base, "extruder_nozzle_count": [str(len(types))],
                       "extruder_nozzle_volume_type": types, "extruder_nozzle_diameter": ["0.6"] * len(types)}
            if slots is None:
                project.pop("extruder_nozzle_slot", None)
            else:
                project["extruder_nozzle_slot"] = slots
            for path, model in inventory_model_requests(project).items():
                with self.subTest(path=path, slots=slots, heads=heads):
                    model = {**model, "plate": {**model["plate"], "filament_maps": heads}}
                    parts = {p["role"]: p["content"] for p in fatcat.compose_model_metadata(project, model)["parts"]
                             if "content" in p}
                    written = json.loads(parts["project_settings"])
                    expected_slots = (slots if slots is not None and len(slots) == len(types)
                                      else [str(i) for i in range(len(types))])
                    self.assertEqual(written["extruder_nozzle_slot"], expected_slots)
                    self.assertEqual(written["filament_nozzle_map"], [str(h - 1) for h in heads])
                    self.assertEqual(written["filament_volume_map"], expected)
                    self.assertEqual(written["filament_map"], ["1", "1"])
                    plate = ElementTree.fromstring(parts["model_settings"]).find("plate")
                    for key, value in (("filament_map_mode", "Nozzle Manual"), ("filament_maps", "1 1"),
                                       ("filament_volume_maps", " ".join(expected))):
                        self.assertEqual([m.get("value") for m in plate.findall(f"metadata[@key='{key}']")], [value])

    def test_uninstalled_physical_head_reports_the_material_and_inventory(self):
        project = fatcat.compose_project_settings(request("0.2", ("PLA", "PLA")))["project_settings"]
        project.update(extruder_nozzle_count=["2"], extruder_nozzle_slot=["0", "6"],
                       extruder_nozzle_volume_type=["Standard"] * 2, extruder_nozzle_diameter=["0.2"] * 2)
        for path, model in inventory_model_requests(project).items():
            model = {**model, "plate": {**model["plate"], "filament_maps": [7, 2]}}
            for encoding in ("dict", "json"):
                with self.subTest(path=path, encoding=encoding):
                    args = (project, model) if encoding == "dict" else (json.dumps(project), json.dumps(model))
                    with self.assertRaises(fatcat.ProjectValidationError) as exc:
                        fatcat.compose_model_metadata(*args)
                    detail = exc.exception.detail
                    self.assertEqual(detail["kind"], "hotend_not_installed")
                    self.assertEqual(detail["field"], "plate.filament_maps")
                    self.assertEqual(detail["material_slot"], 2)
                    self.assertEqual(detail["requested_head"], 2)
                    self.assertEqual(detail["installed_heads"], [1, 7])

    def test_inventory_records_must_match_installed_count_and_physical_capacity(self):
        project = fatcat.compose_project_settings(request("0.4", ("PLA", "PLA")))["project_settings"]
        model = inventory_model_requests(project)["single"]
        model["plate"]["filament_maps"] = [1, 1]
        for fields, expected in (
            ({"extruder_nozzle_count": ["2"]}, "extruder_nozzle_volume_type"),
            ({"extruder_nozzle_slot": ["7", "0", "1", "2", "3", "4", "5"]}, "extruder_nozzle_slot"),
        ):
            with self.subTest(field=expected), self.assertRaisesRegex(ValueError, expected):
                fatcat.compose_model_metadata({**project, **fields}, model)

    def test_all_nozzles_preserve_native_variants_volume_and_seven_slot_inventory(self):
        for diameter, height in (("0.2", "0.1"), ("0.4", "0.2"), ("0.6", "0.3"), ("0.8", "0.4")):
            with self.subTest(diameter=diameter):
                selected = request(diameter, ["PLA"] * 7)
                project = fatcat.compose_project_settings(selected)["project_settings"]
                self.assertEqual(project["printer_model"], "Bambu Lab P3C")
                self.assertEqual(project["nozzle_diameter"], [diameter])
                self.assertEqual(project["layer_height"], height)
                self.assertEqual(project["handle_hotend_as_extruder"], "1")
                self.assertEqual(project["ams_nozzle_idx"], ["0"])
                self.assertEqual(project["extruder_max_nozzle_count"], ["7"])
                self.assertEqual(project["extruder_nozzle_count"], ["7"])
                self.assertEqual(project["extruder_nozzle_volume_type"], ["Standard"] * 7)
                self.assertEqual(project["extruder_nozzle_diameter"], [diameter] * 7)
                self.assertEqual(project["extruder_nozzle_stats"], ["Standard#7"])
                self.assertEqual(project["default_nozzle_volume_type"], ["Standard"])
                variants = ["Direct Drive Standard", "Direct Drive High Flow"]
                if diameter != "0.2":
                    variants.append("Direct Drive TPU285")
                self.assertEqual(project["printer_extruder_variant"], variants)
                self.assertEqual(project["nozzle_volume"], ["125.9"] * len(variants))
                self.assertEqual(project["curr_bed_type"], "Textured PEI Plate")

    def test_build_plate_policy_and_material_compatibility(self):
        selected = request()
        options = fatcat.list_project_options(selected)
        offered = {p["build_plate_uid"] for p in options["build_plates"]}
        self.assertEqual(offered, {"plate:textured-pei", "plate:supertack", "plate:engineering"})
        for uid in ("plate:cool", "plate:smooth-pei", "plate:3d-effect"):
            with self.subTest(uid=uid), self.assertRaises(ValueError):
                fatcat.list_project_options({**selected, "build_plate_uid": uid})
            with self.assertRaises(ValueError):
                fatcat.compose_project_settings({**selected, "build_plate_uid": uid})
        for uid in offered:
            options = fatcat.list_project_options({**selected, "build_plate_uid": uid})
            profiles = [p for p in options["filament_profiles"] if uid in p["supported_build_plate_uids"]]
            self.assertTrue(profiles, uid)

    def test_independent_coating_consumes_a_slot_and_preserves_each_thermal_group(self):
        for machine in ("p3c", "h2d"):
            with self.subTest(machine=machine):
                def settings(kinds):
                    selected = request(kinds=kinds)
                    selected["machine_uid"] = f"bambu-lab:{machine}"
                    return fatcat.compose_project_settings(selected)["project_settings"]

                petg, pla = settings(["PETG"]), settings(["PLA"])
                joined = settings(["PETG"] * 7 + ["PLA"])
                for key in ("filament_settings_id", "filament_type", "nozzle_temperature",
                            "filament_flow_ratio", "filament_dev_ams_drying_ams_limitations"):
                    self.assertEqual(joined[key], petg[key] * 7 + pla[key], key)
                self.assertEqual(joined["enable_prime_tower"], "1")

    def test_ams_material_slots_are_independent_of_installed_tools(self):
        for machine, diameters, tools in (
            ("p3c", ("0.2", "0.4"), 7), ("h3c", ("0.2", "0.4"), 9),
            ("h2c", ("0.4",), None), ("h2d", ("0.4",), None),
        ):
            for diameter in diameters:
                for count in (8, 12, 16):
                    with self.subTest(machine=machine, diameter=diameter, count=count):
                        selected = request(diameter, ["PLA"] * count)
                        selected["machine_uid"] = f"bambu-lab:{machine}"
                        selected["build_plate_uid"] = "plate:supertack"
                        selected["source_materials"][-1].update(name="Transparent Coating", colour="#E0E0E0")
                        plan = fatcat.resolve_project_materials(selected)
                        self.assertEqual(plan["issues"], [])
                        self.assertTrue(plan["ready"])
                        project = fatcat.compose_project_settings(selected)["project_settings"]
                        self.assertEqual(len(project["filament_settings_id"]), count)
                        self.assertEqual(project["filament_colour"][-1], "#E0E0E0")
                        if tools is not None:
                            self.assertEqual(project["extruder_nozzle_count"], [str(tools)])
                            if count > tools:
                                units = (count - tools + 3) // 4
                                self.assertEqual(project["extruder_ams_count"], [f"1#0|4#{units}"])

    def test_external_ams_capacity_boundary(self):
        for machine, first_ams_count, maximum in (("p3c", 11, 23), ("h3c", 13, 25)):
            for count, inventory in ((first_ams_count, "1#0|4#1"),
                                     (maximum, "1#0|4#4"), (maximum + 1, None)):
                with self.subTest(machine=machine, count=count):
                    selected = request(kinds=["PLA"] * count)
                    selected.update(machine_uid=f"bambu-lab:{machine}", build_plate_uid="plate:supertack")
                    plan = fatcat.resolve_project_materials(selected)
                    if inventory is not None:
                        self.assertTrue(plan["ready"])
                        self.assertEqual(plan["issues"], [])
                        project = fatcat.compose_project_settings(selected)["project_settings"]
                        self.assertEqual(len(project["filament_settings_id"]), count)
                        self.assertEqual(project["extruder_ams_count"], [inventory])
                    else:
                        self.assertFalse(plan["ready"])
                        issue, = plan["issues"]
                        self.assertEqual(issue["code"], "tool_capacity_exceeded")
                        self.assertIsNone(issue["material_index"])
                        self.assertIn(str(maximum), issue["message"])
                        with self.assertRaises(fatcat.ProjectValidationError):
                            fatcat.compose_project_settings(selected)

    def test_imported_project_cannot_exceed_external_ams_capacity(self):
        selected = request(kinds=["PLA"] * 24)
        at_limit = {**selected, "source_materials": selected["source_materials"][:23]}
        project = fatcat.compose_project_settings(at_limit)["project_settings"]
        overrides = {key: value for key, value in selected.items() if key != "project_source"}
        overrides.update(hardware_mode="preserve_source", filament_slot_mode="compact",
                         filament_source_slots=[*range(23), 22])
        with self.assertRaisesRegex(fatcat.ProjectValidationError, "23"):
            fatcat.compose_project_settings(project, overrides)

    def test_snapmaker_u1_keeps_four_physical_tools_with_unlimited_material_slots(self):
        for slicer, version in (("SnapmakerOrca", "2.4.2"), ("OrcaSlicer", "2.5.3")):
            for count in (4, 8, 16, 32):
                with self.subTest(slicer=slicer, count=count):
                    selected = snapmaker_u1_request(count, slicer, version)
                    plan = fatcat.resolve_project_materials(selected)
                    self.assertTrue(plan["ready"], plan["issues"])
                    self.assertEqual(plan["issues"], [])
                    project = fatcat.compose_project_settings(selected)["project_settings"]
                    for key in ("filament_settings_id", "filament_colour", "filament_type",
                                "filament_vendor"):
                        self.assertEqual(len(project[key]), count, key)
                    expected_temperature_slots = count if slicer == "SnapmakerOrca" else count * 2
                    self.assertEqual(len(project["nozzle_temperature"]), expected_temperature_slots)
                    if slicer == "OrcaSlicer":
                        self.assertEqual(
                            len(project["flush_volumes_matrix"]),
                            len(project["flush_volumes_vector"]) ** 2,
                        )
                    self.assertEqual(len(project["nozzle_diameter"]), 4)
                    self.assertEqual(len(project["extruder_colour"]), 4)
                    self.assertEqual(len(project["extruder_offset"]), 4)
                    self.assertEqual(project["single_extruder_multi_material"], "0")
                    self.assertEqual(project["enable_prime_tower"], "1")
                    self.assertGreater(float(project["prime_tower_width"]), 0)

    def test_prusa_fixed_tool_capacity_with_native_profile_names(self):
        selected = request(kinds=["PLA"] * 6)
        names = ["Prusament PLA @XL 0.4"] * 5
        selected.update(slicer_id="PrusaSlicer", application_version="3.0.0-alpha15",
                        machine_uid="prusa:xl-5t", build_plate_uid="prusa-sheet:satin",
                        native_filament_profile_names=names)
        plan = fatcat.resolve_project_materials(selected)
        self.assertFalse(plan["ready"])
        issue, = plan["issues"]
        self.assertEqual(issue["code"], "tool_capacity_exceeded")
        self.assertIsNone(issue["material_index"])
        selected["source_materials"].pop()
        self.assertTrue(fatcat.resolve_project_materials(selected)["ready"])
        selected["native_filament_profile_names"] = names[:-1]
        with self.assertRaisesRegex(ValueError, "match native capacity"):
            fatcat.resolve_project_materials(selected)

    def test_fixed_tool_capacity_reports_a_group_issue(self):
        for slicer, version, machine, limit in (
            ("PrusaSlicer", "3.0.0-alpha15", "prusa:xl-5t", 5),
        ):
            with self.subTest(slicer=slicer, machine=machine):
                selected = request(kinds=["PLA"] * (limit + 1))
                selected.update(slicer_id=slicer, application_version=version, machine_uid=machine)
                plan = fatcat.resolve_project_materials(selected)
                self.assertFalse(plan["ready"])
                issue, = plan["issues"]
                self.assertEqual(issue["code"], "tool_capacity_exceeded")
                self.assertIsNone(issue["material_index"])
                self.assertIn(f"{limit} physical tools", issue["message"])
                with self.assertRaises(ValueError):
                    fatcat.compose_project_settings(selected)

    def test_generic_petg_uses_native_fin_temperature_default_beside_pla(self):
        mixed = request(kinds=["PLA", "PETG"])
        mixed["source_materials"][1]["native_filament_profile_name"] = "Generic PETG @BBL P3C"
        project = fatcat.compose_project_settings(mixed)["project_settings"]
        self.assertEqual(project["nozzle_temperature"], ["220", "220", "255", "255"])
        self.assertEqual(project["fins_extrude_safe_temp"][-1], "0")

    def test_manual_head_mapping_and_shared_coating_leave_material_settings_intact(self):
        selected = request(kinds=["PLA"] * 7)
        project = fatcat.compose_project_settings(selected)["project_settings"]
        model = model_request(selected["slicer_id"], selected["application_version"])
        # Two parts can reference one palette slot without allocating another material.
        for part in model["parts"]:
            part["material_index"] = 6
        model["plate"]["filament_maps"] = [7, 6, 5, 4, 3, 2, 1]
        result = fatcat.compose_model_metadata(project, model)
        parts = {p["role"]: p["content"] for p in result["parts"] if "content" in p}
        stored = json.loads(parts["project_settings"])
        self.assertEqual(stored["filament_nozzle_map"], list("6543210"))
        self.assertEqual(stored["filament_volume_map"], ["0"] * 7)
        self.assertEqual(stored["filament_map"], ["1"] * 7)
        for key in ("filament_settings_id", "filament_colour", "nozzle_temperature", "filament_flow_ratio"):
            self.assertEqual(stored[key], project[key])
        xml = ElementTree.fromstring(parts["model_settings"])
        plate = {m.get("key"): m.get("value") for m in xml.findall("./plate/metadata")}
        self.assertEqual(plate["filament_map_mode"], "Nozzle Manual")
        self.assertEqual(plate["filament_maps"], "1 1 1 1 1 1 1")
        self.assertEqual(plate["filament_volume_maps"], "0 0 0 0 0 0 0")
        self.assertEqual([m.get("value") for m in xml.findall("./object/part/metadata[@key='extruder']")], ["7", "7"])
        model["plate"]["filament_maps"][0] = 8
        with self.assertRaisesRegex(ValueError, "1 to 7"):
            fatcat.compose_model_metadata(project, model)
