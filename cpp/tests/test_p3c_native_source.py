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


class P3CNativeSourceTests(unittest.TestCase):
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
        petg = request(kinds=["PETG"])
        pla = request()
        single = [fatcat.compose_project_settings(r)["project_settings"] for r in (petg, pla)]
        joined = request(kinds=["PETG"] * 6 + ["PLA"])
        settings = fatcat.compose_project_settings(joined)["project_settings"]
        for key in ("filament_settings_id", "filament_type", "nozzle_temperature",
                    "filament_flow_ratio", "filament_dev_ams_drying_ams_limitations"):
            self.assertEqual(settings[key], single[0][key] * 6 + single[1][key], key)
        overflow = request(kinds=["PETG"] * 7 + ["PLA"])
        plan = fatcat.resolve_project_materials(overflow)
        self.assertFalse(plan["ready"])
        self.assertIn("tool_capacity_exceeded", [issue["code"] for issue in plan["issues"]])
        with self.assertRaisesRegex(fatcat.ProjectValidationError, "8 material slots for 7 physical tools"):
            fatcat.compose_project_settings(overflow)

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
