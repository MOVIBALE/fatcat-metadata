"""Native material defaults must cover every tool used by the slicer."""

import copy
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

import fatcat_metadata as fatcat


def request(machine="creator-5", nozzle="0.4"):
    return {
        "project_source": "fatcat_native", "slicer_id": "FlashStudio",
        "application_version": "1.7.23", "machine_uid": "flashforge:" + machine,
        "nozzle_uid": "nozzle:" + nozzle + "mm", "build_plate_uid": "plate:textured-pei",
        "source_materials": [{"name": f"PLA {i}", "material_type": "PLA", "colour": colour}
                             for i, colour in enumerate(("#FFFFFF", "#FF0000", "#FFFF00", "#0000FF"))],
        "process_settings": {"layer_height": "0.08"},
    }


def template_request(slots, hardware_mode="preserve_source"):
    result = request()
    result.pop("project_source")
    result.update(hardware_mode=hardware_mode, material_mode="preserve_template",
                  preserve_source_material_settings=True, filament_slot_mode="compact",
                  default_filament_source_slot=slots[0],
                  filament_source_slots=slots,
                  source_materials=[result["source_materials"][i] for i in slots])
    result["filament_colour"] = [material["colour"] for material in result["source_materials"]]
    return result


def orca_request(machine, nozzle, materials):
    return {
        "project_source": "fatcat_native", "slicer_id": "OrcaSlicer",
        "application_version": "2.5.3", "machine_uid": f"bambu-lab:{machine}",
        "nozzle_uid": f"nozzle:{nozzle}mm", "build_plate_uid": "plate:textured-pei",
        "hardware_mode": "preserve_source", "material_mode": "preserve_template",
        "filament_slot_mode": "preserve", "preserve_source_material_settings": True,
        "source_materials": [{"name": f"Material {i}", "material_type": kind, "colour": "#123456"}
                             for i, kind in enumerate(materials)],
    }


class NativeMaterialArrayTests(unittest.TestCase):
    def test_orca_builtin_variants_roundtrip_with_two_physical_nozzles(self):
        for count in (1, 4, 8):
            with self.subTest(count=count):
                request = orca_request("h2d", "0.4", ["PLA"] * count)
                project = fatcat.compose_project_settings(request)["project_settings"]
                expected = {
                    "filament_self_index": [str(i + 1) for i in range(count) for _ in range(3)],
                    "long_retractions_when_ec": ["1"] * (3 * count),
                    "retraction_distances_when_ec": ["10"] * (3 * count),
                    "volumetric_speed_coefficients": ["0 0 0 0 0 0"] * (3 * count),
                }
                # Give each slot a distinct flush pair so exchanging axes is observable.
                project["flush_volumes_vector"] = [str(i + 10) for i in range(2 * count)]
                selector = dict(request)
                del selector["project_source"]
                raw, target = json.dumps(project), json.dumps(selector)
                self.assertEqual(json.loads(fatcat.read_project_layout(raw, target))["extruder_count"], 2)
                slots = json.loads(fatcat.read_project_material_slots(raw, "<config/>", target))
                self.assertEqual([s["material_id"] for s in slots], project["filament_ids"])
                output = fatcat.compose_project_settings(project, selector)["project_settings"]
                for key, values in {**expected, "flush_volumes_vector": project["flush_volumes_vector"]}.items():
                    self.assertEqual(project[key], values, key)
                    self.assertEqual(output[key], values, key)

    def test_orca_a1_mixed_materials_ignore_unregistered_profile_conflicts(self):
        for nozzle in ("0.2", "0.4", "0.6", "0.8"):
            with self.subTest(nozzle=nozzle):
                request = orca_request("a1", nozzle, ["PLA", "PETG"])
                self.assertTrue(fatcat.resolve_project_materials(request)["ready"])
                project = fatcat.compose_project_settings(request)["project_settings"]
                self.assertEqual(project["filament_type"], ["PLA", "PETG"])
                self.assertEqual(len(project["retraction_distances_when_ec"]), len(project["filament_self_index"]))
                # Once saved in a user project, the same opaque key is owned by that project.
                project["pre_start_fan_time"] = ["7", "9", "11"]
                del request["project_source"]
                imported = fatcat.compose_project_settings(project, request)["project_settings"]
                self.assertEqual(imported["pre_start_fan_time"], ["7", "9", "11"])

    def test_unequal_preset_widths_keep_retractions_and_flush_pairs_on_their_own_axes(self):
        request = orca_request("a1", "0.2", ["PLA", "PETG"])
        with tempfile.TemporaryDirectory() as tmp:
            data = Path(tmp) / "fatcat_metadata_data"
            shutil.copytree(Path(fatcat.__file__).parent / data.name, data)
            root = data / "native_project_sources"
            index = json.loads((root / "source-index.json").read_text(encoding="utf-8"))
            source = next(row for row in index["sources"] if all(row[key] == request[key]
                          for key in ("slicer_id", "nozzle_uid", "machine_uid")))
            paths = {p["name"]: root / p["path"] for p in source["filament_profile_options"] if "path" in p}
            names = [f"Bambu {kind} Basic @BBL A1 0.2 nozzle" for kind in ("PLA", "PETG")]
            pla, petg = [json.loads(paths[name].read_text(encoding="utf-8")) for name in names]
            pla.update(filament_extruder_variant=["Standard", "High flow", "Third"],
                       long_retractions_when_ec=["0", "1", "1"], retraction_distances_when_ec=["7", "8", "9"],
                       flush_volumes_vector=["21", "32"], filament_extruder_id=["1", "2"],
                       slow_down_min_speed=["20", "20", "20"])
            petg.update(long_retractions_when_ec=["1"], retraction_distances_when_ec=["4"],
                        flush_volumes_vector=["43", "54"], filament_extruder_id=["3"], slow_down_min_speed=["10"])
            paths[names[0]].write_text(json.dumps(pla), encoding="utf-8")
            paths[names[1]].write_text(json.dumps(petg), encoding="utf-8")
            with patch.object(fatcat, "__file__", str(data.parent / "fatcat_metadata.so")):
                project = fatcat.compose_project_settings(request)["project_settings"]
                self.assertEqual(project["filament_self_index"], ["1", "1", "1", "2"])
                self.assertEqual(project["long_retractions_when_ec"], ["0", "1", "1", "1"])
                self.assertEqual(project["retraction_distances_when_ec"], ["7", "8", "9", "4"])
                self.assertEqual(project["flush_volumes_vector"], ["21", "32", "43", "54"])
                self.assertEqual(project["slow_down_min_speed"], ["20", "10"])
                self.assertNotIn("filament_extruder_id", project)  # Orca G-code placeholder only.

                pla["slow_down_min_speed"] = ["20", "25", "20"]
                paths[names[0]].write_text(json.dumps(pla), encoding="utf-8")
                with self.assertRaisesRegex(fatcat.ProjectValidationError, "slow_down_min_speed"):
                    fatcat.compose_project_settings(request)
                pla["slow_down_min_speed"] = ["20", "20", "20"]

                # The same total length with the wrong per-preset partition must fail.
                pla["retraction_distances_when_ec"] = ["7", "8"]
                petg["retraction_distances_when_ec"] = ["9", "4"]
                paths[names[0]].write_text(json.dumps(pla), encoding="utf-8")
                paths[names[1]].write_text(json.dumps(petg), encoding="utf-8")
                with self.assertRaisesRegex(fatcat.ProjectValidationError, "retraction_distances_when_ec"):
                    fatcat.compose_project_settings(request)

                pla.update(retraction_distances_when_ec=["7", "8", "9"], layer_height="0.12")
                petg.update(retraction_distances_when_ec=["4"], layer_height="0.16")
                paths[names[0]].write_text(json.dumps(pla), encoding="utf-8")
                paths[names[1]].write_text(json.dumps(petg), encoding="utf-8")
                with self.assertRaisesRegex(fatcat.ProjectValidationError, "non-material setting 'layer_height'"):
                    fatcat.compose_project_settings(request)

    def test_native_multitool_defaults_cover_every_material(self):
        for machine, nozzle in (("creator-5", "0.4"), ("creator-5-pro", "0.4"),
                                ("creator-5", "0.25"), ("ad5x", "0.4")):
            with self.subTest(machine=machine, nozzle=nozzle):
                project = fatcat.compose_project_settings(request(machine, nozzle))["project_settings"]
                self.assertEqual(project["filament_change_length"], ["0"] * 4)

    def test_imported_missing_empty_and_singleton_arrays_are_completed_before_selection(self):
        project = fatcat.compose_project_settings(request())["project_settings"]
        for source_value, expected in ((None, ["0", "0"]), ([], ["0", "0"]),
                                       (["7"], ["7", "7"]),
                                       (["1", "2", "3", "4"], ["4", "1"])):
            for mode in ("preserve_source", "target_binding"):
                with self.subTest(value=source_value, mode=mode):
                    source = copy.deepcopy(project)
                    if mode == "target_binding":
                        # Native re-save expands process/material/printer markers.
                        source["different_settings_to_system"] = [
                            source["different_settings_to_system"][0], "", "", "", "", "",
                        ]
                    source.pop("filament_change_length", None)
                    if source_value is not None:
                        source["filament_change_length"] = source_value
                    original = copy.deepcopy(source)
                    result = fatcat.compose_project_settings(source, template_request([3, 0], mode))["project_settings"]
                    self.assertEqual(result["filament_change_length"], expected)
                    self.assertEqual(result["nozzle_temperature"], [project["nozzle_temperature"][i] for i in (3, 0)])
                    self.assertEqual(source, original)

    def test_merge_keeps_custom_lengths_and_completes_missing_source(self):
        selected = request()
        projects = []
        for i in range(4):
            single = {**selected, "source_materials": [selected["source_materials"][i]]}
            project = fatcat.compose_project_settings(single)["project_settings"]
            project.pop("filament_change_length", None)
            if i % 2:
                project["filament_change_length"] = [str(i + 1)]
            projects.append(project)
        selected.pop("project_source")
        selected.update(hardware_mode="preserve_source", material_mode="preserve_template",
                        merge_sources=[{
                            "source_id": str(i),
                            **({"project_settings": project} if i else {}),
                            "slots": [{"source_slot_id": i, "source_slot_index": 0,
                                       "slot_name": f"PLA {i}", "preview_color": selected["source_materials"][i]["colour"],
                                       "material_id": project["filament_settings_id"][0]}],
                        } for i, project in enumerate(projects)])
        result = fatcat.compose_project_settings(projects[0], selected)["project_settings"]
        self.assertEqual(result["filament_change_length"], ["0", "2", "0", "4"])

    def test_partial_slot_arrays_are_not_guessed(self):
        project = fatcat.compose_project_settings(request())["project_settings"]
        project["filament_change_length"] = ["2", "5", "8"]
        with self.assertRaisesRegex(ValueError, "filament_change_length.*unresolved slot shape"):
            fatcat.compose_project_settings(project, template_request([3, 0]))


if __name__ == "__main__":
    unittest.main(verbosity=2)
