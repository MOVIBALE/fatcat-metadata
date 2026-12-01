#!/usr/bin/env python3
"""Project native slot domains and device-vector widths from pinned upstream Git objects.

Usage: python3 scripts/sync_native_slot_schema.py --bambu REPO --orca REPO
The repositories must contain the commits below. Only the generated C++ data is
needed at build/run time. No user preset or local slicer configuration is read.
"""

import argparse
from collections import ChainMap, defaultdict
from io import BytesIO
import json
from pathlib import Path, PurePosixPath
import re
import subprocess


ROOT = Path(__file__).resolve().parents[1]
BAMBU = (
    ("02.08.01.55", "ba049f6a2e08c3b6033660bb84da80c08722974b"),
    ("02.08.02.61", "926a7192574bcb9b3a732e1ec59a46d79cb45466"),
    ("02.09.01.70", "56a57d00a591360cf41bf21383915ee5bf357be5"),
    ("02.09.02.62", "23a33758933e712c6041e1f8f135f7d6b50004aa"),
)
ORCA = (
    ("2.4.2", "8500fcdccaa10b5099ac20d252af3a7c560046f1"),
    ("2.5.1", "eef7710cb102fdb51a9bcdbd9efd61047f44774a"),
    ("2.5.3", "40c05129f566f3aef354ef4f9a6b3761fc678365"),
)
SOURCE = "src/libslic3r/"
PROFILE_DIR = "resources/profiles/"
# These project vectors are filled by the full-project writer or resized in
# PresetBundle::set_num_filaments. They are outside Preset::filament_options.
PROJECT_MATERIAL = {
    "filament_settings_id", "filament_ids", "filament_colour", "filament_colour_type",
    "filament_multi_colour", "filament_map", "filament_volume_map", "filament_nozzle_map",
    "filament_diameter_map", "compatible_process_expression_group",
    "filament_is_mixed", "filament_mixed_components", "filament_mixed_sublayer_ratios",
    "filament_mixed_gradient", "filament_mixed_gradient_range", "filament_mixed_gradient_curve",
    "filament_mixed_gradient_per_part",
}
# Handled by the projector with their own axes rather than a single slot stride.
SPECIAL = {
    "flush_volumes_vector", "flush_volumes_matrix", "inherits_group",
    "different_settings_to_system", "compatible_machine_expression_group", "filament_dev_value_count",
}


def git(repo, *args, input_data=None):
    return subprocess.run(["git", "-C", str(repo), *args], check=True, input=input_data,
                          stdout=subprocess.PIPE).stdout


def native_text(repo, commit, filename):
    text = git(repo, "show", f"{commit}:{SOURCE}{filename}").decode()
    # Preserve string literals (which can contain // inside examples/URLs).
    return re.sub(r'("(?:\\.|[^"\\])*")|//[^\n]*|/\*.*?\*/',
                  lambda m: m[1] or "", text, flags=re.S)


def keys(text, name):
    match = re.search(rf'\b{name}\s*(?:=\s*)?\{{([^{{}}]*)\}}\s*;', text)
    if not match:
        raise ValueError(f"missing native declaration {name}")
    return re.findall(r'"(\w+)"', match[1])


def orca_saved_format(repo, commit, version):
    definitions = git(repo, "show", f"{commit}:version.inc").decode()
    versions = dict(re.findall(r'^set\((SoftFever_VERSION|SLIC3R_VERSION)\s+"([^"]+)"\)', definitions, re.M))
    if versions.get("SoftFever_VERSION") != version:
        raise ValueError(f"OrcaSlicer application version differs at {commit}")
    return versions["SLIC3R_VERSION"]


def option_types_from(config):
    return dict(re.findall(r'\badd(?:_nullable)?\(\s*"(\w+)"\s*,\s*(co\w+)', config))


def source_domains(preset, config, bundle):
    option_types = option_types_from(config)
    material = set(keys(preset, "s_Preset_filament_options"))
    variant = set(keys(config, "filament_options_with_variant")) | {"filament_self_index"}
    device = set(keys(config, "filament_dev_options")) if re.search(r'\bfilament_dev_options\b', config) else set()
    result = {key: "fixed" for key in option_types}
    for declaration in ("s_Preset_printer_options", "s_Preset_print_options", "s_Preset_machine_limits_options"):
        result.update(dict.fromkeys(keys(preset, declaration), "fixed"))
    result.update(dict.fromkeys(keys(bundle, "s_project_options"), "fixed"))
    # Writer skips the preset compatibility lists. Scalars in a filament preset
    # are serialized once for the whole project; only vectors are concatenated.
    for key in material - {"compatible_prints", "compatible_printers"}:
        if key in option_types and option_types[key].endswith("s"):
            result[key] = "material"
    for key in PROJECT_MATERIAL & option_types.keys():
        result[key] = "material"
    result.update(dict.fromkeys(variant, "variant"))
    result.update(dict.fromkeys(device, "device"))
    # Special groups have a caller-owned codec. They must not enter generic
    # per-material vector handling, even if a target snapshot calls them a group.
    for key in SPECIAL & result.keys():
        result[key] = "fixed"
    return result, sorted(device)


def slot_vector_encodings(config, domains):
    types = option_types_from(config)
    # Orca also declares bed-temperature vector placeholders and derives its
    # nullable filament retraction vectors from the corresponding extruder options.
    types.update(re.findall(r'\bnew_def\(\s*"(bed_temperature(?:_initial_layer)?)"\s*,\s*(co\w+)', config))
    if 'add_nullable(opt_key, it_opt->second.type)' in config:
        for key in keys(config, "filament_extruder_override_keys"):
            types[key] = types[key.removeprefix("filament_")]
    layout_keys = SPECIAL | {"nozzle_diameter", "nozzle_volume_type", "extruder_nozzle_stats",
                             "extruder_max_nozzle_count", "extruder_variant_list",
                             "bed_temperature", "bed_temperature_initial_layer"}
    encodings = {}
    for key, kind in types.items():
        if domains.get(key) not in {"material", "variant", "device"} and key not in layout_keys:
            continue
        if kind == "coStrings":
            encodings[key] = "strings"
        elif kind in {"coInts", "coFloats", "coBools", "coPercents", "coFloatsOrPercents", "coEnums"}:
            encodings[key] = "comma"
    return encodings


def profile_files(repo, commit):
    """Read native preset manifests and JSON blobs only, directly from the pinned Git tree."""
    objects = {}
    for row in git(repo, "ls-tree", "-rz", commit, PROFILE_DIR).split(b'\0'):
        if not row:
            continue
        header, path = row.split(b'\t', 1)
        path = path.decode().removeprefix(PROFILE_DIR)
        if path.endswith('.json') and ('/' not in path or any(
                component in path.split('/') for component in ('filament', 'machine', 'process'))):
            objects[path] = header.split()[-1]
    contents = BytesIO(git(repo, 'cat-file', '--batch', input_data=b'\n'.join(objects.values()) + b'\n'))
    files = {}
    for path, sha in objects.items():
        oid, typ, size = contents.readline().split()
        if oid != sha or typ != b'blob':
            raise ValueError(f"missing projected object for {path}")
        files[path] = json.loads(contents.read(int(size)).decode('utf-8-sig'))
        assert contents.read(1) == b'\n'
    return files


def device_defaults(config, device):
    definitions = {}
    for key in device:
        match = re.search(r'\badd\(\s*"'+key+r'"\s*,\s*co\w+\s*\)\s*;\s*'
                          r'def->set_default_value\(new ConfigOption\w+\s*\{\s*(""|0)\s*\}\)', config)
        if not match:
            raise ValueError(f"inspect new native device default for {key}")
        definitions[key] = ("" if match[1] == '""' else 0.0,)
    return definitions


def includes(profile):
    names = profile.get('include', [])
    return [names] if isinstance(names, str) else names


def machine_models(files, vendor, manifest):
    models = {}
    selectable = {}
    for entry in manifest.get('machine_list', []):
        profile = files[f"{vendor}/{entry['sub_path']}"]
        name = profile.get('name') or entry['name']
        model = models.get(profile.get('inherits'), '')
        for included in includes(profile):
            model = models.get(included) or model
        models[name] = profile.get('printer_model', model)
        if profile.get('instantiation') == 'true' and models[name]:
            selectable[name] = models[name]
    return selectable


def material_extensions(profiles, domains):
    """A preset-only scalar or single-valued option belongs to that material.

    Some native JSON properties (e.g. filament_contact_safe) are absent from
    PrintConfig. A multi-valued property needs a declared axis to be projected.
    """
    excluded = {'filament_id', 'setting_id', 'name', 'inherits', 'include', 'from', 'type',
                'instantiation', 'version', 'description', 'renamed_from', 'alias'}
    candidates = set()
    for category, profile in profiles:
        if category != 'filament':
            excluded.update(profile)
            continue
        for key, value in profile.items():
            if isinstance(value, str) or (isinstance(value, list) and len(value) == 1):
                candidates.add(key)
            else:
                excluded.add(key)
    domains.update(dict.fromkeys(candidates - excluded - domains.keys(), 'material'))


def registered_profiles(files):
    for path, manifest in files.items():
        if '/' not in path and isinstance(manifest, dict):
            vendor = PurePosixPath(path).stem
            for category in ('machine', 'process', 'filament'):
                for entry in manifest.get(f'{category}_list', []):
                    yield category, files[f"{vendor}/{entry['sub_path']}"]


def packaged_profiles(slicer):
    root = ROOT / 'compatibility/current-src/native-project-sources/profiles' / slicer
    for path in root.rglob('*.json'):
        for category in ('filament', 'machine', 'process'):
            if category in path.relative_to(root).parts[:-1]:
                yield category, json.loads(path.read_text(encoding='utf-8-sig'))
                break


def consensus(rows):
    return tuple(values[0] if len(set(values)) == 1 else 0 for values in zip(*rows))


def profile_widths(files, defaults, sibling_nozzles):
    # Upstream resolves within the vendor bundle, in manifest order. Includes
    # overlay only their differences from schema defaults. The profile's own
    # values override both the inherited profile and any included fragments.
    catalog = defaultdict(set)
    vendor_rows = defaultdict(dict)
    id_rows = defaultdict(set)
    # Orca loads its shared filament library before vendor-local declarations.
    manifests = [path for path in files if '/' not in path and isinstance(files[path], dict)]
    library = 'OrcaFilamentLibrary.json'
    has_library = library in manifests
    shared = ({}, {}, {})
    for path in sorted(manifests, key=lambda name: name != library):
        manifest = files[path]
        vendor = PurePosixPath(path).stem
        machines = machine_models(files, vendor, manifest)
        resolved, identities, printer_lists = (ChainMap({}, base) for base in shared)
        direct = defaultdict(set)
        by_model = defaultdict(set)
        for entry in manifest.get('filament_list', []):
            profile = files[f"{vendor}/{entry['sub_path']}"]
            name = profile['name']
            if name != entry['name'] or name in resolved.maps[0]:
                raise ValueError(f"inspect duplicate or inconsistent native profile {vendor}/{name}")
            values = dict(resolved[profile['inherits']] if 'inherits' in profile else defaults)
            printers = printer_lists.get(profile.get('inherits'), [])
            for include in includes(profile):
                for key, items in resolved[include].items():
                    if items != defaults[key]:
                        values[key] = items
                if printer_lists[include]:
                    printers = printer_lists[include]
            for key in defaults.keys() & profile.keys():
                items = profile[key]
                if not isinstance(items, list) or not items:
                    raise ValueError(f"inspect native vector in {vendor}/{name}: {key}")
                values[key] = tuple(items) if defaults[key] == ('',) else tuple(map(float, items))
            resolved[name] = values
            row = tuple(len(values[key]) for key in defaults)
            vendor_rows[name][vendor] = row
            catalog[name].add(row)
            # Orca's catalog uses exact current names. A renamed alias alone
            # does not establish a device width.
            if profile.get('renamed_from') and not has_library:
                raise ValueError(f"inspect native rename in {vendor}/{name}")
            identities[name] = profile.get('filament_id') or identities.get(profile.get('inherits'))
            printer_lists[name] = profile.get('compatible_printers', printers)
            if profile.get('instantiation') != 'true' or not identities[name]:
                continue
            filament_id = identities[name]
            id_rows['', filament_id].add(row)
            # Library materials can be available to any vendor. Use the global
            # ID consensus in Orca; a vendor-local printer list is incomplete.
            if has_library:
                continue
            if not printer_lists[name]:
                raise ValueError(f"inspect unlisted or conditional printer compatibility: {vendor}/{name}")
            for printer in printer_lists[name]:
                if printer in machines:
                    direct[printer, filament_id].add(row)
                    by_model[machines[printer], filament_id].add(row)
        if path == library:
            shared = (resolved, identities, printer_lists)
        # Later releases broaden compatibility to sibling nozzle diameters of
        # the same system machine model when multi-diameter mode is enabled.
        # Requiring agreement even across that superset works in either mode.
        for (printer, filament_id), rows in direct.items():
            if sibling_nozzles:
                rows = by_model[machines[printer], filament_id]
            id_rows[printer, filament_id].update(rows)
    # This is the named native preset constructed by PresetBundle. An arbitrary
    # or missing user preset does not resolve to the schema defaults.
    catalog['Default Filament'].add(tuple(map(len, defaults.values())))
    result = {}
    for name, rows in catalog.items():
        result[name] = consensus(rows)
        if len(rows) > 1:
            # Internal parent names may be reused by unrelated vendor bundles.
            # A catalog path disambiguates them, a bare name proves only widths
            # on which all matching definitions agree.
            for vendor, row in vendor_rows[name].items():
                result[f"{vendor}/filament/{name}.json"] = row
    return result, {key: consensus(rows) for key, rows in id_rows.items()}


def target_domains(target):
    schema = target['package_dialect'].get('filament_snapshot', {})
    result = dict.fromkeys(target['process_settings_contract']['fields'], 'fixed')
    if target['target_contract']['slicer_id'] == 'PrusaSlicer':
        prusa = json.loads((ROOT/'compatibility/current-src/native-project-sources/prusa-3/schema.json').read_text())
        for group in ('printer', 'print', 'tool_print', 'filament'):
            for item in prusa[group]['items']:
                result[item['name']] = 'material' if group == 'filament' else 'fixed'
        return result
    # These packaged domains also cover material fields beyond array-rule overrides.
    for parameter_set in target['target_parameter_sets']:
        for key, rule in parameter_set['target_parameters'].items():
            if rule['cardinality'] == 'per_slot':
                result[key] = 'material'
    for rule in schema.get('array_rules', []):
        for key in rule['keys']:
            if key in SPECIAL:
                result[key] = 'fixed'
            elif key in {'filament_dev_ams_drying_temperature', 'filament_dev_ams_drying_time'}:
                result[key] = 'device'
            elif rule['material_source_override'] or key in PROJECT_MATERIAL:
                result[key] = 'material'
    for key in ('filament_settings_id', 'filament_ids'):
        result[key] = 'material'
    return result


def array(lines, element_type, name, entries, per_line=1):
    lines.append(f"constexpr {element_type} {name}[] = {{")
    row = []
    for entry in entries:
        row.append(entry + ',')
        if len(row) == per_line:
            lines.append('    ' + ' '.join(row))
            row.clear()
    if row:
        lines.append('    ' + ' '.join(row))
    lines.append("};\n")


def initializer(*values):
    return "{" + ", ".join(map(str, values)) + "}"


def catalog_string(value):
    # JSON identifiers are UTF-8 even on a compiler using a local execution charset.
    return ("" if value.isascii() else "u8") + json.dumps(value)


def render_lookup(lines, name, releases, width_classes, release_classes):
    """Each release maps exact pairs of strings to a row of eight widths.

    Intern the repeated strings, width rows and identical suffix tables. Every
    accepted pair remains an explicit catalog entry.
    """
    empty = (0,) * 8
    by_stem = defaultdict(dict)
    for stem, suffix in sorted(set().union(*releases)):
        classes = []
        for release in releases:
            widths = release.get((stem, suffix), empty)
            classes.append(width_classes.setdefault(widths, len(width_classes)))
        by_stem[stem][suffix] = release_classes.setdefault(tuple(classes), len(release_classes))
    suffixes = sorted({suffix for rows in by_stem.values() for suffix in rows})
    suffix_indexes = {suffix: index for index, suffix in enumerate(suffixes)}
    groups = {}
    entries = []
    stems = []
    for stem, rows in sorted(by_stem.items()):
        values = tuple(sorted((suffix_indexes[suffix], widths) for suffix, widths in rows.items()))
        if values not in groups:
            groups[values] = (len(entries), len(values))
            entries.extend(values)
        stems.append(initializer(catalog_string(stem), *groups[values]))
    array(lines, "std::string_view", name + "_suffixes", map(catalog_string, suffixes))
    array(lines, "ProfileSlot", name + "_entries",
          (initializer(suffix, widths) for suffix, widths in entries), per_line=8)
    array(lines, "ProfileStem", name + "_stems", stems)


def render(releases, catalogs, id_catalogs, device, saved_formats, legacy_printer_keys, encodings):
    lines = ["// Generated by scripts/sync_native_slot_schema.py from these upstream releases."]
    lines.extend(f"// BambuStudio {version}  {commit}" for version, commit in BAMBU)
    lines.extend(f"// OrcaSlicer {version}  {commit}" for version, commit in ORCA)
    lines.append("// Other field domains come from the packaged exact-version target contracts.\n")
    array(lines, "Release", "releases",
          (initializer(json.dumps(slicer), json.dumps(version), json.dumps(saved_formats.get((slicer, version), "")))
           for slicer, version, _ in releases))
    masks = {}
    fields = []
    for key in sorted(set().union(*(domains for _, _, domains in releases))):
        signature = tuple(
            sum(1 << i for i, (_, _, domains) in enumerate(releases) if domains.get(key) == domain)
            for domain in ("material", "variant", "device", "fixed")
        )
        index = masks.setdefault(signature, len(masks))
        fields.append(initializer(json.dumps(key), index))
    array(lines, "FieldMasks", "field_masks", (initializer(*row) for row in masks))
    array(lines, "Field", "fields", fields)
    for kind in ("comma", "strings"):
        array(lines, "std::string_view", f"{kind}_slot_vectors",
              map(json.dumps, sorted(k for k, v in encodings.items() if v == kind)), per_line=4)
    array(lines, "std::string_view", "orca_242_printer_keys", map(json.dumps, sorted(legacy_printer_keys)), per_line=4)
    array(lines, "std::string_view", "device_keys", map(json.dumps, device))
    width_classes = {(0,) * len(device): 0}
    release_classes = {}
    render_lookup(lines, "profile", catalogs, width_classes, release_classes)
    render_lookup(lines, "filament_id", id_catalogs, width_classes, release_classes)
    array(lines, f"std::array<std::uint8_t, {len(catalogs)}>", "release_widths",
          (initializer(*row) for row in release_classes))
    array(lines, "Widths", "width_classes", (initializer(*widths) for widths in width_classes))
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bambu", type=Path, required=True)
    parser.add_argument("--orca", type=Path, required=True)
    parser.add_argument("--output", type=Path, default=ROOT / "cpp/src/native_slot_schema_data.h")
    args = parser.parse_args()
    releases = []
    catalogs = []
    id_catalogs = []
    device_keys = []
    saved_formats = {}
    legacy_printer_keys = set()
    encodings = {}
    commits = [(release, "BambuStudio", args.bambu) for release in BAMBU]
    commits.extend((release, "OrcaSlicer", args.orca) for release in ORCA)
    for (version, commit), slicer, repo in commits:
        preset, config, bundle = (native_text(repo, commit, filename)
                                  for filename in ("Preset.cpp", "PrintConfig.cpp", "PresetBundle.cpp"))
        if slicer == "OrcaSlicer":
            saved_formats[slicer, version] = orca_saved_format(repo, commit, version)
            if version == "2.4.2":
                # Preset::printer_options combines the machine, limits and nozzle lists.
                legacy_printer_keys = set(keys(preset, "s_Preset_printer_options") +
                                          keys(preset, "s_Preset_machine_limits_options") +
                                          keys(config, "m_extruder_option_keys"))
        domains, device = source_domains(preset, config, bundle)
        if slicer == "OrcaSlicer" or version == "02.08.01.55":
            for key, encoding in slot_vector_encodings(config, domains).items():
                if encodings.setdefault(key, encoding) != encoding:
                    raise ValueError(f"conflicting native vector delimiters for {key} in {slicer} {version}")
        releases.append((slicer, version, domains))
        rows, id_rows = {}, {}
        # An Orca template can use options defined only in that release's filament presets.
        if slicer == "OrcaSlicer" or device:
            files = profile_files(repo, commit)
            material_extensions(registered_profiles(files), domains)
        if device:
            assert len(device) == 8 and (not device_keys or device_keys == device)
            device_keys = device
            defaults = device_defaults(config, device)
            assert '"Default Filament"' in bundle
            profile_rows, id_rows = profile_widths(files, defaults, 'get_extra_compatible_printers_by_full_stat' in bundle)
            for name, widths in profile_rows.items():
                stem, _, suffix = name.partition(" @")
                rows[stem, suffix] = widths
        catalogs.append(rows)
        id_catalogs.append(id_rows)
    for path in sorted((ROOT / "compatibility/current-src/translations/targets").glob("*.json")):
        target = json.loads(path.read_text())
        contract = target["target_contract"]
        slicer = contract["slicer_id"]
        version = contract["application_version"]
        saved_format = contract.get("saved_project_format_version")
        if saved_format and saved_format != version:
            if saved_formats.get((slicer, version), saved_format) != saved_format:
                raise ValueError(f"target and upstream saved formats differ for {slicer} {version}")
            saved_formats[slicer, version] = saved_format
        domains = next((d for name, release, d in releases if (name, release) == (slicer, version)), None)
        if domains is None:
            domains = target_domains(target)
            releases.append((slicer, version, domains))
        material_extensions(packaged_profiles(slicer), domains)
    args.output.write_text(render(releases, catalogs, id_catalogs, device_keys, saved_formats, legacy_printer_keys, encodings),
                           encoding="utf-8")


if __name__ == "__main__":
    main()
