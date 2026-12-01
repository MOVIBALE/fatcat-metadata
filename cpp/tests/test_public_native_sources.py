"""Exercise real native printer, process, plate, and material sources."""

import json
import unittest
import shutil
import tempfile
from unittest.mock import patch
from pathlib import Path

import fatcat_metadata as fatcat


TARGETS = (
    ("BambuStudio", "02.09.01.70", "bambu-lab:a1", "plate:textured-pei"),
    ("OrcaSlicer", "2.4.2", "bambu-lab:p1s", "plate:textured-pei"),
    ("QIDIStudio", "02.07.02.73", "qidi:q2", "plate:cool"),
    ("ElegooSlicer", "1.5.3.5", "elegoo:centauri", "plate:cool"),
    ("AnycubicSlicerNext", "2.0.0.6", "anycubic:kobra-2-pro", "plate:cool"),
    ("FlashStudio", "1.7.19", "flashforge:ad5x", "plate:textured-pei"),
    ("SnapmakerOrca", "2.4.1", "snapmaker:u1", "plate:textured-pei"),
)
NOZZLE_UID = "nozzle:0.4mm"
TARGET_FILES = {
    "BambuStudio": "bambu-studio-02.09.01.70.json",
    "OrcaSlicer": "orca-slicer-2.4.2.json",
    "QIDIStudio": "qidi-studio-02.07.02.73.json",
    "ElegooSlicer": "elegoo-slicer-1.5.3.5.json",
    "AnycubicSlicerNext": "anycubic-slicer-next-2.0.0.6.json",
    "FlashStudio": "flash-studio-1.7.19.json",
    "SnapmakerOrca": "snapmaker-orca-2.4.1.json",
}


class PublicNativeSourceTests(unittest.TestCase):
    def test_snapmaker_u1_waits_for_the_selected_tool_at_each_nozzle_size(self):
        materials = {
            "0.2": "Snapmaker PLA Matte @U1 0.2 nozzle",
            "0.4": "Snapmaker PLA Glow @U1 0.4 nozzle",
            "0.6": "Generic PLA @U1 0.6 nozzle",
            "0.8": "Generic PLA @U1 0.8 nozzle",
        }
        for diameter, material in materials.items():
            with self.subTest(diameter=diameter):
                project = fatcat.compose_project_settings({
                    "slicer_id": "SnapmakerOrca", "application_version": "2.4.1",
                    "project_source": "fatcat_native", "machine_uid": "snapmaker:u1",
                    "nozzle_uid": f"nozzle:{diameter}mm", "build_plate_uid": "plate:textured-pei",
                    "source_materials": [{"name": "PLA", "colour": "#FFFFFF",
                                          "native_filament_profile_name": material}],
                })["project_settings"]
                script = project["change_filament_gcode"].replace(r'\"', '"')
                for temperature in ("first_layer_temperature", "temperature"):
                    self.assertIn(f'"M109 S" + {temperature}[next_extruder] + " T" + next_extruder', script)
                if diameter in ("0.2", "0.4"):
                    self.assertEqual(project["filament_flow_step_size"], ["2"])
                    self.assertEqual(project["filament_flow_support"], ["standard", "high_flow"])
                    self.assertEqual(project["filament_minimal_purge_on_wipe_tower"], ["15", "15"])

    def test_snapmaker_mixed_flow_segments_follow_materials_on_template_reorder(self):
        glow = "Snapmaker PLA Glow @U1 0.4 nozzle"
        basic = "Snapmaker PLA Basic @U1"
        materials = [
            {"name": "PLA", "colour": colour, "native_filament_profile_name": name}
            for name, colour in ((glow, "#FFFFFF"), (basic, "#4455FF"))
        ]
        target = {"slicer_id": "SnapmakerOrca", "application_version": "2.4.1",
                  "machine_uid": "snapmaker:u1", "nozzle_uid": NOZZLE_UID,
                  "build_plate_uid": "plate:textured-pei"}
        source = fatcat.compose_project_settings({
            **target, "project_source": "fatcat_native", "source_materials": materials,
        })["project_settings"]
        self.assertEqual(source["filament_flow_step_size"], ["2", "1"])
        self.assertEqual(source["filament_volume_type"], ["standard", "standard"])
        self.assertEqual(source["additional_cooling_fan_speed"][:2], ["80", "100"])
        self.assertEqual(source["filament_flow_ratio"][:2], ["0.97", "0.98"])
        # User templates can use local preset names unknown to the SDK.
        source["filament_settings_id"] = ["Custom Glow", "Custom Basic"]
        # Snapmaker fills a missing project choice with standard when adding a slot.
        source["filament_volume_type"] = ["high_flow"]
        ordered = fatcat.compose_project_settings(source, {
            **target, "hardware_mode": "preserve_source", "material_mode": "preserve_template",
            "preserve_source_material_settings": True, "filament_slot_mode": "compact",
            "default_filament_source_slot": 1, "filament_source_slots": [1, 0],
            "source_materials": list(reversed(materials)),
            "filament_colour": [m["colour"] for m in reversed(materials)],
        })["project_settings"]
        self.assertEqual(ordered["filament_flow_step_size"], ["1", "2"])
        self.assertEqual(ordered["filament_volume_type"], ["standard", "high_flow"])
        self.assertEqual(ordered["filament_flow_support"], ["standard", "standard", "high_flow"])
        for key in ("additional_cooling_fan_speed", "filament_flow_ratio", "nozzle_temperature"):
            self.assertEqual(ordered[key], [source[key][2], *source[key][:2]], key)

    def test_orca_tower_layout_uses_the_process_prime_volume(self):
        selector = {"slicer_id": "OrcaSlicer", "application_version": "2.4.2"}
        settings = fatcat.compose_project_settings({
            **selector, "project_source": "fatcat_native",
            "machine_uid": "bambu-lab:p1s", "nozzle_uid": NOZZLE_UID,
            "build_plate_uid": "plate:textured-pei",
            "source_materials": [
                {"name": f"PLA {index}", "material_type": "PLA", "colour": colour}
                for index, colour in enumerate(("#FFFFFF", "#FF0000", "#FFFF00", "#0000FF"))
            ],
        })["project_settings"]
        self.assertEqual(float(settings["prime_volume"]), 45.0)
        for process_volume, expected in ((None, 45.0), ("22", 22.0), ("76", 76.0)):
            with self.subTest(process_volume=process_volume):
                template = {**settings, "filament_prime_volume": ["30", "30", "30", "30"]}
                if process_volume is None:
                    del template["prime_volume"]
                else:
                    template["prime_volume"] = process_volume
                layout = json.loads(fatcat.read_project_layout(json.dumps(template), json.dumps(selector)))
                self.assertEqual(layout["purge_volume"], expected)

    def test_snapmaker_tower_accounts_for_active_ramming_and_distinct_material_bands(self):
        selector = {"slicer_id": "SnapmakerOrca", "application_version": "2.4.1"}
        project = fatcat.compose_project_settings({
            **selector, "project_source": "fatcat_native", "machine_uid": "snapmaker:u1",
            "nozzle_uid": NOZZLE_UID, "build_plate_uid": "plate:textured-pei",
            "source_materials": [
                {"name": "Glow", "colour": "#FFFFFF",
                 "native_filament_profile_name": "Snapmaker PLA Glow @U1 0.4 nozzle"},
                {"name": "PETG", "colour": "#0000FF",
                 "native_filament_profile_name": "Snapmaker PETG Translucent @U1 0.4 nozzle"},
            ],
        })["project_settings"]

        def layout(**settings):
            return json.loads(fatcat.read_project_layout(
                json.dumps({**project, **settings}), json.dumps(selector)))

        native = layout()
        self.assertEqual(native["filament_change_volume"], 10)
        self.assertTrue(native["tower_cyclic_toolchanges"])
        self.assertFalse(layout(filament_adhesiveness_category=["100", "100"])["tower_cyclic_toolchanges"])
        self.assertEqual(layout(filament_minimal_purge_on_wipe_tower=["15", "15", "72", "72"])["purge_volume"], 72)
        options = {"filament_multitool_ramming_volume": ["10", "55", "40", "80"],
                   "filament_multitool_ramming_flow": ["20", "20", "0", "20"],
                   "filament_multitool_ramming": ["1", "1", "1", "0"]}
        self.assertEqual(layout(**options)["filament_change_volume"], 10)
        high_flow = {**options, "filament_volume_type": ["high_flow", "high_flow"]}
        self.assertEqual(layout(**high_flow)["filament_change_volume"], 55)
        self.assertEqual(layout(**high_flow, single_extruder_multi_material="1")["filament_change_volume"], 0)

    def test_guider_fixed_plate_is_used_by_preflight_and_composition(self):
        request = {
            "project_source": "fatcat_native", "slicer_id": "FlashStudio",
            "application_version": "1.7.19", "machine_uid": "flashforge:guider-3-ultra",
            "nozzle_uid": NOZZLE_UID,
            "source_materials": [{"name": "PLA", "material_type": "PLA", "colour": "#FFFFFF"}],
        }
        fixed = "plate:smooth-pei"
        options = fatcat.list_project_options(request)
        self.assertEqual([p["build_plate_uid"] for p in options["build_plates"]], [fixed])
        plan = fatcat.resolve_project_materials(request)
        self.assertTrue(plan["ready"], plan["issues"])
        self.assertEqual(plan["build_plate_uid"], fixed)
        result = fatcat.compose_project_settings(request)
        self.assertEqual(result["project_settings"]["curr_bed_type"], "High Temp Plate")
        self.assertEqual(result["metadata_defaults"]["sidecar_bed_value"], "hot_plate")
        self.assertEqual(result["project_settings"]["filament_settings_id"], ["Flashforge Generic PLA @G3U"])
        incompatible = {**request, "build_plate_uid": "plate:textured-pei"}
        self.assertFalse(fatcat.resolve_project_materials(incompatible)["ready"])
        with self.assertRaises(ValueError):
            fatcat.compose_project_settings(incompatible)

    @classmethod
    def setUpClass(cls):
        cls.package_root = Path(fatcat.__file__).resolve().parent
        cls.data_root = cls.package_root / "fatcat_metadata_data"
        cls.source_root = cls.data_root / "native_project_sources"
        cls.source_index = json.loads(
            (cls.source_root / "source-index.json").read_text(encoding="utf-8")
        )

    def _target(self, slicer):
        path = self.data_root / "translations" / "targets" / TARGET_FILES[slicer]
        self.assertTrue(path.is_file(), path)
        return json.loads(path.read_text(encoding="utf-8"))

    def _source(self, slicer, version, machine_uid):
        rows = [
            row for row in self.source_index["sources"]
            if row.get("slicer_id") == slicer
            and row.get("application_version") == version
            and row.get("machine_uid") == machine_uid
            and row.get("nozzle_uid") == NOZZLE_UID
        ]
        self.assertEqual(len(rows), 1, (slicer, machine_uid, NOZZLE_UID))
        return rows[0]

    def _orca_builtin_request(self, material):
        return {
            "project_source": "fatcat_native",
            "slicer_id": "OrcaSlicer",
            "application_version": "2.4.2",
            "machine_uid": "bambu-lab:p1s",
            "nozzle_uid": NOZZLE_UID,
            "build_plate_uid": "plate:textured-pei",
            "source_materials": [material],
            "process_settings": {"wall_loops": "1"},
        }

    def test_bambu_native_filament_ids_follow_selected_slots_and_inheritance(self):
        names = [
            "Bambu PLA Matte @BBL A2L 0.4 nozzle",
            "Bambu PLA Basic @BBL A2L 0.4 nozzle",
            "Bambu PLA Matte @BBL A2L 0.4 nozzle",
        ]
        request = {
            "project_source": "fatcat_native",
            "slicer_id": "BambuStudio",
            "application_version": "02.09.01.70",
            "machine_uid": "bambu-lab:a2l",
            "nozzle_uid": NOZZLE_UID,
            "build_plate_uid": "plate:smooth-pei",
            "source_materials": [
                {"name": f"Colour {index}", "colour": colour,
                 "native_filament_profile_name": name}
                for index, (name, colour) in enumerate(zip(
                    names, ["#112233", "#445566", "#778899"]
                ))
            ],
        }
        result = json.loads(fatcat.compose_project_settings(json.dumps(request)))
        project = json.loads(result["project_settings_json"])

        # A2L's unmodified startup G-code indexes this vector. The native IDs
        # are inherited from each preset's base, not its name or setting_id.
        self.assertIn("filament_ids[initial_filament_id]", project["machine_start_gcode"])
        self.assertEqual(project["filament_ids"], ["GFA01", "GFA00", "GFA01"])
        self.assertEqual(project["filament_settings_id"], names)
        self.assertEqual(project["filament_colour"], ["#112233", "#445566", "#778899"])

    def test_seven_targets_round_trip_exact_packaged_sources(self):
        self.assertEqual(self.source_index["schema_version"], 1)
        for slicer, version, machine_uid, expected_plate_uid in TARGETS:
            with self.subTest(slicer=slicer):
                target = self._target(slicer)
                self.assertEqual(target["target_contract"]["slicer_id"], slicer)
                self.assertEqual(
                    target["target_contract"]["application_version"], version
                )
                source = self._source(slicer, version, machine_uid)
                self.assertEqual(
                    source["availability"]["machine"], "available"
                )
                self.assertEqual(source["availability"]["process"], "available")
                self.assertEqual(source["availability"]["material"], "available")

                machine_path = self.source_root / source["machine_profile_path"]
                self.assertTrue(machine_path.is_file(), machine_path)
                machine = json.loads(machine_path.read_text(encoding="utf-8"))
                machine_binding = next(
                    binding for binding in target["machine_bindings"]
                    if binding.get("machine_uid") == machine_uid
                    and binding.get("nozzle_uid") == NOZZLE_UID
                )
                self.assertEqual(
                    machine_binding["source_profile_name"],
                    source["source_machine_profile_name"],
                )
                self.assertEqual(machine_binding["printer_model"], machine["printer_model"])
                self.assertEqual(machine_binding["nozzle_diameter"], machine["nozzle_diameter"])

                catalog = json.loads(fatcat.native_project_source_catalog(slicer))
                self.assertEqual(catalog["application_version"], version)
                catalog_row = next(
                    row for row in catalog["sources"]
                    if row["machine_uid"] == machine_uid
                    and row["nozzle_uid"] == NOZZLE_UID
                )
                self.assertEqual(
                    catalog_row["hardware_settings"]["printer_model"],
                    machine_binding["printer_model"],
                )
                self.assertEqual(
                    catalog_row["hardware_settings"]["nozzle_diameter"],
                    machine_binding["nozzle_diameter"],
                )

                process_options = source["print_profile_options"]
                # The index keeps upstream preferences; the public catalogue
                # resolves an effective default compatible with this machine.
                process_name = catalog_row["default_print_profile_name"]
                process = next(item for item in process_options if item["name"] == process_name)
                self.assertTrue((self.source_root / process["path"]).is_file())
                plate_binding = next(
                    item for item in target["build_plate_bindings"]
                    if item["build_plate_uid"] == expected_plate_uid
                )
                if "supported_build_plate_uids" in machine_binding:
                    self.assertIn(
                        expected_plate_uid,
                        machine_binding["supported_build_plate_uids"],
                    )

                available_materials = [
                    option for option in source["filament_profile_options"]
                    if isinstance(option.get("path"), str)
                    and 'unavailable_reason' not in option
                    and (self.source_root / option["path"]).is_file()
                ]
                self.assertTrue(available_materials)
                selected_materials = available_materials[:2]
                profile_names = [option["name"] for option in selected_materials]
                request = {
                    "project_source": "fatcat_native",
                    "slicer_id": slicer,
                    "application_version": version,
                    "machine_uid": machine_uid,
                    "nozzle_uid": NOZZLE_UID,
                    "build_plate_uid": expected_plate_uid,
                    "source_materials": [
                        {"name": name, "colour": f"#{index + 1:06X}"}
                        for index, name in enumerate(profile_names)
                    ],
                    "native_filament_profile_names": profile_names,
                }
                result = json.loads(fatcat.compose_project_settings(json.dumps(request)))
                composed = json.loads(result["project_settings_json"])
                self.assertEqual(
                    composed["printer_settings_id"], source["source_machine_profile_name"]
                )
                self.assertEqual(composed["print_settings_id"], process_name)
                self.assertEqual(composed["filament_settings_id"], profile_names)
                self.assertEqual(composed["printer_model"], machine_binding["printer_model"])
                self.assertEqual(composed["nozzle_diameter"], machine_binding["nozzle_diameter"])
                self.assertEqual(composed["curr_bed_type"], plate_binding["project_value"])
                self.assertEqual(
                    composed["filament_colour"],
                    [material["colour"] for material in request["source_materials"]],
                )
                selector = {"slicer_id": slicer, "application_version": version}
                for hints in ({}, {"source_slicer": slicer, "source_version": version}):
                    with self.subTest(hints=bool(hints)):
                        selected = json.dumps({**selector, **hints})
                        raw = result["project_settings_json"]
                        layout = json.loads(fatcat.read_project_layout(raw, selected))
                        slots = json.loads(fatcat.read_project_material_slots(raw, "<config/>", selected))
                        self.assertEqual(layout["extruder_count"], len(composed["nozzle_diameter"]))
                        self.assertEqual([s["preview_color"] for s in slots], composed["filament_colour"])

    def test_orca_u1_uses_recorded_process_and_materials_with_native_hardware(self):
        slicer, version, machine_uid, _ = next(
            row for row in TARGETS if row[0] == "SnapmakerOrca"
        )
        orca = self._target("OrcaSlicer")
        source = self._source("OrcaSlicer", "2.4.2", "snapmaker:u1")
        self.assertEqual(source["availability"]["machine"], "available")
        self.assertEqual(source["availability"]["material"], "available")
        self.assertEqual(source["availability"]["process"], "unavailable")
        self.assertFalse(source.get("default_print_profile_name"))
        self.assertTrue(
            any(
                binding.get("machine_uid") == machine_uid
                and binding.get("nozzle_uid") == NOZZLE_UID
                for binding in orca["machine_bindings"]
            )
        )
        request = {
            "project_source": "fatcat_native",
            "slicer_id": "OrcaSlicer",
            "application_version": "2.4.2",
            "machine_uid": "snapmaker:u1",
            "nozzle_uid": NOZZLE_UID,
            "build_plate_uid": "plate:textured-pei",
            "source_materials": [{"name": "Snapmaker PLA", "colour": "#123456"}],
        }
        result = json.loads(fatcat.compose_project_settings(json.dumps(request)))
        project = json.loads(result['project_settings_json'])
        self.assertEqual(result['process_source']['source_application_version'], '2.2.4')
        self.assertEqual(result['material_source']['source_application_version'], '2.2.4')
        self.assertEqual(result['material_source']['filament_settings_id'], ['Snapmaker PLA Basic @U1'])
        self.assertEqual(project['version'], '2.2.4')
        self.assertEqual(project['printer_model'], 'Snapmaker U1')
        self.assertEqual(project['filament_colour'], ['#123456'])
        self.assertEqual(project['print_settings_id'], source['compatibility_project']['source_profile_name'])
        retained = json.loads((self.source_root / source['compatibility_project']['path']).read_text(encoding='utf-8'))['project_settings']
        for key in ('filament_settings_id', 'filament_ids', 'filament_type',
                    'textured_plate_temp', 'textured_plate_temp_initial_layer',
                    'hot_plate_temp', 'hot_plate_temp_initial_layer',
                    'nozzle_temperature', 'nozzle_temperature_initial_layer', 'filament_flow_ratio'):
            self.assertEqual(project[key], retained[key][:1], key)
        request['native_print_profile_name'] = source['compatibility_project']['source_profile_name']
        explicit = fatcat.compose_project_settings(request)
        self.assertEqual(explicit['project_settings'], project)
        self.assertTrue(fatcat.resolve_project_materials(request)['ready'])
        request['native_print_profile_name'] = 'Invented native default'
        with self.assertRaisesRegex(ValueError, 'recorded compatibility'):
            fatcat.compose_project_settings(json.dumps(request))

    def test_omitted_plate_uses_retained_supported_default_material(self):
        request = {"project_source": "fatcat_native", "slicer_id": "OrcaSlicer",
                   "application_version": "2.4.2", "machine_uid": "snapmaker:u1",
                   "nozzle_uid": NOZZLE_UID,
                   "source_materials": [{"name": "PLA", "material_type": "PLA", "colour": "#123456"}]}
        result = json.loads(fatcat.compose_project_settings(json.dumps(request)))
        project = json.loads(result["project_settings_json"])
        self.assertEqual(project["curr_bed_type"], "Textured PEI Plate")
        self.assertEqual(project["textured_plate_temp"], ["65"])
        self.assertEqual(result["material_source"]["source_application_version"], "2.2.4")
        request["native_filament_profile_names"] = ["Snapmaker PLA @U1"]
        with self.assertRaisesRegex(ValueError, "does not support selected build plate"):
            fatcat.compose_project_settings(json.dumps(request))

    def test_retained_material_rejects_an_unsupported_effective_default_plate(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            shutil.copytree(self.data_root, root / "fatcat_metadata_data")
            source = self._source("OrcaSlicer", "2.4.2", "snapmaker:u1")
            path = root / "fatcat_metadata_data/native_project_sources" / source["compatibility_project"]["path"]
            payload = json.loads(path.read_text(encoding="utf-8"))
            count = len(payload["project_settings"]["filament_settings_id"])
            payload["project_settings"]["textured_plate_temp"] = ["0"] * count
            path.write_text(json.dumps(payload), encoding="utf-8")
            request = {"project_source": "fatcat_native", "slicer_id": "OrcaSlicer",
                       "application_version": "2.4.2", "machine_uid": "snapmaker:u1",
                       "nozzle_uid": NOZZLE_UID,
                       "source_materials": [{"name": "PLA", "material_type": "PLA", "colour": "#123456"}]}
            with patch.object(fatcat, "__file__", str(root / "fatcat_metadata.so")):
                selection = fatcat.resolve_project_materials(request)
                self.assertFalse(selection["ready"])
                self.assertIsNone(selection["materials"][0]["selected_profile_name"])
                self.assertNotIn("Snapmaker PLA Basic @U1", [
                    profile["name"] for profile in selection["materials"][0]["profiles"]
                ])
                with self.assertRaises(fatcat.ProjectValidationError) as error:
                    fatcat.compose_project_settings(json.dumps(request))
                self.assertEqual(error.exception.detail, selection)

    def test_available_specific_native_variant_is_selected_without_plain_pla_fallback(self):
        result = json.loads(fatcat.compose_project_settings(json.dumps({
            "project_source": "fatcat_native", "slicer_id": "AnycubicSlicerNext",
            "application_version": "2.0.0.6", "machine_uid": "anycubic:kobra-4",
            "nozzle_uid": "nozzle:0.8mm", "build_plate_uid": "plate:textured-pei",
            "source_materials": [{"name": "White", "material_type": "PLA Silk", "colour": "#FFFFFF"}],
        })))
        project = json.loads(result["project_settings_json"])
        self.assertEqual(project["filament_settings_id"], ["Anycubic PLA Silk @Anycubic Kobra 4 0.8 nozzle"])
        self.assertEqual(result["material_source"]["source_application_version"], "2.0.0.6")

    def test_incompatible_native_material_is_rejected_even_when_explicitly_selected(self):
        for nozzle in ('nozzle:0.4mm', 'nozzle:0.6mm'):
            request = self._orca_builtin_request({'name': 'PLA', 'colour': '#123456'})
            request.update(machine_uid='snapmaker:u1', nozzle_uid=nozzle,
                           native_filament_profile_names=['Snapmaker PLA'])
            with self.subTest(nozzle=nozzle):
                with self.assertRaises(fatcat.ProjectValidationError) as error:
                    fatcat.compose_project_settings(json.dumps(request))
                self.assertEqual(error.exception.detail['issues'][0]['code'],
                                 'native_material_selection_invalid')

    def test_missing_native_material_does_not_reuse_a_different_nozzle_source(self):
        request = self._orca_builtin_request({'name': 'PLA', 'colour': '#123456'})
        request.update(machine_uid='snapmaker:u1', nozzle_uid='nozzle:0.6mm')
        with self.assertRaisesRegex(ValueError, 'no available native filament profile'):
            fatcat.compose_project_settings(json.dumps(request))

    def test_retained_materials_do_not_claim_an_unsupported_requested_type(self):
        for material_type in ('PETG', 'PLA-CF'):
            request = self._orca_builtin_request({'name': material_type, 'material_type': material_type,
                                                 'colour': '#123456'})
            request['machine_uid'] = 'snapmaker:u1'
            with self.subTest(material_type=material_type):
                selection = fatcat.resolve_project_materials(request)
                self.assertFalse(selection['ready'])
                self.assertEqual(selection['materials'][0]['material_type'], material_type)
                self.assertIsNone(selection['materials'][0]['selected_profile_name'])
                self.assertNotIn('Snapmaker PLA Basic @U1', [
                    profile['name'] for profile in selection['materials'][0]['profiles']
                ])
                with self.assertRaises(fatcat.ProjectValidationError) as error:
                    fatcat.compose_project_settings(json.dumps(request))
                self.assertEqual(error.exception.detail, selection)

    def test_native_petg_name_selects_real_profile_and_specialty_types_do_not_fall_back(self):
        basic_request = self._orca_builtin_request({
            "name": "Bambu PETG Basic @BBL X1C",
            "colour": "#345678",
        })
        basic_result = json.loads(fatcat.compose_project_settings(json.dumps(basic_request)))
        basic_project = json.loads(basic_result["project_settings_json"])
        self.assertEqual(
            basic_project["filament_settings_id"], ["Bambu PETG Basic @BBL X1C"]
        )

        for material_type, native_profile in (
            ("PETG HF", "Bambu PETG HF @BBL X1C"),
            ("PETG-CF", "Bambu PETG-CF @BBL X1C 0.4 nozzle"),
        ):
            with self.subTest(material_type=material_type):
                request = self._orca_builtin_request({
                    "name": material_type, "colour": "#345678",
                })
                with self.assertRaisesRegex(
                    ValueError,
                    rf"source material slot 0 type '{material_type}' matches multiple "
                    r"native profiles .*select native_filament_profile_names explicitly",
                ):
                    fatcat.compose_project_settings(json.dumps(request))

                request["native_filament_profile_names"] = [native_profile]
                result = json.loads(fatcat.compose_project_settings(json.dumps(request)))
                project = json.loads(result["project_settings_json"])
                self.assertEqual(project["filament_settings_id"], [native_profile])

        translucent_request = self._orca_builtin_request({
            "name": "PETG Translucent", "colour": "#345678",
        })
        translucent_result = json.loads(
            fatcat.compose_project_settings(json.dumps(translucent_request))
        )
        translucent_project = json.loads(translucent_result["project_settings_json"])
        self.assertEqual(
            translucent_project["filament_settings_id"],
            ["Bambu PETG Translucent @BBL X1C"],
        )

        explicit_request = self._orca_builtin_request({
            "name": "PETG HF",
            "colour": "#345678",
            "material_type": "petg basic",
        })
        explicit_result = json.loads(
            fatcat.compose_project_settings(json.dumps(explicit_request))
        )
        explicit_project = json.loads(explicit_result["project_settings_json"])
        self.assertEqual(
            explicit_project["filament_settings_id"], ["Bambu PETG Basic @BBL X1C"]
        )

    def test_untyped_native_material_name_uses_native_default_profile(self):
        slicer = "AnycubicSlicerNext"
        version = "2.0.0.6"
        machine_uid = "anycubic:kobra-2"
        source = self._source(slicer, version, machine_uid)
        defaults = source["default_filament_profile_names"]
        materials = [
            {
                "name": defaults[0],
                "colour": "#010203",
                "material_type": "PLA",
            },
            {"name": "Red", "colour": "#ABCDEF"},
        ]
        request = {
            "project_source": "fatcat_native",
            "slicer_id": slicer,
            "application_version": version,
            "machine_uid": machine_uid,
            "nozzle_uid": NOZZLE_UID,
            "build_plate_uid": "plate:cool",
            "source_materials": materials,
        }
        result = json.loads(fatcat.compose_project_settings(json.dumps(request)))
        project = json.loads(result["project_settings_json"])

        self.assertEqual(
            project["filament_settings_id"], defaults
        )

    def test_orca_builtin_process_keeps_one_wall_fix_and_template_override(self):
        request = self._orca_builtin_request({
            "name": "Bambu PLA Basic @BBL X1C",
            "colour": "#345678",
            "material_type": "PLA Basic",
        })
        builtin_result = json.loads(fatcat.compose_project_settings(json.dumps(request)))
        builtin_project = json.loads(builtin_result["project_settings_json"])
        self.assertEqual(builtin_project["wall_loops"], "1")
        self.assertEqual(builtin_project["precise_outer_wall"], "0")
        self.assertIn(
            "precise_outer_wall",
            builtin_project["different_settings_to_system"][0].split(";"),
        )

        explicit_request = self._orca_builtin_request({
            "name": "Bambu PLA Basic @BBL X1C",
            "colour": "#345678",
            "material_type": "PLA Basic",
        })
        explicit_request["process_settings"]["precise_outer_wall"] = "1"
        explicit_result = json.loads(
            fatcat.compose_project_settings(json.dumps(explicit_request))
        )
        explicit_project = json.loads(explicit_result["project_settings_json"])
        self.assertEqual(explicit_project["precise_outer_wall"], "1")
        self.assertIn(
            "precise_outer_wall",
            explicit_project["different_settings_to_system"][0].split(";"),
        )

        builtin_project["precise_outer_wall"] = "1"
        template_request = {
            "slicer_id": "OrcaSlicer",
            "application_version": "2.4.2",
            "hardware_mode": "preserve_source",
            "material_mode": "preserve_template",
            "preserve_source_material_settings": True,
            "source_materials": request["source_materials"],
            "process_settings": {"wall_loops": "1"},
        }
        template_result = json.loads(fatcat.compose_project_settings(
            json.dumps(builtin_project), json.dumps(template_request)
        ))
        template_project = json.loads(template_result["project_settings_json"])
        self.assertEqual(template_project["precise_outer_wall"], "1")


if __name__ == "__main__":
    unittest.main(verbosity=2)
