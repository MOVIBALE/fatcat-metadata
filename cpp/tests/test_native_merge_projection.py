"""Native merge projects selected source ranges and native slot references."""

import unittest

import fatcat_metadata as fatcat
from test_template_slot_layout import DIFFERENCES, MATRIX, TEMPERATURE, request_for, selection, synthetic_project


def merge(projects, *, fallback=None):
    base = projects[0][0]
    request = request_for(base, "preserve_source")
    request["merge_sources"] = []
    for index, (project, slots) in enumerate(projects):
        source = {"source_id": str(index), "slots": [
            {"source_slot_id": output, "source_slot_index": slot, "slot_name": str(output),
             "material_id": project["filament_settings_id"][slot], "preview_color": project["filament_colour"][slot]}
            for output, slot in slots]}
        if index:
            source["project_settings"] = project
        request["merge_sources"].append(source)
    if fallback is not None:
        request["merge_default_project"] = fallback
    return fatcat.compose_project_settings(base, request)["project_settings"]


class NativeMergeProjectionTests(unittest.TestCase):
    def test_compact_disabled_mixed_defaults_survive_projection_and_merge(self):
        project = synthetic_project("P2S", [3, 3, 1], {}, directory=False)
        defaults = {
            "filament_is_mixed": "0", "filament_mixed_gradient": "0",
            "filament_mixed_gradient_per_part": "0", "filament_mixed_components": "",
            "filament_mixed_sublayer_ratios": "", "filament_mixed_gradient_range": "",
            "filament_mixed_gradient_curve": "",
        }
        project.update({key: [value] for key, value in defaults.items()})
        for slots in ([0, 1, 2], [2, 0]):
            projected = fatcat.compose_project_settings(project, selection(project, slots))["project_settings"]
            for key, value in defaults.items():
                self.assertEqual(projected[key], [value])
        explicit = dict(project, filament_is_mixed=["0", "1", "0"],
                        filament_mixed_components=["", "1,3", ""])
        fallback = synthetic_project("P2S", [1] * 4, {}, directory=False)
        output = merge([(project, [(0, 2)]), (explicit, [(1, 0), (2, 1), (3, 2)])], fallback=fallback)
        self.assertEqual(output["filament_is_mixed"], ["0", "0", "1", "0"])
        self.assertEqual(output["filament_mixed_components"], ["", "", "2,4", ""])
        for key, value in defaults.items():
            malformed = dict(project, **{key: ["1" if value == "0" else "1,2"]})
            with self.subTest(field=key), self.assertRaises(fatcat.ProjectValidationError) as raised:
                fatcat.compose_project_settings(malformed, selection(malformed, [2, 0]))
            self.assertEqual(raised.exception.detail["field"], key)

    def test_legacy_device_ranges_accept_proven_edges_and_identity(self):
        project = synthetic_project("P2S", [1] * 4, {TEMPERATURE: [4, 2, 3, 4]}, directory=False)
        project["inherits_group"][1:-1] = ["Bambu PLA Basic @BBL P2S", "", "", "Bambu PLA Basic @BBL P2S"]
        project[DIFFERENCES][1:-1] = [""] * 4
        source = project[TEMPERATURE]
        self.assertEqual(merge([(project, [(0, 3), (1, 0)])])[TEMPERATURE], source[-4:] + source[:4])
        self.assertEqual(merge([(project, [(i, i) for i in range(4)])])[TEMPERATURE], source)
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            merge([(project, [(0, 1)])])
        detail = raised.exception.detail
        self.assertEqual((detail["field"], detail["source_slots"], detail["target_slots"]), (TEMPERATURE, 4, 1))

    def test_legacy_device_edits_can_cancel_out_in_the_flattened_length(self):
        project = synthetic_project("P2S", [1] * 4, {TEMPERATURE: [4, 2, 6, 4]}, directory=False)
        project["inherits_group"][1:-1] = ["Bambu PLA Basic @BBL P2S"] * 4
        project[DIFFERENCES][1:-1] = ["", TEMPERATURE, TEMPERATURE, ""]
        values = project[TEMPERATURE]
        def compose(order):
            return fatcat.compose_project_settings(project, selection(project, order))["project_settings"]
        def merge_order(order):
            return merge([(project, list(enumerate(order)))])
        for project_slots in (compose, merge_order):
            with self.subTest(api=project_slots.__name__):
                self.assertEqual(project_slots([0, 1, 2, 3])[TEMPERATURE], values)
                self.assertEqual(project_slots([3, 0])[TEMPERATURE], values[-4:] + values[:4])
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    project_slots([1])
                self.assertEqual(raised.exception.detail["field"], TEMPERATURE)
        # When only one slot is edited, its remaining width is unambiguous.
        project[DIFFERENCES][3] = ""
        project[TEMPERATURE] = values[:6] + values[8:]
        self.assertEqual(compose([1])[TEMPERATURE], values[4:6])

    def test_mixed_components_use_output_positions(self):
        project = synthetic_project("H2C", [1] * 3, {}, directory=False)
        project["filament_is_mixed"] = ["0", "1", "0"]
        project["filament_mixed_components"] = ["", "1,3", ""]
        result = merge([(project, [(4, 2), (7, 1), (9, 0)])])
        self.assertEqual(result["filament_mixed_components"], ["", "3,1", ""])
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            merge([(project, [(4, 2), (7, 1)])])
        self.assertEqual(raised.exception.detail["field"], "filament_mixed_components")

    def test_fallback_matrix_reports_its_supplied_length_and_physical_planes(self):
        first = synthetic_project("H2C", [1], {}, directory=False)
        second = synthetic_project("H2C", [1], {}, directory=False, first_slot=1)
        sources = [(first, [(6, 0)]), (second, [(12, 0)])]
        for cells in (4, 7):
            with self.subTest(cells=cells):
                fallback = {"printer_model": first["printer_model"], "nozzle_diameter": first["nozzle_diameter"],
                            MATRIX: ["0"] * cells}
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    merge(sources, fallback=fallback)
                detail = raised.exception.detail
                self.assertEqual((detail["field"], detail["actual_length"], detail["target_slots"]),
                                 (MATRIX, cells, 2))
