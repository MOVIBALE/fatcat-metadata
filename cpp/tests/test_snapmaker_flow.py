"""Snapmaker Orca 2.4.2 project and wipe-tower flow semantics."""

import json
import unittest

import fatcat_metadata as fatcat


TARGET = {
    "slicer_id": "SnapmakerOrca", "application_version": "2.4.2",
    "machine_uid": "snapmaker:u1", "nozzle_uid": "nozzle:0.4mm",
    "build_plate_uid": "plate:textured-pei",
}
RETRACT = "filament_retract_length_toolchange"
PURGE = "filament_minimal_purge_on_wipe_tower"


class SnapmakerFlowTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.materials = [
            {"name": "PLA-CF", "colour": "#112233",
             "native_filament_profile_name": "Snapmaker PLA-CF @U1 0.4 nozzle"},
            {"name": "PLA", "colour": "#445566",
             "native_filament_profile_name": "Snapmaker PLA Basic @U1 0.4 nozzle"},
        ]
        cls.project = fatcat.compose_project_settings({
            **TARGET, "project_source": "fatcat_native", "source_materials": cls.materials,
        })["project_settings"]

    def select(self, source, slots):
        materials = [self.materials[i] for i in slots]
        return fatcat.compose_project_settings(source, {
            **TARGET, "hardware_mode": "preserve_source", "material_mode": "preserve_template",
            "preserve_source_material_settings": True, "filament_slot_mode": "compact",
            "default_filament_source_slot": slots[0], "filament_source_slots": slots,
            "source_materials": materials, "filament_colour": [m["colour"] for m in materials],
        })["project_settings"]

    def layout(self, **fields):
        return json.loads(fatcat.read_project_layout(
            json.dumps({**self.project, **fields}), json.dumps(TARGET)))

    def test_per_spool_temperature_and_segmented_siblings_reorder_independently(self):
        self.assertEqual(self.project["filament_flow_step_size"], ["2", "1"])
        source = {**self.project, "nozzle_temperature": [211, 237],
                  "nozzle_temperature_initial_layer": [221, 232, 243]}
        for slots, temps, initial in (
            ([0, 1], [211, 237], [221, 232, 243]),
            ([1, 0], [237, 211], [243, 221, 232]),
            ([0], [211], [221, 232]),
        ):
            with self.subTest(slots=slots):
                result = self.select(source, slots)
                self.assertEqual(result["nozzle_temperature"], temps)
                self.assertEqual(result["nozzle_temperature_initial_layer"], initial)

    def test_mixed_pla_petg_fills_native_defaults_without_changing_material_settings(self):
        materials = [
            {"name": "PLA", "material_type": "PLA", "colour": "#112233"},
            {"name": "PETG", "material_type": "PETG", "colour": "#445566",
             "native_filament_profile_name": "Snapmaker PETG @U1 0.4 nozzle"},
        ]
        project = fatcat.compose_project_settings({
            **TARGET, "project_source": "fatcat_native", "source_materials": materials,
        })["project_settings"]
        self.assertEqual(project["filament_type"], ["PLA", "PETG"])
        self.assertEqual(project["nozzle_temperature"], ["220", "245"])
        self.assertEqual(project[RETRACT], ["10", "5"])
        self.assertEqual(project[PURGE], ["15", "15"])
        self.assertEqual(project["pellet_flow_coefficient"], ["0.4157", "0.4157"])
        self.assertEqual(project["overhang_fan_speed"], ["100", "100"])

    def test_invalid_segment_widths_are_rejected_even_for_flat_values(self):
        for steps, temps in ((["0", "1"], [211, 237]), (["2", "1"], [200, 211, 225, 237])):
            with self.subTest(steps=steps, temps=temps), self.assertRaisesRegex(ValueError, "slot|layout"):
                self.select({**self.project, "nozzle_temperature": temps,
                             "filament_flow_step_size": steps}, [1, 0])

    def test_official_retraction_and_template_overrides_follow_the_selected_spools(self):
        self.assertEqual(self.project.get(RETRACT), ["5", "15", "10"])
        self.assertEqual(self.select(self.project, [1, 0])[RETRACT], ["10", "5", "15"])
        custom = {**self.project, RETRACT: ["6", "16", "nil"]}
        self.assertEqual(self.select(custom, [1, 0])[RETRACT], ["nil", "6", "16"])

    def test_tower_budget_uses_the_requested_variant_of_each_spool(self):
        fields = {PURGE: ["15", "90", "20"], "prime_volume": "45"}
        self.assertEqual(self.layout(**fields)["purge_volume"], 45)
        self.assertEqual(self.layout(**fields, filament_volume_type=["high_flow", "standard"])["purge_volume"], 90)
        self.assertEqual(self.layout(**fields, filament_volume_type=["standard", "high_flow"])["purge_volume"], 45)
        self.assertEqual(self.layout(**{**fields, PURGE: ["15", "90", "64"]})["purge_volume"], 64)

    def test_tower_reads_flat_and_segmented_columns_on_their_own_axes(self):
        fields = {"filament_volume_type": ["high_flow", "standard"], PURGE: ["38", "67"],
                  "enable_filament_ramming": "0", "filament_multitool_ramming": ["1", "1"],
                  "filament_multitool_ramming_flow": ["0", "12", "0"],
                  "filament_multitool_ramming_volume": ["22", "89"]}
        layout = self.layout(**fields)
        self.assertEqual(layout["filament_change_volume"], 22)
        self.assertEqual(layout["purge_volume"], 67)
        single = self.layout(**fields, single_extruder_multi_material="1")
        self.assertEqual(single["filament_change_volume"], 0)
        self.assertEqual(single["purge_volume"], 67)

    def test_native_toolchange_paths_only_reach_the_first_four_packed_rows(self):
        source = fatcat.compose_project_settings({
            **TARGET, "project_source": "fatcat_native", "source_materials": [self.materials[0]] * 4,
        })["project_settings"]
        for values, physical in (
            (["15", "90"] * 4, [45, 90, 45, 90]),
            (["15"] * 7 + ["90"], [45, 45, 45, 45]),
        ):
            with self.subTest(values=values):
                layout = json.loads(fatcat.read_project_layout(json.dumps(
                    {**source, PURGE: values}), json.dumps(TARGET)))
                self.assertEqual(layout["purge_volume"], 45)
                self.assertEqual(layout["tower_tool_purge_volumes"], physical)
                self.assertIn("rectangle", layout["tower_wall_types"])

    def test_flat_purge_is_expanded_per_spool_before_native_tool_number_lookup(self):
        layout = self.layout(**{PURGE: ["80", "15"], "prime_volume": "45"})
        self.assertEqual(layout["purge_volume"], 80)
        self.assertEqual(layout["tower_tool_purge_volumes"], [80, 80])

    def test_shared_per_spool_and_per_flow_purge_have_the_same_layout(self):
        self.assertEqual(self.project["filament_flow_step_size"], ["2", "1"])
        for values in ([75], [75, 75], [75, 75, 75]):
            for mode in ("standard", "high_flow"):
                with self.subTest(values=values, mode=mode):
                    layout = self.layout(**{PURGE: values, "filament_volume_type": [mode, "standard"]})
                    self.assertEqual(layout["purge_volume"], 75)
                    self.assertEqual(layout["tower_tool_purge_volumes"], [75, 75])

    def test_shared_per_spool_and_per_flow_purge_follow_the_selected_spools(self):
        for values in ([75], [75, 75], [75, 75, 75]):
            source = {**self.project, PURGE: values}
            for order in ([0, 1], [1, 0], [0], [1]):
                with self.subTest(values=values, order=order):
                    result = self.select(source, order)
                    steps = [source["filament_flow_step_size"][i] for i in order]
                    self.assertEqual(result["filament_flow_step_size"], steps)
                    expected_ids = [source["filament_settings_id"][i] for i in order]
                    self.assertEqual(result["filament_settings_id"], expected_ids)
                    rows = sum(map(int, steps)) if len(values) == 3 else len(order)
                    self.assertEqual(result[PURGE], [75] * rows)

    def test_shared_purge_still_validates_every_declared_step(self):
        for invalid in ("0", "-1", "1.5", "invalid"):
            with self.subTest(invalid=invalid), self.assertRaisesRegex(ValueError, PURGE):
                self.layout(**{PURGE: [75], "filament_flow_support": [],
                               "filament_flow_step_size": ["2", invalid]})

    def test_missing_choice_defaults_to_standard_in_declared_order(self):
        fields = {
            "filament_flow_step_size": ["1", "2"],
            "filament_flow_support": ["standard", "high_flow", "standard"],
            "filament_volume_type": ["standard"], PURGE: ["15", "90", "60"],
        }
        self.assertEqual(self.layout(**fields)["purge_volume"], 60)
        fields["filament_volume_type"] = ["standard", "high_flow"]
        self.assertEqual(self.layout(**fields)["purge_volume"], 90)
