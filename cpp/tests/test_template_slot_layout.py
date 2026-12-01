"""Public reading and composition of synthetic native projects with independent slot axes."""

import copy
import json
import unittest

import fatcat_metadata as fatcat


TARGET_VERSION = "02.09.02.62"
P2S_VERSION = "02.08.02.61"
H2C_VERSION = "02.09.02.62"
VARIANTS = ["Direct Drive Standard", "Direct Drive High Flow", "Direct Drive E3D High Flow"]
OWNERS = "filament_self_index"
VARIANT_NAMES = "filament_extruder_variant"
WIDTHS = "filament_dev_value_count"
LIMITS = "filament_dev_ams_drying_ams_limitations"
TEMPERATURE = "filament_dev_ams_drying_temperature"
TIME = "filament_dev_ams_drying_time"
DIFFERENCES = "different_settings_to_system"
MATRIX = "flush_volumes_matrix"
PAIRS = "flush_volumes_vector"
NULLABLE = "filament_retract_length_toolchange"
MATERIAL_MARKERS = ("nozzle_temperature", "filament_flow_ratio",
                    "nozzle_temperature_initial_layer", "filament_adaptive_volumetric_speed")
H2C_WIDTHS = {
    LIMITS: 4, TEMPERATURE: 8, TIME: 8,
    "filament_dev_ams_drying_heat_distortion_temperature": 4,
    "filament_dev_drying_softening_temperature": 4,
    "filament_dev_chamber_drying_bed_temperature": 1,
    "filament_dev_chamber_drying_time": 1,
    "filament_dev_drying_cooling_temperature": 1,
}
FIXED_FIELDS = ("printer_extruder_id", "printer_extruder_variant", "print_extruder_id",
                "print_extruder_variant", "nozzle_diameter", "extruder_type",
                "extruder_variant_list", "outer_wall_speed", "flush_multiplier")


def width_directory(widths):
    return [key + ":" + ",".join(map(str, sizes)) for key, sizes in widths.items()]


def projected(values, widths, slots):
    groups, start = [], 0
    for width in widths:
        groups.append(values[start:start + width])
        start += width
    assert start == len(values)
    return [item for slot in slots for item in groups[slot]]


def synthetic_project(model, widths, device_widths, *, directory=True, first_slot=0):
    """All parameter and transition values are generated locally."""
    count = len(widths)
    machines = [VARIANTS, VARIANTS[:2]] if model == "H2C" else [VARIANTS]
    machine_variants = [variant for variants in machines for variant in variants]
    machine_ids = [str(i + 1) for i, variants in enumerate(machines) for _ in variants]
    slots = range(first_slot, first_slot + count)
    rows = [slot * 3 + variant for slot, width in zip(slots, widths) for variant in range(width)]
    colours = [f"#{slot + 1:02X}2040" for slot in slots]
    project = {
        "version": H2C_VERSION if model == "H2C" else P2S_VERSION,
        "printer_model": "Bambu Lab " + model,
        "printer_settings_id": f"Bambu Lab {model} 0.4 nozzle",
        "print_settings_id": "Synthetic process", "curr_bed_type": "Textured PEI Plate",
        "printer_extruder_id": machine_ids, "printer_extruder_variant": machine_variants,
        "print_extruder_id": machine_ids, "print_extruder_variant": machine_variants,
        "nozzle_diameter": ["0.4"] * len(machines),
        "extruder_type": ["Direct Drive"] * len(machines),
        "extruder_variant_list": [",".join(variants) for variants in machines],
        "flush_multiplier": ["0.9", "1.1"][:len(machines)],
        "enable_prime_tower": "1", "layer_height": "0.16", "outer_wall_speed": "43",
        "filament_settings_id": [f"Synthetic material {slot}" for slot in slots],
        "filament_type": ["PLA"] * count, "filament_colour": colours,
        "filament_multi_colour": colours.copy(),
        OWNERS: [str(i + 1) for i, width in enumerate(widths) for _ in range(width)],
        VARIANT_NAMES: [variant for width in widths for variant in VARIANTS[:width]],
        "nozzle_temperature": [str(200 + row) for row in rows],
        "nozzle_temperature_initial_layer": [str(202 + row) for row in rows],
        "filament_flow_ratio": [f"{(92 + row) / 100:.2f}" for row in rows],
        "filament_adaptive_volumetric_speed": [str(row % 2) for row in rows],
        "inherits_group": ["Synthetic process", *[f"Synthetic parent {s}" for s in slots], "Synthetic printer"],
        DIFFERENCES: ["enable_prime_tower;layer_height", *[
            ";".join(key for bit, key in enumerate(MATERIAL_MARKERS) if (slot + 1) & (1 << bit))
            for slot in slots], "extruder_type"],
        PAIRS: [str(80 + slot * 2 + side) for slot in slots for side in range(2)],
        MATRIX: [str(0 if row == col else 100 + plane * 500 + row * 15 + col)
                 for plane in range(len(machines)) for row in slots for col in slots],
    }
    for key, sizes in device_widths.items():
        indices = [slot * 8 + j for slot, size in zip(slots, sizes) for j in range(size)]
        if key == LIMITS:
            project[key] = [str((slot + j) % 4) for slot, size in zip(slots, sizes) for j in range(size)]
        else:
            project[key] = [str(1 + index % 97) for index in indices]
    if directory:
        project[WIDTHS] = width_directory(device_widths)
    return project


def p2s():
    variants = [3] * 8 + [1]
    devices = {LIMITS: [2] * 8 + [1], TEMPERATURE: [4] * 8 + [1], TIME: [4] * 8 + [1]}
    project = synthetic_project("P2S", variants, devices, directory=False)
    # Slot 1 resolves by system identity, slots 2–8 by their system parent.
    # The last custom preset accounts for the one remaining value of each field.
    project["filament_settings_id"][0] = "Bambu PLA Basic @BBL P2S"
    project["inherits_group"][2:9] = ["Generic PLA @BBL P2S"] * 7
    return project, variants, devices


def h2c():
    variants = [3] * 12
    devices = {key: [width] * 12 for key, width in H2C_WIDTHS.items()}
    project = synthetic_project("H2C", variants, devices)
    project[NULLABLE] = ["nil"] * 12
    return project, variants, devices


def request_for(project, hardware):
    return dict(slicer_id="BambuStudio", application_version=TARGET_VERSION,
                machine_uid="bambu-lab:" + project["printer_model"].split()[-1].lower(),
                nozzle_uid="nozzle:0.4mm", build_plate_uid="plate:textured-pei",
                hardware_mode=hardware, material_mode="preserve_template")


def selection(project, slots, mode="compact", hardware="preserve_source", colours=None):
    if colours is None:
        colours = [project["filament_colour"][0 if slot is None else slot] for slot in slots]
    request = request_for(project, hardware)
    request.update(filament_slot_mode=mode, filament_source_slots=slots)
    if mode == "compact":
        request["default_filament_source_slot"] = 0
    if hardware == "preserve_source":
        request.update(preserve_source_material_settings=True,
                       source_materials=[dict(name=f"Output {i}", colour=colour)
                                         for i, colour in enumerate(colours)])
    else:
        request.update(filament_colour=colours, filament_multi_colour=colours)
    return request


def tokens(row):
    return set(filter(None, row.split(";")))


class TemplateSlotLayoutTests(unittest.TestCase):
    def compose(self, project, request):
        original, original_request = copy.deepcopy((project, request))
        try:
            return fatcat.compose_project_settings(project, request)["project_settings"]
        finally:
            self.assertEqual(project, original)
            self.assertEqual(request, original_request)

    def assert_materials(self, result, project, variants, devices, slots):
        self.assertEqual(result["filament_settings_id"], [project["filament_settings_id"][i] for i in slots])
        self.assertEqual(result[OWNERS], [str(i + 1) for i, slot in enumerate(slots)
                                         for _ in range(variants[slot])])
        for key in (*MATERIAL_MARKERS, VARIANT_NAMES):
            self.assertEqual(result[key], projected(project[key], variants, slots), key)
        for key, widths in devices.items():
            self.assertEqual(result[key], projected(project[key], widths, slots), key)
        if WIDTHS in project:
            expected = {key: [widths[slot] for slot in slots] for key, widths in devices.items()}
            self.assertCountEqual(result[WIDTHS], width_directory(expected))
        if NULLABLE in project:
            self.assertEqual(result[NULLABLE], ["nil"] * len(slots))
        self.assertEqual(result[PAIRS], projected(project[PAIRS], [2] * len(variants), slots))
        parents = project["inherits_group"]
        self.assertEqual(result["inherits_group"], [parents[0], *[parents[i + 1] for i in slots], parents[-1]])
        self.assertEqual(len(result[DIFFERENCES]), len(slots) + 2)
        for i, slot in enumerate(slots):
            self.assertEqual(tokens(result[DIFFERENCES][i + 1]) & set(MATERIAL_MARKERS),
                             tokens(project[DIFFERENCES][slot + 1]) & set(MATERIAL_MARKERS))
        self.assertEqual(result[DIFFERENCES][-1], project[DIFFERENCES][-1])
        for key in FIXED_FIELDS:
            self.assertEqual(result[key], project[key], key)

    def assert_matrix(self, result, project, slots):
        count = len(project["filament_settings_id"])
        self.assertEqual(result[MATRIX], [
            project[MATRIX][plane * count * count + row * count + col]
            for plane in range(len(project["nozzle_diameter"])) for row in slots for col in slots])

    def test_both_identity_modes_keep_values_and_machine_axes(self):
        for make_template in (p2s, h2c):
            project, variants, devices = make_template()
            slots = list(range(len(variants)))
            for mode in ("preserve", "compact"):
                with self.subTest(source=make_template.__name__, mode=mode):
                    result = self.compose(project, selection(project, slots, mode))
                    self.assert_materials(result, project, variants, devices, slots)
                    self.assert_matrix(result, project, slots)

    def test_last_and_first_slots_across_hardware_and_slot_modes(self):
        for make_template in (p2s, h2c):
            project, variants, devices = make_template()
            count = len(variants)
            for hardware in ("preserve_source", "target_binding"):
                for mode in ("compact", "preserve"):
                    with self.subTest(source=make_template.__name__, hardware=hardware, mode=mode):
                        # A full permutation in preserve mode has no duplicated material.
                        slots = [count - 1, 0] if mode == "compact" else [count - 1, *range(count - 1)]
                        result = self.compose(project, selection(project, slots, mode, hardware))
                        self.assert_materials(result, project, variants, devices, slots)
                        self.assert_matrix(result, project, slots)

    def test_cloned_and_appended_materials_get_separate_transition_rows(self):
        project, variants, devices = p2s()
        for slots in ([8, 0, 8], [*range(9), None]):
            with self.subTest(slots=slots):
                effective = [0 if slot is None else slot for slot in slots]
                colours = [project["filament_colour"][slot] for slot in effective]
                colours[-1] = "#C0FFEE"
                result = self.compose(project, selection(project, slots, colours=colours))
                self.assert_materials(result, project, variants, devices, effective)
                self.assertEqual(result["filament_colour"], colours)
                count = len(slots)
                self.assertEqual(len(result[MATRIX]), count * count)
                for row in range(count - 1):
                    for col in range(count - 1):
                        self.assertEqual(result[MATRIX][row * count + col],
                                         project[MATRIX][effective[row] * 9 + effective[col]])
                duplicate = effective.index(effective[-1])
                pair = project[PAIRS][2 * effective[-1]:2 * effective[-1] + 2]
                expected = sum(map(float, pair))
                self.assertEqual(float(result[MATRIX][duplicate * count + count - 1]), expected)
                self.assertEqual(float(result[MATRIX][(count - 1) * count + duplicate]), expected)
                self.assertEqual(float(result[MATRIX][-1]), 0)

    def test_colour_change_is_registered_on_its_own_material(self):
        project, _, _ = h2c()
        for hardware in ("preserve_source", "target_binding"):
            with self.subTest(hardware=hardware):
                colours = ["#ABCDEF", project["filament_colour"][0]]
                result = self.compose(project, selection(project, [11, 0], hardware=hardware, colours=colours))
                rows = [tokens(row) for row in result[DIFFERENCES]]
                self.assertIn("filament_colour", rows[1])
                for row in (rows[0], rows[2], rows[3]):
                    self.assertNotIn("filament_colour", row)
                self.assertIn("layer_height", rows[0])
                self.assertEqual(result["filament_colour"], colours)

    def test_merge_uses_the_layout_of_each_selected_source(self):
        sensor = "filament_dev_example_sensor"
        a = synthetic_project("H2C", [3, 1], {TEMPERATURE: [4, 1], sensor: [1, 2]})
        b = synthetic_project("H2C", [2, 3], {TEMPERATURE: [6, 2], sensor: [3, 1]}, first_slot=2)
        # Select A's last slot and B's first. Both planes need cross-source defaults.
        selections = [(a, 1), (b, 0)]
        colours = [source["filament_colour"][index] for source, index in selections]
        matrix = ["0", "125", "178", "0", "0", "141", "194", "0"]
        for hardware in ("preserve_source", "target_binding"):
            for order in ((0, 1), (1, 0)):
                with self.subTest(hardware=hardware, input_order=order):
                    base = selections[order[0]][0]
                    request = request_for(base, hardware)
                    request["merge_default_project"] = {
                        "printer_model": base["printer_model"], "nozzle_diameter": base["nozzle_diameter"],
                        MATRIX: matrix,
                    }
                    request["merge_sources"] = []
                    for position, output_index in enumerate(order):
                        source, index = selections[output_index]
                        part = {"source_id": f"part-{output_index}", "slots": [{
                            "source_slot_id": output_index, "source_slot_index": index,
                            "slot_name": f"Output {output_index}", "preview_color": colours[output_index],
                            "material_id": source["filament_settings_id"][index],
                        }]}
                        if position:
                            part["project_settings"] = source
                        request["merge_sources"].append(part)
                    result = self.compose(base, request)
                    self.assertEqual(result[OWNERS], ["1", "2", "2"])
                    self.assertEqual(result[VARIANT_NAMES], VARIANTS[:1] + VARIANTS[:2])
                    for key in MATERIAL_MARKERS:
                        self.assertEqual(result[key], a[key][3:] + b[key][:2], key)
                    self.assertEqual(result[TEMPERATURE], a[TEMPERATURE][4:] + b[TEMPERATURE][:6])
                    self.assertEqual(result[sensor], a[sensor][1:] + b[sensor][:3])
                    self.assertCountEqual(result[WIDTHS], width_directory({TEMPERATURE: [1, 6], sensor: [2, 3]}))
                    self.assertEqual(result[PAIRS], a[PAIRS][2:] + b[PAIRS][:2])
                    self.assertEqual(result[MATRIX], matrix)
                    self.assertEqual(result["filament_colour"], colours)
                    self.assertEqual(result["inherits_group"],
                                     ["Synthetic process", a["inherits_group"][2],
                                      b["inherits_group"][1], "Synthetic printer"])
                    for out, (source, index) in enumerate(selections):
                        self.assertEqual(tokens(result[DIFFERENCES][out + 1]) & set(MATERIAL_MARKERS),
                                         tokens(source[DIFFERENCES][index + 1]) & set(MATERIAL_MARKERS))

    def test_merge_projects_the_same_template_selection_as_compaction(self):
        for make_template in (p2s, h2c):
            project, variants, devices = make_template()
            slots = [len(variants) - 1, 0]
            request = request_for(project, "preserve_source")
            request["merge_sources"] = [{"source_id": "coupon", "slots": [{
                "source_slot_id": output, "source_slot_index": slot, "slot_name": f"Part {output}",
                "preview_color": project["filament_colour"][slot],
                "material_id": project["filament_settings_id"][slot],
            } for output, slot in enumerate(slots)]}]
            with self.subTest(template=make_template.__name__):
                result = self.compose(project, request)
                self.assert_materials(result, project, variants, devices, slots)
                self.assert_matrix(result, project, slots)

    def test_merge_rereads_compact_nil_and_explicit_variant_overrides(self):
        short = synthetic_project("H2C", [3], {})
        full = synthetic_project("H2C", [2], {}, first_slot=1)
        restart = "filament_retract_restart_extra_toolchange"
        short[NULLABLE] = short[restart] = ["nil"]
        full[NULLABLE] = ["nil", "1.75"]
        full[restart] = ["nil", "nil"]
        for hardware in ("preserve_source", "target_binding"):
            for order in ((short, full), (full, short)):
                with self.subTest(hardware=hardware, short_first=order[0] is short):
                    request = request_for(order[0], hardware)
                    sources = []
                    for position, project in enumerate(order):
                        index = 0 if project is short else 1
                        source = {"source_id": str(index), "slots": [{
                            "source_slot_id": index, "source_slot_index": 0,
                            "slot_name": f"Output {index}", "material_id": project["filament_settings_id"][0],
                            "preview_color": project["filament_colour"][0],
                        }]}
                        if position:
                            source["project_settings"] = project
                        sources.append(source)
                    request["merge_sources"] = sources
                    result = self.compose(order[0], request)
                    self.assertEqual(result[NULLABLE], ["nil", "nil", "nil", "nil", "1.75"])
                    self.assertIn(result[restart], (["nil"] * 2, ["nil"] * 5))
                    reread = self.compose(result, selection(result, [1, 0]))
                    self.assertEqual(reread[NULLABLE], ["nil", "1.75", "nil", "nil", "nil"])

    def test_mixed_filament_components_follow_output_slot_ids(self):
        project = synthetic_project("H2C", [1, 1, 1], {}, directory=False)
        components = "filament_mixed_components"
        ratios = "filament_mixed_sublayer_ratios"
        project["filament_is_mixed"] = ["0", "1", "0"]
        project[components] = ["", "1,3", ""]
        project[ratios] = ["", "0.7,0.3", ""]
        for hardware in ("preserve_source", "target_binding"):
            with self.subTest(hardware=hardware, selection="reverse"):
                result = self.compose(project, selection(project, [2, 1, 0], hardware=hardware))
                self.assertEqual(result[components], ["", "3,1", ""])
                self.assertEqual(result[ratios], project[ratios])
            with self.subTest(hardware=hardware, selection="remove a referenced component"):
                self.assert_layout_error(project, [1, 0], {components}, hardware)

    def assert_layout_error(self, project, slots, fields, hardware="preserve_source"):
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            self.compose(project, selection(project, slots, hardware=hardware))
        detail = raised.exception.detail
        self.assertEqual(detail["kind"], "template_layout_error")
        self.assertIn(detail["field"], fields)
        self.assertTrue(detail["domain"])
        self.assertEqual(detail["source_slots"], len(project["filament_settings_id"]))
        self.assertEqual(detail["target_slots"], len(slots))
        self.assertIsInstance(detail["actual_length"], int)
        if detail["field"] in project and detail["field"] in (
                MATRIX, OWNERS, "nozzle_temperature", "inherits_group", DIFFERENCES):
            self.assertEqual(detail["actual_length"], len(project[detail["field"]]))
        self.assertEqual(detail["source_slicer"], "BambuStudio")
        self.assertEqual(detail["source_version"], project["version"])
        self.assertTrue(detail["reason"])
        self.assertNotIn("private-example-value", str(raised.exception))
        self.assertNotIn("private-example-value", str(detail))

    def test_invalid_layouts_report_the_offending_field(self):
        base, _, _ = h2c()
        invalid = [
            (OWNERS, ["0", *base[OWNERS][1:]], {OWNERS}),
            (OWNERS, [*base[OWNERS][:-1], "13"], {OWNERS}),
            (OWNERS, ["1.5", *base[OWNERS][1:]], {OWNERS}),
            (OWNERS, ["1", "2", "1", *base[OWNERS][3:]], {OWNERS}),
            (VARIANT_NAMES, base[VARIANT_NAMES][:-1], {VARIANT_NAMES, OWNERS}),
            ("nozzle_temperature", base["nozzle_temperature"][:-1], {"nozzle_temperature"}),
            ("inherits_group", base["inherits_group"][:-1], {"inherits_group"}),
            (DIFFERENCES, base[DIFFERENCES][:-1], {DIFFERENCES}),
            (MATRIX, base[MATRIX][:-1], {MATRIX}),
        ]
        for entry in (TEMPERATURE + ":8,8", TEMPERATURE + ":" + ",".join(["0"] + ["8"] * 11),
                      TEMPERATURE + ":" + ",".join(["7"] + ["8"] * 11),
                      TEMPERATURE + ":" + ",".join(["x"] + ["8"] * 11),
                      "filament_dev_absent:" + ",".join(["1"] * 12),
                      "filament_dev_private-example-value:1,2"):
            directory = [line for line in base[WIDTHS] if not line.startswith(TEMPERATURE + ":")]
            invalid.append((WIDTHS, [*directory, entry], {WIDTHS, entry.split(":")[0]}))
        invalid.append((WIDTHS, base[WIDTHS] + [base[WIDTHS][0]], {WIDTHS, LIMITS}))
        for key, bad, fields in invalid:
            with self.subTest(key=key, changed=repr(bad)[:70]):
                self.assert_layout_error({**base, key: bad}, [11, 0], fields)
        # An N-element nullable variant is lossless only when every value is nil.
        self.assert_layout_error({**base, NULLABLE: ["0", *base[NULLABLE][1:]]}, [11, 0], {NULLABLE})
        without_owners = {key: values for key, values in base.items() if key != OWNERS}
        self.assert_layout_error(without_owners, [11, 0], {OWNERS, VARIANT_NAMES})

    def test_explicit_producer_version_selects_historical_preset_widths(self):
        project, variants, devices = p2s()
        project["version"] = TARGET_VERSION
        request = selection(project, [8, 0])
        request.update(source_slicer="BambuStudio", source_version=P2S_VERSION)
        result = self.compose(project, request)
        self.assert_materials(result, project, variants, devices, [8, 0])

    def test_missing_legacy_width_evidence_only_blocks_a_changed_slot_plan(self):
        project, variants, devices = p2s()
        project["filament_settings_id"] = [f"Custom {i}" for i in range(9)]
        project["inherits_group"][1:-1] = [""] * 9
        slots = list(range(9))
        unchanged = self.compose(project, selection(project, slots, "preserve"))
        self.assert_materials(unchanged, project, variants, devices, slots)
        self.assert_matrix(unchanged, project, slots)
        self.assert_layout_error(project, [8, 0], set(devices))

    def test_readers_share_native_counts_and_keep_unresolved_values_for_identity(self):
        self.assertIs(fatcat.read_project_material_slots, fatcat.extract_source_material_slots)
        project, _, _ = h2c()
        # A model without parts or preview colours still has twelve source materials.
        for key in ("filament_settings_id", "filament_colour", "filament_multi_colour"):
            del project[key]
        request = json.dumps(request_for(project, "preserve_source"))
        data = json.dumps(project)
        slots = json.loads(fatcat.extract_source_material_slots(data, "<config/>", request))
        self.assertEqual([slot["slot_id"] for slot in slots], list(range(12)))
        metadata = json.loads(fatcat.read_source_metadata(data, "<config/>", request))
        self.assertEqual(metadata["project_filament_count"], 12)
        self.assertEqual(metadata["slots"], slots)
        layout = json.loads(fatcat.read_project_layout(data, request))
        self.assertEqual(layout["extruder_count"], 2)
        self.assertEqual(metadata["layout"], layout)
        self.assertEqual(metadata["project_settings"], project)

        legacy, _, _ = p2s()
        legacy["filament_settings_id"] = [f"Custom {i}" for i in range(9)]
        legacy["inherits_group"][1:-1] = [""] * 9
        metadata = json.loads(fatcat.read_source_metadata(
            json.dumps(legacy), "<config/>", json.dumps(request_for(legacy, "preserve_source"))))
        self.assertEqual(metadata["project_settings"][TEMPERATURE], legacy[TEMPERATURE])

    def test_readers_use_producer_identity_and_match_the_composition_diagnostic(self):
        project, _, _ = h2c()
        project[MATRIX].pop()
        request = request_for(project, "preserve_source")
        project_json = json.dumps({**project, "version": TARGET_VERSION})
        explicit = json.dumps({**request, "source_slicer": "BambuStudio", "source_version": H2C_VERSION})
        xml = f'<model><metadata name="Application">BambuStudio-{H2C_VERSION}</metadata></model>'
        calls = [
            (fatcat.extract_source_material_slots, (project_json, "<config/>", explicit)),
            (fatcat.read_project_layout, (project_json, explicit)),
            (fatcat.read_source_metadata, (project_json, "<config/>", json.dumps(request), xml)),
        ]
        for reader, args in calls:
            with self.subTest(reader=reader.__name__):
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    reader(*args)
                detail = raised.exception.detail
                self.assertEqual(detail["kind"], "template_layout_error")
                self.assertEqual(detail["field"], MATRIX)
                self.assertEqual(detail["actual_length"], 287)
                self.assertEqual(detail["source_slots"], 12)
                self.assertEqual(detail["target_slots"], 12)
                self.assertEqual(detail["source_slicer"], "BambuStudio")
                self.assertEqual(detail["source_version"], H2C_VERSION)

    def test_readers_accept_historical_bambu_aggregate_without_rewriting_the_project(self):
        project = synthetic_project("H2C", [3, 3], {}, directory=False)
        project.pop("inherits_group")
        project.update({"version": TARGET_VERSION, "from": "project", "name": "project_settings",
                        "print_compatible_printers": [project["printer_settings_id"]],
                        DIFFERENCES: ["enable_prime_tower;filament_colour;filament_multi_colour;layer_height"]})
        project[PAIRS].pop()  # One missing tail value also has a native recovery rule.
        request = json.dumps(request_for(project, "preserve_source"))
        raw = json.dumps(project)
        slots = json.loads(fatcat.extract_source_material_slots(raw, "<config/>", request))
        self.assertEqual([slot["material_id"] for slot in slots], project["filament_settings_id"])
        self.assertEqual(json.loads(fatcat.read_project_layout(raw, request))["extruder_count"], 2)
        metadata = json.loads(fatcat.read_source_metadata(raw, "<config/>", request))
        self.assertEqual(metadata["project_settings"], project)
        self.assertEqual(metadata["slots"], slots)

    def test_partial_legacy_slots_can_come_from_model_xml(self):
        raw = json.dumps({"filament_colour": ["#123456"]})
        request = json.dumps({"slicer_id": "BambuStudio", "application_version": TARGET_VERSION})
        xml = ('<config><part><metadata key="name" value="Third"/>'
               '<metadata key="extruder" value="3"/></part></config>')
        slots = json.loads(fatcat.extract_source_material_slots(raw, xml, request))
        self.assertEqual([s["slot_name"] for s in slots], ["Slot 1", "Slot 2", "Third"])
        self.assertEqual(json.loads(fatcat.read_source_metadata(raw, xml, request))["slots"], slots)
        native = json.dumps(synthetic_project("H2C", [3, 2], {TIME: [2, 1]}))
        for reader in (fatcat.extract_source_material_slots, fatcat.read_source_metadata):
            with self.subTest(reader=reader.__name__):
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    reader(native, xml, request)
                self.assertEqual(raised.exception.detail["source_slots"], 2)
                self.assertEqual(raised.exception.detail["actual_length"], 3)

    def test_reader_diagnostics_exclude_template_values_and_input_paths(self):
        project, _, _ = h2c()
        private_path = "/synthetic-inputs/private-fixture-marker"
        request = json.dumps(request_for(project, "preserve_source"))
        malformed = '{"preset": "' + private_path
        bad_owner = json.dumps({**project, "source_version": private_path,
                                OWNERS: [private_path, *project[OWNERS][1:]]})
        bad_selector = json.dumps({"slicer_id": "BambuStudio", "application_version": private_path})
        readers = [
            (fatcat.extract_source_material_slots, lambda data, selector: (data, "<config/>", selector)),
            (fatcat.read_project_layout, lambda data, selector: (data, selector)),
            (fatcat.read_source_metadata, lambda data, selector: (data, "<config/>", selector)),
        ]
        for reader, arguments in readers:
            for data, selector in ((malformed, request), (bad_owner, request),
                                   ("{}", malformed), ("{}", bad_selector)):
                with self.subTest(reader=reader.__name__, structured=data == bad_owner):
                    with self.assertRaises((ValueError, RuntimeError)) as raised:
                        reader(*arguments(data, selector))
                    self.assertNotIn("private-fixture-marker", str(raised.exception))
                    if data == bad_owner:
                        self.assertIsInstance(raised.exception, fatcat.ProjectValidationError)
                        self.assertEqual(raised.exception.detail["field"], OWNERS)
                        self.assertNotIn("private-fixture-marker", str(raised.exception.detail))


class Orca251SlotLayoutTests(unittest.TestCase):
    def setUp(self):
        self.project = synthetic_project("P1S", [2] * 9, {TEMPERATURE: [1] * 9}, directory=False)
        self.project.update(version="02.08.01.55", curr_bed_type="Supertack Plate",
                            filament_ids=[f"ID{i}" for i in range(9)],
                            filament_vendor=[f"Vendor {i}" for i in range(9)],
                            additional_cooling_fan_speed=[str(i) for i in range(18)],
                            outer_wall_speed=["45", "60"])

    def request(self, slots, mode="compact", hardware="preserve_source"):
        return {**selection(self.project, slots, mode, hardware),
                "slicer_id": "OrcaSlicer", "application_version": "2.5.3", "source_slicer": "OrcaSlicer", "source_version": "2.5.1",
                "build_plate_uid": "plate:supertack", "process_settings": {"wall_loops": 4}}

    def test_nine_slot_projection_and_process_override(self):
        source = self.project
        for slots, mode in ((list(range(7)), "compact"), (list(range(8)), "compact"),
                            (list(range(9)), "compact"), (list(reversed(range(9))), "compact"),
                            ([1, 0, 2], "preserve")):
            output = slots if mode == "compact" else slots + list(range(len(slots), 9))
            for hardware in ("preserve_source", "target_binding"):
                with self.subTest(slots=slots, mode=mode, hardware=hardware):
                    request = self.request(slots, mode, hardware)
                    if hardware == "preserve_source":
                        request.update(hardware_mode="auto", source_slicer="OrcaSlicer", source_version="2.5.1")
                    project = fatcat.compose_project_settings(source, request)["project_settings"]
                    for key in ("filament_settings_id", "filament_ids", "filament_vendor", "filament_type",
                                "filament_colour", "filament_multi_colour", TEMPERATURE):
                        self.assertEqual(project[key], [source[key][i] for i in output], key)
                    self.assertEqual(project[OWNERS], [str(i + 1) for i in range(len(output)) for _ in range(2)])
                    for key in (VARIANT_NAMES, "nozzle_temperature", "additional_cooling_fan_speed", PAIRS):
                        self.assertEqual(project[key], projected(source[key], [2] * 9, output), key)
                    scoped = [0, *[i + 1 for i in output], 10]
                    self.assertEqual(project["inherits_group"], [source["inherits_group"][i] for i in scoped])
                    differences = [source[DIFFERENCES][i] for i in scoped]
                    self.assertEqual(tokens(project[DIFFERENCES][0]), tokens(differences[0]) | {"wall_loops"})
                    self.assertEqual(project[DIFFERENCES][1:], differences[1:])
                    self.assertEqual(project[MATRIX], [source[MATRIX][9 * i + j] for i in output for j in output])
                    self.assertEqual(project["wall_loops"], "4")
                    for key in ("outer_wall_speed", "nozzle_diameter", "print_extruder_id", "curr_bed_type", "version"):
                        self.assertEqual(project[key], source[key], key)

    def test_corrupt_scopes_report_producer_and_both_slot_counts(self):
        self.project[DIFFERENCES].pop()
        for hardware in ("preserve_source", "target_binding"):
            with self.subTest(hardware=hardware):
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    fatcat.compose_project_settings(self.project, self.request(list(range(7)), hardware=hardware))
                detail = raised.exception.detail
                self.assertEqual((detail["kind"], detail["source_slicer"], detail["source_version"]),
                                 ("template_layout_error", "OrcaSlicer", "2.5.1"))
                self.assertEqual((detail["field"], detail["domain"], detail["actual_length"],
                                  detail["source_slots"], detail["target_slots"]),
                                 (DIFFERENCES, "scoped_metadata", 10, 9, 7))

    def test_legacy_scoped_difference_reader_reports_structured_error(self):
        request = {**self.request(list(range(7))), "slicer_id": "QIDIStudio",
                   "application_version": "02.07.02.73", "source_slicer": "QIDIStudio", "source_version": "02.07.02.73"}
        request.pop("build_plate_uid")
        self.project[DIFFERENCES].pop()
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            fatcat.compose_project_settings(self.project, request)
        detail = raised.exception.detail
        self.assertEqual((detail["kind"], detail["field"], detail["domain"], detail["actual_length"],
                          detail["source_slots"], detail["target_slots"], detail["source_version"]),
                         ("template_layout_error", DIFFERENCES, "scoped_metadata", 10, 9, 7, "02.07.02.73"))

    def test_final_validation_rejects_inconsistent_target_routing(self):
        # Flash's routing step assigns one variant to each slot after the Orca
        # template has projected two values per slot. Both input axes are valid.
        request = {**self.request(list(range(7))), "slicer_id": "FlashStudio",
                   "application_version": "1.7.23", "source_slicer": "OrcaSlicer",
                   "source_version": "2.5.1", "preserve_source_material_settings": False}
        request.pop("build_plate_uid")
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            fatcat.compose_project_settings(self.project, request)
        detail = raised.exception.detail
        self.assertEqual((detail["kind"], detail["domain"], detail["actual_length"], detail["target_slots"]),
                         ("template_layout_error", "material_variant", 14, 7))

    def test_device_widths_follow_the_public_parent_presets(self):
        self.project["inherits_group"][1:-1] = ["Bambu PLA Basic @BBL P1S 0.4 nozzle"] * 8 + ["Default Filament"]
        self.project[TEMPERATURE] = [str(i) for i in range(33)]
        out = fatcat.compose_project_settings(self.project, self.request([8, 0]))["project_settings"]
        self.assertEqual(out[TEMPERATURE], ["32", "0", "1", "2", "3"])

    def test_native_short_variant_encodings_follow_their_owners(self):
        self.project["additional_cooling_fan_speed"] = [str(i) for i in range(9)]
        self.project["nozzle_temperature"] = ["210"]
        out = fatcat.compose_project_settings(self.project, self.request([8, 2]))["project_settings"]
        self.assertEqual(out["additional_cooling_fan_speed"], ["8", "2"])
        self.assertEqual(out["nozzle_temperature"], ["210", "210"])

    def test_single_truncated_scope_is_rejected_without_overrides(self):
        request = self.request(list(range(7)))
        del request["process_settings"]
        self.project[DIFFERENCES] = ["wall_loops"]
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            fatcat.compose_project_settings(self.project, request)
        self.assertEqual(raised.exception.detail["field"], DIFFERENCES)
        self.assertEqual(raised.exception.detail["actual_length"], 1)

    def test_unknown_patch_projects_shared_roles_and_refuses_ambiguous_ones(self):
        request = {**self.request([8, 0]), "source_version": "2.5.2"}
        del self.project[TEMPERATURE]
        ambiguous = self.project.pop("additional_cooling_fan_speed")
        out = fatcat.compose_project_settings(self.project, request)["project_settings"]
        self.assertEqual(out["filament_ids"], ["ID8", "ID0"])
        self.assertEqual(out["nozzle_temperature"], projected(self.project["nozzle_temperature"], [2] * 9, [8, 0]))
        self.project["additional_cooling_fan_speed"] = ambiguous
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            fatcat.compose_project_settings(self.project, request)
        self.assertEqual(raised.exception.detail["field"], "additional_cooling_fan_speed")

    def test_ownerless_saved_format_requires_one_matrix_plane_per_nozzle(self):
        project = {"version": "02.08.01.55", "nozzle_diameter": ["0.4", "0.4"],
                   "filament_settings_id": ["Material A", "Material B"], MATRIX: ["0", "90", "100", "0"]}
        target = json.dumps({"slicer_id": "OrcaSlicer", "application_version": "2.5.3"})
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            fatcat.read_project_layout(json.dumps(project), target)
        self.assertEqual((raised.exception.detail["field"], raised.exception.detail["source_slicer"],
                          raised.exception.detail["source_version"]), (MATRIX, "", "02.08.01.55"))


class OrcaSavedFormatTests(unittest.TestCase):
    target = {"slicer_id": "OrcaSlicer", "application_version": "2.5.3"}
    xml = '<model><metadata name="Application">OrcaSlicer-2.4.2</metadata></model>'
    speeds = "filament_adaptive_volumetric_speed"

    def setUp(self):
        self.project = {
            "version": "02.06.00.51", "from": "project",
            "printer_model": "Bambu Lab P1S", "printer_settings_id": "Bambu Lab P1S 0.4 nozzle",
            "print_settings_id": "Synthetic process", "curr_bed_type": "Textured PEI Plate",
            "nozzle_diameter": ["0.4"], "filament_settings_id": ["Material A", "Material B"],
            "filament_colour": ["#123456", "#789ABC"], "filament_type": ["PLA", "PLA"],
            OWNERS: ["1", "1", "2", "2"], VARIANT_NAMES: VARIANTS[:2] * 2,
            self.speeds: ["0", "1", "1", "0"], MATRIX: ["0", "120", "150", "0"],
        }

    def test_archive_and_settings_only_readers_agree(self):
        raw = json.dumps(self.project)
        selector = json.dumps(self.target)
        slots = json.loads(fatcat.read_project_material_slots(raw, "<config/>", selector))
        self.assertEqual([s["material_id"] for s in slots], self.project["filament_settings_id"])
        layout = json.loads(fatcat.read_project_layout(raw, selector))
        for xml in (None, self.xml):
            with self.subTest(xml=bool(xml)):
                metadata = json.loads(fatcat.read_source_metadata(raw, "<config/>", selector, xml))
                self.assertEqual(metadata["slots"], slots)
                self.assertEqual(metadata["layout"], layout)
                self.assertEqual(metadata["project_settings"], self.project)
                self.assertEqual(metadata["source_version"], "2.4.2" if xml else None)

    def test_ownerless_format_validates_each_extruder_plane(self):
        project = dict(self.project, nozzle_diameter=["0.4", "0.4"])
        for field in ("from", OWNERS, VARIANT_NAMES, self.speeds):
            del project[field]
        selector = json.dumps(self.target)
        raw = json.dumps(project)  # Two nozzles require two planes in a 2.4.2 project.
        for api, args in ((fatcat.read_project_layout, (raw, selector)),
                          (fatcat.read_project_material_slots, (raw, "<config/>", selector)),
                          (fatcat.read_source_metadata, (raw, "<config/>", selector)),
                          (fatcat.read_source_metadata, (raw, "<config/>", selector, self.xml))):
            with self.subTest(api=api.__name__, xml=len(args) == 4):
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    api(*args)
                detail = raised.exception.detail
                self.assertEqual((detail["field"], detail["domain"], detail["source_version"]),
                                 (MATRIX, "flush_matrix", "2.4.2"))
        project[MATRIX] += ["0", "210", "240", "0"]
        self.assertEqual(json.loads(fatcat.read_project_layout(json.dumps(project), selector))["extruder_count"], 2)
        # The retained 2.2.4 tool changer uses one shared plane.
        legacy = json.dumps({**self.target, "source_version": "2.2.4"})
        self.assertEqual(json.loads(fatcat.read_project_layout(raw, legacy))["extruder_count"], 2)

    def test_foreign_target_keeps_the_producers_field_domains(self):
        # This option is present in Orca's bundled BBL presets. Orca keeps it
        # opaque, while Bambu's target contract declares material variant groups.
        project = {**self.project, "filament_pre_cooling_temperature": ["170", "175", "180", "185"]}
        for slicer, version in (("FlashStudio", "1.7.23"), ("BambuStudio", TARGET_VERSION)):
            selector = {"slicer_id": slicer, "application_version": version}
            for xml, hints in ((None, {"source_slicer": "OrcaSlicer"}), (self.xml, {})):
                with self.subTest(target=slicer, xml=bool(xml)):
                    selected = json.dumps({**selector, **hints})
                    metadata = json.loads(fatcat.read_source_metadata(json.dumps(project), "<config/>", selected, xml))
                    self.assertEqual(metadata["project_settings"], project)
                    self.assertEqual([s["preview_color"] for s in metadata["slots"]], project["filament_colour"])
                    broken = {**project, self.speeds: ["0", "1", "1"]}
                    with self.assertRaises(fatcat.ProjectValidationError) as raised:
                        fatcat.read_source_metadata(json.dumps(broken), "<config/>", selected, xml)
                    self.assertEqual(raised.exception.detail["field"], self.speeds)
                    self.assertEqual(raised.exception.detail["source_version"], "2.4.2")

    def test_reorder_and_merge_use_each_sources_version(self):
        project = self.project
        expected = project[self.speeds][2:] + project[self.speeds][:2]
        for hardware in ("preserve_source", "target_binding"):
            with self.subTest(hardware=hardware):
                request = {**selection(project, [1, 0], hardware=hardware), **self.target}
                reordered = fatcat.compose_project_settings(project, request)["project_settings"]
                self.assertEqual(reordered[self.speeds], expected)
                other = {**project, self.speeds: ["1", "1", "0", "0"]}
                sources = []
                for out, (src, slot) in enumerate(((project, 1), (other, 0))):
                    entry = {"source_id": f"source-{out}", "slots": [{
                        "source_slot_id": out, "source_slot_index": slot,
                        "slot_name": src["filament_settings_id"][slot],
                        "material_id": src["filament_settings_id"][slot],
                        "preview_color": src["filament_colour"][slot],
                    }]}
                    if out:
                        entry["project_settings"] = src
                    sources.append(entry)
                request = {**request_for(project, hardware), **self.target, "merge_sources": sources,
                           "merge_default_project": {key: project[key] for key in
                                                     ("printer_model", "nozzle_diameter", MATRIX)}}
                merged = fatcat.compose_project_settings(project, request)["project_settings"]
                self.assertEqual(merged[self.speeds], project[self.speeds][2:] + other[self.speeds][:2])
                key = "compatible_machine_expression_group"
                for left, right in ((["printer"], ["printer"]), ([""], []), ([], [""]), ([], [])):
                    with self.subTest(left=left, right=right):
                        first = {**project, key: ["process", "A", "B", *left]}
                        sources[1]["project_settings"] = {**other, key: ["process", "C", "D", *right]}
                        out = fatcat.compose_project_settings(first, request)["project_settings"]
                        self.assertEqual(out[key], ["process", "B", "C", *(left or right)])
                sources[1]["project_settings"] = {**other, key: ["process", "C", "D", "printer"]}
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    fatcat.compose_project_settings({**project, key: ["process", "A", "B"]}, request)
                self.assertEqual(raised.exception.detail["field"], key)


class NativeSlotEncodingTests(unittest.TestCase):
    orca = {"source_slicer": "OrcaSlicer", "source_version": "2.5.1"}
    target = {"slicer_id": "OrcaSlicer", "application_version": "2.5.3"}
    base = {"version": "02.08.01.55", "filament_settings_id": ["A", "B"],
            "filament_type": ["PLA", "PLA"], "filament_diameter": ["1.75", "1.75"],
            "filament_colour": ["#112233", "#445566"], "filament_multi_colour": ["#112233", "#445566"],
            "nozzle_diameter": ["0.4"], "enable_prime_tower": "1"}
    variants = {OWNERS: ["1", "1", "2", "2"], VARIANT_NAMES: VARIANTS[:2] * 2}

    def compose(self, source, slots=(1,), *, petg=None, **options):
        palette = [{"name": "Output", "colour": source["filament_colour"][i]} for i in slots]
        if petg is not None:
            palette[petg]["material_type"] = "PETG"
        request = {**self.target, "hardware_mode": "preserve_source", "filament_slot_mode": "compact",
                   "filament_source_slots": list(slots), "source_materials": palette,
                   "preserve_source_material_settings": petg is None, **options}
        return fatcat.compose_project_settings(source, request)["project_settings"]

    def test_orca_242_preset_only_bed_temperatures_follow_the_material(self):
        source = {**self.base, "version": "02.06.00.51", "bed_temperature": ["60", "75"],
                  "bed_temperature_initial_layer": ["65", "80"]}
        out = self.compose(source, (1, 0), source_slicer="OrcaSlicer", source_version="2.4.2")
        self.assertEqual(out["bed_temperature"], ["75", "60"])
        self.assertEqual(out["bed_temperature_initial_layer"], ["80", "65"])

    def test_serialized_thermal_vectors_use_the_same_slot_axes(self):
        high, temp = "nozzle_temperature_range_high", "nozzle_temperature"
        source = {**self.base, **self.variants, temp: ["210"] * 4}
        for encoded, rows in (("225", ["225"]), ("225, 226, 210, 211", ["225", "226", "210", "211"])):
            for slots, edit in (((0, 1), 0), ((0, 1), 1), ((1, 0), 1), ((1,), None)):
                with self.subTest(encoded=encoded, slots=slots, edit=edit):
                    out = self.compose({**source, high: encoded}, slots, petg=edit, **self.orca)
                    control = self.compose({**source, high: rows}, slots, petg=edit, **self.orca)
                    self.assertEqual(out, control)
                    if edit is not None:
                        self.assertEqual(out[high][edit * 2:edit * 2 + 2], ["270", "270"])
            for hints in ({}, {"source_slicer": "OrcaSlicer", "source_version": "2.5.2"}):
                with self.subTest(encoded=encoded, hints=hints):
                    with self.assertRaises(fatcat.ProjectValidationError) as error:
                        self.compose({**source, high: encoded}, (0, 1), petg=1, **hints)
                    self.assertEqual((error.exception.detail["field"], error.exception.detail["domain"]),
                                     (high, "unresolved_slot_axis"))
        ownerless = {**self.base, high: "225", temp: ["210", "210"]}
        self.assertEqual(self.compose(ownerless, (0, 1), petg=0, **self.orca)[high], ["270", "225"])

    def test_aligned_unresolved_limits_preserve_values_and_report_the_actual_edit(self):
        high, low, temp = "nozzle_temperature_range_high", "nozzle_temperature_range_low", "nozzle_temperature"
        future = {"source_slicer": "OrcaSlicer", "source_version": "2.5.2"}
        for variants in ({}, self.variants):
            width = 2 if variants else 1
            for hints in ({}, future):
                for mode in ("compact", "preserve"):
                    opts = {**hints, "filament_slot_mode": mode}
                    for slot in (0, 1):
                        source = {**self.base, **variants, high: ["270"] * 2, low: ["230"] * 2,
                                  temp: ["235"] * (2 * width), "hot_plate_temp": ["55", "60"],
                                  "chamber_temperature": ["35", "40"]}
                        with self.subTest(width=width, source=hints, mode=mode, slot=slot):
                            out = self.compose(source, (0, 1), petg=slot, **opts)
                            self.assertEqual(out[temp], [v for i in range(2) for v in ["255" if i == slot else "235"] * width])
                            self.assertEqual(out["hot_plate_temp"], ["70", "60"] if slot == 0 else ["55", "70"])
                            for field in (high, low, "chamber_temperature"):
                                self.assertEqual(out[field], source[field])
        for high_value in (["270"], ["270", "270"], "270", "270, 270", [270, 270]):
            source = {**self.base, high: high_value, low: ["230", "230"], temp: ["235", "235"]}
            with self.subTest(high_value=high_value):
                self.assertEqual(self.compose(source, (0, 1), petg=0, **future)[high], high_value)
                with self.assertRaises(fatcat.ProjectValidationError) as error:
                    self.compose({**source, low: "220,230"}, (0, 1), petg=0, **future)
                self.assertEqual((error.exception.detail["field"], error.exception.detail["domain"]),
                                 (low, "unresolved_slot_axis"))
        for field in ("bed_temperature", "bed_temperature_initial_layer"):
            for values in (["70", "70"], "70,70"):
                with self.subTest(field=field, values=values):
                    out = self.compose({**self.base, field: values}, (0, 1), petg=1, **future)
                    self.assertEqual(out[field], values)
        # Bambu's scalar note can start with a quote even when it is not an Orca string list.
        notes = '"Unfinished note'
        self.assertEqual(self.compose({**self.base, "filament_notes": notes}, (0, 1), petg=0)["filament_notes"], notes)

    def test_serialized_variant_labels_and_routes_follow_the_native_field_type(self):
        label, other = VARIANTS[:2]
        route = "filament_nozzle_map"
        source = {**self.base, "printer_settings_id": "Machine, A; B"}
        for field, encoded, rows in ((VARIANT_NAMES, label, [label]),
                (VARIANT_NAMES, label + ";" + other, [label, other]),
                (VARIANT_NAMES, '"Label, A; B";"C\\"D"', ["Label, A; B", 'C"D']),
                (OWNERS, "1,2", ["1", "2"]), (route, "1", ["1"]), (route, "0", ["0"]),
                (route, "1,0", ["1", "0"])):
            for slots in ((0, 1), (1,), (1, 0)):
                with self.subTest(field=field, encoded=encoded, slots=slots):
                    actual = self.compose({**source, field: encoded}, slots, **self.orca)
                    self.assertEqual(actual, self.compose({**source, field: rows}, slots, **self.orca))
                    self.assertEqual(actual["printer_settings_id"], source["printer_settings_id"])
                    if field == route and slots == (1,):
                        self.assertEqual(actual[field], ["0"])
        for bad in ('"unclosed', '"A"junk', 'A;""'):
            with self.subTest(bad=bad):
                with self.assertRaises(fatcat.ProjectValidationError) as error:
                    self.compose({**source, VARIANT_NAMES: bad}, (0, 1), **self.orca)
                self.assertEqual(error.exception.detail["field"], VARIANT_NAMES)
        native = {**source, "version": "2.5.1", OWNERS: ["1", "2"]}
        self.assertEqual(self.compose({**native, VARIANT_NAMES: label}, (1,)),
                         self.compose({**native, VARIANT_NAMES: [label]}, (1,)))

    def test_unresolved_temperature_limits_require_exact_integers(self):
        field = "nozzle_temperature_range_high"
        future = {"source_slicer": "OrcaSlicer", "source_version": "2.5.2"}
        for hints in ({}, future):
            for good in (["270", "\t270\r"], " 270 ,270", [270, 270]):
                with self.subTest(hints=hints, good=good):
                    self.assertEqual(self.compose({**self.base, field: good}, (0, 1), petg=0, **hints)[field], good)
            for token in ("270.0", "2.7e2", "269.99999999999999", "27e1", "2700e-1"):
                for value in (["270", token], f"270,{token}"):
                    with self.subTest(hints=hints, value=value):
                        with self.assertRaises(fatcat.ProjectValidationError) as error:
                            self.compose({**self.base, field: value}, (0, 1), petg=1, **hints)
                        self.assertEqual((error.exception.detail["kind"], error.exception.detail["domain"],
                                          error.exception.detail["field"]),
                                         ("template_layout_error", "unresolved_slot_axis", field))
        for key, value in (("nozzle_temperature_range_low", "2.3e2"), ("bed_temperature", "7e1")):
            with self.subTest(field=key):
                with self.assertRaises(fatcat.ProjectValidationError) as error:
                    self.compose({**self.base, key: [value, value]}, (0, 1), petg=0, **future)
                self.assertEqual((error.exception.detail["domain"], error.exception.detail["field"]),
                                 ("unresolved_slot_axis", key))

    def test_nozzle_route_arrays_trim_the_same_ascii_whitespace_as_csv(self):
        field = "filament_nozzle_map"
        for slots in ((0, 1), (1, 0), (1,)):
            for rows in ([" 0 "], ["\t1\r", "\n\v0\f"]):
                with self.subTest(slots=slots, rows=rows):
                    expected = self.compose({**self.base, field: [s.strip() for s in rows]}, slots, **self.orca)
                    for value in (rows, ",".join(rows)):
                        self.assertEqual(self.compose({**self.base, field: value}, slots, **self.orca), expected)
        for token in ("", " \t", " 9 ", "0 0", "\u00a00", "-1", "+0", "00"):
            with self.subTest(token=token):
                with self.assertRaises(fatcat.ProjectValidationError) as error:
                    self.compose({**self.base, field: ["0", token]}, (0,), **self.orca)
                self.assertEqual((error.exception.detail["kind"], error.exception.detail["field"]),
                                 ("template_layout_error", field))

    def test_invalid_nozzle_routes_are_rejected_at_every_source_position(self):
        field = "filament_nozzle_map"
        for slots, route in ((1, ["9"]), (1, "9"), (1, 9), (2, ["9"]), (2, ["9", "0"]),
                             (2, ["0", "9"]), (2, "0,9")):
            source = {k: v[:slots] if isinstance(v, list) else v for k, v in self.base.items()}
            with self.subTest(count=slots, route=route):
                with self.assertRaises(fatcat.ProjectValidationError) as error:
                    self.compose({**source, field: route}, (0,), **self.orca)
                self.assertEqual((error.exception.detail["kind"], error.exception.detail["field"]),
                                 ("template_layout_error", field))
                zero = self.compose({**source, field: ["0"] * slots}, (0,), **self.orca)
                self.assertEqual(zero[field], ["0"])

    def test_readers_share_the_decoded_slot_data_and_preserve_raw_settings(self):
        raw = {**self.base, "filament_settings_id": '"A, B";C', "filament_colour": "#112233;#445566",
               VARIANT_NAMES: VARIANTS[0], "filament_nozzle_map": "1,0"}
        full = {**raw, "filament_settings_id": ["A, B", "C"], "filament_colour": self.base["filament_colour"],
                VARIANT_NAMES: [VARIANTS[0]], "filament_nozzle_map": ["1", "0"]}
        selector = json.dumps({**self.target, **self.orca})
        source = json.dumps(raw)
        info = json.loads(fatcat.read_source_metadata(source, "<config/>", selector))
        control = json.loads(fatcat.read_source_metadata(json.dumps(full), "<config/>", selector))
        self.assertEqual(info["project_settings"], raw)
        self.assertEqual(info["slots"], control["slots"])
        self.assertEqual(info["layout"], control["layout"])
        self.assertEqual(json.loads(fatcat.read_project_material_slots(source, "<config/>", selector)), info["slots"])
        self.assertEqual(json.loads(fatcat.read_project_layout(source, selector)), info["layout"])

    def test_identity_petg_edits_require_proven_thermal_axes(self):
        temp, low, high = "nozzle_temperature", "nozzle_temperature_range_low", "nozzle_temperature_range_high"
        unknown = {"source_slicer": "OrcaSlicer", "source_version": "2.5.2"}
        bambu = {"source_slicer": "BambuStudio", "source_version": "02.08.01.55"}
        for variants in ({}, self.variants):
            width = 2 if variants else 1
            source = {**self.base, **variants, temp: ["210"] * (2 * width), low: ["190"] * 2, high: ["225"] * 2}
            for hints in ({}, unknown, bambu, self.orca):
                for mode in ("compact", "preserve"):
                    opts = {**hints, "filament_slot_mode": mode}
                    with self.subTest(width=width, hints=hints, mode=mode):
                        unchanged = self.compose(source, (0, 1), **opts)
                        self.assertEqual([unchanged[k] for k in (temp, low, high)], [source[k] for k in (temp, low, high)])
                    for slot in (0, 1):
                        with self.subTest(width=width, hints=hints, mode=mode, slot=slot):
                            if hints in ({}, unknown):
                                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                                    self.compose(source, (0, 1), petg=slot, **opts)
                                detail = raised.exception.detail
                                self.assertEqual((detail["kind"], detail["domain"], detail["source_slots"], detail["target_slots"]),
                                                 ("template_layout_error", "unresolved_slot_axis", 2, 2))
                                self.assertIn(detail["field"], (low, high))
                            else:
                                out = self.compose(source, (0, 1), petg=slot, **opts)
                                for key, original, value, stride in ((temp, "210", "255", width),
                                        (low, "190", "230", width if hints == self.orca else 1),
                                        (high, "225", "270", width if hints == self.orca else 1)):
                                    self.assertEqual(out[key], [value if i == slot else original for i in (0, 1) for _ in range(stride)])
        # An unrelated unresolved field can stay verbatim during an identity edit.
        source = {**self.base, **self.variants, temp: ["210"] * 4, "filament_bridge_speed": ["11", "12", "21", "22"]}
        self.assertEqual(self.compose(source, (0, 1), petg=1)["filament_bridge_speed"], source["filament_bridge_speed"])
        for key in (low, high):
            with self.subTest(key=key):
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    self.compose({**source, key: ["200"] * 2}, (0, 1), petg=0)
                self.assertEqual(raised.exception.detail["field"], key)
        with self.assertRaises(fatcat.ProjectValidationError):
            self.compose({**self.base, **self.variants, high: ["225"] * 2}, (1, 0), petg=0)

    def test_orca_short_owner_and_label_prefixes_match_full_tables(self):
        default, other = VARIANTS[:2]
        for count, owners, labels in ((2, ["1", "2"], [default]), (2, ["1"], [default]),
                (2, ["1", "2"], [default, default]), (9, None, [default, default]),
                (9, ["1", "1"], [other, default]), (2, ["1"], []), (2, [], [other])):
            with self.subTest(count=count, owners=owners, labels=labels):
                source = {"version": "02.08.01.55", "filament_settings_id": [f"Material {s}" for s in range(count)],
                          "filament_colour": [f"#{s:02X}2244" for s in range(count)], VARIANT_NAMES: labels}
                if owners is not None:
                    source[OWNERS] = owners
                original = [*labels, *[default] * (count - len(labels))]
                full = {**source, OWNERS: [str(s + 1) for s in range(count)], VARIANT_NAMES: original}
                for slots in (tuple(range(count)), (count - 1,), (count - 1, 0)):
                    actual = self.compose(source, slots, **self.orca)
                    self.assertEqual(actual, self.compose(full, slots, **self.orca))
                    self.assertEqual(actual[OWNERS], [str(s + 1) for s in range(len(slots))])
                    self.assertEqual(actual[VARIANT_NAMES], [original[s] for s in slots])
        for bad, key in (({OWNERS: ["0"]}, OWNERS), ({OWNERS: ["2"]}, OWNERS), ({OWNERS: ["3"]}, OWNERS),
                         ({OWNERS: ["bogus"]}, OWNERS), ({OWNERS: [None]}, OWNERS),
                         ({VARIANT_NAMES: [""]}, VARIANT_NAMES), ({VARIANT_NAMES: [None]}, VARIANT_NAMES),
                         ({**self.variants, VARIANT_NAMES: [default]}, VARIANT_NAMES),
                         ({**self.variants, VARIANT_NAMES: [default] * 3}, VARIANT_NAMES)):
            with self.subTest(bad=bad):
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    self.compose({**self.base, **bad}, **self.orca)
                self.assertEqual((raised.exception.detail["kind"], raised.exception.detail["field"]),
                                 ("template_layout_error", key))

    def test_orca_short_routes_keep_the_first_slot_and_fill_missing_routes(self):
        nozzle, extruder, volume = "filament_nozzle_map", "filament_map", "filament_volume_map"
        dual = {"nozzle_diameter": ["0.4", "0.4"]}
        hybrid = {"nozzle_volume_type": ["Hybrid"], "extruder_max_nozzle_count": ["4"],
                  "extruder_nozzle_stats": ["Standard#2|High Flow#1"]}
        three_nozzles = {"extruder_max_nozzle_count": ["3"]}
        for key, first, fill, hardware in ((nozzle, "0", "0", {}), (nozzle, "1", "0", {}), (nozzle, "1", "0", dual),
                (nozzle, "2", "0", hybrid), (nozzle, "2", "0", three_nozzles), (nozzle, 0, 0, {}),
                (extruder, "2", "1", dual), (volume, "1", "0", hybrid), (volume, "6", "0", hybrid)):
            short = {**self.base, **hardware, key: [first]}
            control = {**short, key: [first, fill]}
            for slots, mode in (((0, 1), "preserve"), ((1,), "compact"), ((1, 0), "compact")):
                with self.subTest(key=key, first=first, hardware=hardware, slots=slots):
                    opts = {**self.orca, "filament_slot_mode": mode}
                    out = self.compose(short, slots, **opts)
                    self.assertEqual(out, self.compose(control, slots, **opts))
                    self.assertEqual(out[key], [control[key][s] for s in slots])
        for key, value, hardware in ((nozzle, "9", {}), (nozzle, "-1", {}), (nozzle, "2", dual), (nozzle, "3", hybrid),
                (nozzle, "3", three_nozzles), (nozzle, "2", {**hybrid, "nozzle_volume_type": ["Standard"]}),
                (extruder, "0", dual), (extruder, "3", dual), (volume, "4", {}), (volume, "9", {})):
            with self.subTest(key=key, value=value):
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    self.compose({**self.base, **hardware, key: [value]}, **self.orca)
                self.assertEqual((raised.exception.detail["domain"], raised.exception.detail["field"]), ("material", key))

    def test_petg_changes_only_the_selected_materials_effective_variant_rows(self):
        fan = "additional_cooling_fan_speed"
        for producer, version, short in (("OrcaSlicer", "2.5.1", ["210"]),
                                         ("OrcaSlicer", "2.5.1", ["205", "218"]),
                                         ("BambuStudio", "02.08.01.55", ["210", "210"])):
            native = {**self.base, **self.variants, "nozzle_temperature": short}
            if producer == "OrcaSlicer":
                native[fan] = ["30"]
            else:
                native["filament_is_mixed"] = ["0"]
            one_per_slot = short * 2 if len(short) == 1 else short
            full = {**native, "nozzle_temperature": [v for v in one_per_slot for _ in range(2)]}
            for slots, petg, mode in (((0, 1), 0, "preserve"), ((0, 1), 1, "preserve"),
                                      ((1, 0), 1, "compact"), ((0,), 0, "preserve")):
                with self.subTest(producer=producer, short=short, slots=slots, petg=petg):
                    args = dict(source_slicer=producer, source_version=version, filament_slot_mode=mode, petg=petg)
                    out = self.compose(native, slots, **args)
                    control = self.compose(full, slots, **args)
                    retained = list(slots) + (list(range(len(slots), 2)) if mode == "preserve" else [])
                    expected = [("255" if i == petg else one_per_slot[slot])
                                for i, slot in enumerate(retained) for _ in range(2)]
                    self.assertEqual(out["nozzle_temperature"], expected)
                    self.assertEqual(out["nozzle_temperature"], control["nozzle_temperature"])
                    self.assertIn("nozzle_temperature", tokens(out[DIFFERENCES][petg + 1]))
                    self.assertNotIn("nozzle_temperature", tokens(out[DIFFERENCES][2 - petg]))
                    if producer == "BambuStudio":
                        self.assertEqual(out["filament_is_mixed"], ["0"])
                    elif mode == "preserve":
                        self.assertEqual(out[fan], ["30"])
        already_petg_temp = {**self.base, **self.variants, "nozzle_temperature": ["255"]}
        no_change = self.compose(already_petg_temp, (0, 1), petg=1, **self.orca)
        self.assertEqual(no_change["nozzle_temperature"], ["255"])
        self.assertNotIn("nozzle_temperature", tokens(no_change[DIFFERENCES][2]))
        unequal = {**self.base, OWNERS: ["1", "2", "2", "2"], VARIANT_NAMES: [VARIANTS[0], *VARIANTS],
                   "nozzle_temperature": ["205", "218"]}
        for petg, expected in ((0, ["255", "255", "255", "205"]), (1, ["218", "218", "218", "255"])):
            self.assertEqual(self.compose(unequal, (1, 0), petg=petg, **self.orca)["nozzle_temperature"], expected)

    def test_shared_saved_format_needs_a_producer_only_for_conflicting_slot_axes(self):
        bridge = "filament_bridge_speed"
        source = {**self.base, **self.variants, bridge: ["11", "12", "21", "22"]}
        for target in (self.target, {"slicer_id": "BambuStudio", "application_version": TARGET_VERSION}):
            for slots in ((1,), (1, 0)):
                with self.subTest(target=target, slots=slots):
                    with self.assertRaises(fatcat.ProjectValidationError) as raised:
                        self.compose(source, slots, **target)
                    detail = raised.exception.detail
                    self.assertEqual((detail["kind"], detail["field"], detail["domain"], detail["source_slicer"],
                                      detail["source_slots"], detail["target_slots"]),
                                     ("template_layout_error", bridge, "unresolved_slot_axis", "", 2, len(slots)))
                    self.assertEqual(detail["source_version"], "02.08.01.55")
            self.assertEqual(self.compose(source, (0, 1), **target)[bridge], source[bridge])
            common = {**self.base, **self.variants, "nozzle_temperature": ["201", "202", "211", "212"]}
            self.assertEqual(self.compose(common, **target)["nozzle_temperature"], ["211", "212"])
        for slicer, expected in (("BambuStudio", ["21", "22"]), ("OrcaSlicer", source[bridge])):
            for annotated, hints in ((source, {"source_slicer": slicer}),
                                     ({**source, "source_slicer": slicer}, {}), ({**source, "slicer_id": slicer}, {})):
                self.assertEqual(self.compose(annotated, **hints)[bridge], expected)
            release = "2.5.1" if slicer == "OrcaSlicer" else "02.08.01.55"
            xml = f'<model><metadata name="Application">{slicer}-{release}</metadata></model>'
            snapshot = json.loads(fatcat.read_source_metadata(json.dumps(source), "<config/>", json.dumps(self.target), xml))
            self.assertEqual(snapshot["source_slicer"], slicer)
            self.assertEqual(self.compose(snapshot["project_settings"], source_slicer=snapshot["source_slicer"],
                                          source_version=snapshot["source_version"])[bridge], expected)
        fan = "additional_cooling_fan_speed"  # One per material in Bambu, one per variant in Orca.
        with_fan = {**self.base, **self.variants, fan: ["11", "12", "21", "22"]}
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            self.compose(with_fan)
        self.assertEqual(raised.exception.detail["field"], fan)
        for producer, release in (("OrcaSlicer", "2.5.1"), ("BambuStudio", "02.08.01.55")):
            xml = f'<model><metadata name="Application">{producer}-{release}</metadata></model>'
            args = (json.dumps(with_fan), "<config/>", json.dumps(self.target), xml)
            if producer == "OrcaSlicer":
                self.assertEqual(json.loads(fatcat.read_source_metadata(*args))["source_version"], release)
            else:
                with self.assertRaises(fatcat.ProjectValidationError) as raised:
                    fatcat.read_source_metadata(*args)
                self.assertEqual((raised.exception.detail["domain"], raised.exception.detail["source_version"]),
                                 ("material", release))

    def test_ownerless_unknown_patch_requires_consensus_for_crop_and_reorder(self):
        fan = "initial_layer_fan_speed"
        for version in ("2.5.2", "02.08.01.56", "2.10.0", "2.4.3", "02.06.00.52", "unindexed"):
            source = {**self.base, "version": version, fan: ["11", "77"]}
            for slots in ((1,), (1, 0)):
                with self.subTest(version=version, slots=slots):
                    with self.assertRaises(fatcat.ProjectValidationError) as raised:
                        self.compose(source, slots, source_slicer="OrcaSlicer")
                    detail = raised.exception.detail
                    self.assertEqual((detail["kind"], detail["field"], detail["domain"]),
                                     ("template_layout_error", fan, "unresolved_slot_axis"))
            self.assertEqual(self.compose(source, (0, 1), source_slicer="OrcaSlicer")[fan], ["11", "77"])
            source.pop(fan)
            self.assertEqual(self.compose(source, source_slicer="OrcaSlicer")["filament_settings_id"], ["B"])
        anonymous = {**self.base, "version": "development", fan: ["11", "77"]}
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            self.compose(anonymous)
        self.assertEqual(raised.exception.detail["field"], fan)
        u1 = {**anonymous, "printer_model": "Snapmaker U1", "nozzle_diameter": ["0.4"] * 4,
              MATRIX: ["0", "90", "110", "0"]}
        for hints in ({"source_slicer": "OrcaSlicer"}, {"source_version": "2.5.2"}, {"source_version": "02.08.01.56"}):
            with self.assertRaises(fatcat.ProjectValidationError) as raised:
                self.compose(u1, **hints)
            self.assertEqual(raised.exception.detail["field"], MATRIX)

    def test_ownerless_orca_default_variant_is_filled_before_selection(self):
        for labels in ([VARIANTS[0]], [VARIANTS[0]] * 2, [VARIANTS[1]]):
            source = {**self.base, VARIANT_NAMES: labels}
            effective = [labels[0], VARIANTS[0]]
            for slots in ((0, 1), (1,), (1, 0)):
                with self.subTest(labels=labels, slots=slots):
                    self.assertEqual(self.compose(source, slots, **self.orca)[VARIANT_NAMES],
                                     [effective[s] for s in slots])
        for labels in ([""], [None]):
            with self.assertRaises(fatcat.ProjectValidationError):
                self.compose({**self.base, VARIANT_NAMES: labels}, **self.orca)

    def test_native_orca_archive_registration_and_routing_defaults(self):
        key = "compatible_machine_expression_group"
        routes = {"filament_map": ["1"], "filament_nozzle_map": ["1"], "filament_volume_map": ["0"]}
        source = {**self.base, **self.variants, **routes, "nozzle_volume_type": ["Standard"], PAIRS: ["140"] * 8,
                  key: ["process", "A machine", "B machine", "printer"]}
        xml = ('<model><metadata name="Application">BambuStudio-02.08.01.55</metadata>'
               '<metadata name="OrcaSlicer">2.5.1</metadata></model>')
        snapshot = json.loads(fatcat.read_source_metadata(json.dumps(source), "<config/>", json.dumps(self.target), xml))
        self.assertEqual((snapshot["source_slicer"], snapshot["source_version"]), ("OrcaSlicer", "2.5.1"))
        self.assertEqual(snapshot["project_settings"], source)
        full = {"filament_map": ["1", "1"], "filament_nozzle_map": ["1", "0"], "filament_volume_map": ["0", "0"]}
        for slots in ((0, 1), (1,), (1, 0)):
            with self.subTest(slots=slots):
                out = self.compose(source, slots, **self.orca)
                self.assertEqual(out[PAIRS], ["140"] * (2 * len(slots)))
                self.assertEqual(out[key], ["process", *[source[key][i + 1] for i in slots], "printer"])
                for name, values in full.items():
                    self.assertEqual(out[name], [values[i] for i in slots])
        for name in routes:
            with self.subTest(invalid=name), self.assertRaises(fatcat.ProjectValidationError) as raised:
                self.compose({**source, name: ["9"]}, **self.orca)
            self.assertEqual(raised.exception.detail["field"], name)
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            self.compose({**source, key: source[key] + ["extra"]}, **self.orca)
        self.assertEqual(raised.exception.detail["field"], key)

    def test_orca_242_saved_singletons_follow_reordered_materials(self):
        source = {**self.base, "version": "02.06.00.51", OWNERS: ["1", "2"],
                  VARIANT_NAMES: [VARIANTS[0]] * 2, "activate_air_filtration_during_print": ["1"],
                  "nozzle_temperature": ["220", "255"]}
        for slots in ((1, 0), (1,)):
            with self.subTest(slots=slots):
                out = self.compose(source, slots, source_slicer="OrcaSlicer", source_version="2.4.2")
                self.assertEqual(out["activate_air_filtration_during_print"], ["1"] * len(slots))
                self.assertEqual(out["nozzle_temperature"], [source["nozzle_temperature"][s] for s in slots])

    def test_legacy_combined_differences_are_scoped_before_recolour(self):
        source = {**self.base, **self.variants, "version": "02.06.00.51",
                  DIFFERENCES: ["wall_loops;filament_density;printer_settings_id;nozzle_diameter;machine_max_speed_x"]}
        out = self.compose(source, source_slicer="OrcaSlicer", source_version="2.4.2",
                           source_materials=[{"name": "Output", "colour": "#992323"}])
        self.assertEqual(list(map(tokens, out[DIFFERENCES])),
                         [{"wall_loops"}, {"filament_density", "filament_colour", "filament_multi_colour"},
                          {"printer_settings_id", "nozzle_diameter", "machine_max_speed_x"}])
        with self.assertRaises(fatcat.ProjectValidationError) as raised:
            self.compose(source, source_slicer="OrcaSlicer", source_version="2.5.2")
        self.assertEqual((raised.exception.detail["field"], raised.exception.detail["domain"]),
                         (DIFFERENCES, "scoped_metadata"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
