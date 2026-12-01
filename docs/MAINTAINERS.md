# Maintaining native slicer sources

## Composition owners

`cpp/src/project_settings.cpp` validates selection and coordinates native
materials, slot projection and final summaries. Its private merge implementation
in `project_settings_merge.cpp` prepares all sources once and owns merged slot
arrays, transitions, differences and mappings. Both preserved-source and bound
hardware paths call that same implementation. `project_settings_overrides.cpp`
owns explicit scalar, colour and wipe-tower overrides. Shared project field
contracts remain private in `project_settings_internal.h`; none of these files
introduces an installed public API or a generator dependency.

Material field roles and native preset widths belong to the private, per-call
`MaterialContext`. Target rules are parsed once; declared roles take precedence
over the single legacy fallback for imported fields absent from the contract.
Resolved profile widths include recorded native schema defaults. This runtime
knowledge is passed directly to composition, source projection and merge; it is
never inserted into target JSON or exported project metadata.

Regenerate the imported-project slot table with
`python3 scripts/sync_native_slot_schema.py --bambu BambuStudio --orca OrcaSlicer`.
The two Git repositories must contain the commits pinned in the script.
For OrcaSlicer the generator reads the application and saved-format versions
from `version.inc`, option groups from the native source, and device widths from
the registered filament profiles. Orca 2.5.1 loads the Orca Filament Library
before vendor profiles. Exact preset names resolve device widths across that
inheritance chain, while filament IDs require agreement across matching profiles.

All material array readers use `MaterialLayout` slot ranges. Complete native
identities and matching total lengths select native groups; otherwise a valid
equal-width or explicitly allowed singleton shape is used. A mismatched native
shape does not replace a user's valid edited uniform values. Unknown uneven
shapes fail with the affected field instead of leaving unmapped values behind.
Different logical materials may have different group widths; multiple sources
for the same logical material must still supply identical values. Hardware
first-variant policies remain explicit and separate from field classification.

材料字段职责和运行时分组边界集中在内部上下文中，公共接口保持不变。原生分组、
用户编辑后的等宽数组和明确允许的单值默认统一转换为槽位范围；无法确定范围时
返回字段明确的错误，不猜测、不静默保留错位数组。合并允许不同材料组宽不同，
同一逻辑材料的来源冲突仍会报错。

PrusaSlicer 3's independent typed project format is implemented in the private
`prusa_project.cpp` adapter. The public discovery/composition/import/description
entry points dispatch by `project_format`. Its native JSON is serialized only
by FatCat; the consumer still supplies meshes and the writer still writes once.
There are no machine-specific code paths.

## Refresh PrusaSlicer 3 separately

The user-requested preview target is exactly `3.0.0-alpha13`. Update the target
manifest and its reviewed license-source identity together before collection.
The collector derives release provenance from that identity. The YAML presets
are resolved by the application, with an isolated data directory and no mesh
generation. Run with the exact native executable:

```bash
python3 scripts/sync_prusa_sources.py \
  --binary '/Applications/PrusaSlicer-3.0.0-alpha13.app/Contents/MacOS/PrusaSlicer'
```

The native query enumerates 32 default-nozzle FFF selections. `--save` exports
their real 0.20 mm / Prusament PLA values; `--export-config-schema` supplies the
override definitions. Configurations use a shared base and RFC 6902 patches
against earlier records. Sources are sorted, and random CLI hardware instance
UUIDs are normalized deterministically. Preset UUIDs, material assignments,
tool/feeder counts, arrays and nulls remain unchanged.

This refresh writes the catalogue, schema, target process/material definitions
and `source-index.json` format routing. Review their hashes and identities
together. Reviewed aliases remain separately maintained in the target. An
`--output` directory outside the packaged source writes investigation data only,
without altering target contracts or routing. The seven-target profile updater
below preserves Prusa's separately collected data and routing.

Prusa 3 的预设由应用解析，维护时直接导出配置，不逐机型生成 3MF。升级必须一并审核
原生格式、schema、契约及真实 GUI；不能只改版本号或把 alpha12 验收沿用到下一版本。

The native source updater is `scripts/sync_native_project_sources.py`. It reads
the profile files installed by each supported macOS slicer release and checks
the exact `CFBundleShortVersionString` in its app bundle before it writes any
profile snapshot. Use `--dry-run` with the same application roots to validate and preview the
update without changing repository files. A normal successful run replaces the
generated source index and profile files; use a clean working tree and preserve
local changes before applying it. These refresh tools require macOS app bundles;
consuming the installed SDK works on Linux, macOS and Windows.

## Refresh the pinned application snapshots

The version, target filename and template-import order are maintained once in
[`supported-targets.json`](../compatibility/current-src/translations/supported-targets.json).
CMake generates the internal C++ registry from that manifest; the Python
extension and source updater use the same entries. When changing a supported
release, update its manifest entry and matching target contract together, then
refresh and review the native source data. The updater rejects a contract that
disagrees with the manifest. Native profile JSON remains unchanged upstream
source data, rather than being flattened into this registry.

Install these exact application releases under `/Applications` (or provide
their actual bundle paths) before running the updater:

| `slicer_id` | Required version |
| --- | --- |
| `BambuStudio` | `02.09.01.70` |
| `OrcaSlicer` | `2.4.2` |
| `QIDIStudio` | `02.07.02.73` |
| `ElegooSlicer` | `1.5.3.5` |
| `AnycubicSlicerNext` | `2.0.0.6` |
| `FlashStudio` | `1.7.19` |
| `SnapmakerOrca` | `2.4.1` |

Pass one app bundle for every `slicer_id` in the stable-target table above. The path must be the `.app` bundle
root, which contains `Contents/Info.plist` and
`Contents/Resources/profiles/`:

For a partial refresh, repeat `--slicer SLICER_ID` for the selected targets and
provide only their application roots. Unselected source records, profile files,
references and separate format catalogues are retained. Do not relabel a target
when its newer application package has not actually been acquired.

```bash
python3 scripts/sync_native_project_sources.py \
  --application-root 'BambuStudio=/Applications/BambuStudio.app' \
  --application-root 'OrcaSlicer=/Applications/OrcaSlicer.app' \
  --application-root 'QIDIStudio=/Applications/QIDIStudio.app' \
  --application-root 'ElegooSlicer=/Applications/ElegooSlicer.app' \
  --application-root 'AnycubicSlicerNext=/Applications/AnycubicSlicerNext.app' \
  --application-root 'FlashStudio=/Applications/Flash Studio.app' \
  --application-root 'SnapmakerOrca=/Applications/Snapmaker Orca.app' \
  --profiles-root "SnapmakerOrca=$HOME/Library/Application Support/Snapmaker_Orca/system"
```

Snapmaker Orca 2.4.1 offers its U1 preset pack independently of application updates.
Install Snapmaker pack `02.03.04.05` in that application, then point `--profiles-root`
to the directory containing `Snapmaker.json` and the adjacent `Snapmaker/` folder.
This vendor revision restores the temperature wait at tool changes and corrects
minimum purge volumes. The updater checks both the application and the preset pack
version before copying any files. Other application snapshots use their bundled profiles.
When the OTA and app copies differ only in line endings, the importer keeps the
original app file. For changed or new presets it copies the OTA file byte for byte.

The updater verifies each exact application version, copies machine/process/
material profile files and their exact inheritance/include closure, and writes
`compatibility/current-src/native-project-sources/source-index.json`. A missing
exact profile is recorded as unavailable. Do not create a substitute default
or rename a different preset to satisfy an identity. Material options are always
discovered from instantiated profiles in the same native catalogue whose
inherited `compatible_printers` names the exact machine. A machine's ordered
defaults are selection preferences, not its entire material catalogue. If a
default contradicts that compatibility list, the updater preserves the declaration
and records its incompatibility. Shared profile files and their inheritance/include
closure are copied once, unchanged.

材料目录始终按原生继承后的兼容关系采集，默认材料只决定优先选择。共享预设及其
继承源只保留一份，不逐机型复制完整配置，也不为个别机型增加材料特判。

The generated index keeps native source identities, ordered material defaults,
preset options and exact inheritance links. Display names and supported plate
policy remain in `native-source-map.json` and the generated canonical/target
bindings; do not duplicate them in source rows. A single material default uses
the ordered `default_filament_profile_names` array too. Runtime profile reads
are reused only within one composition/catalog call, so later calls reload
updated files and inheritance cycle/depth checks remain active.

OrcaSlicer 2.4.2 U1 0.4 mm has no native process. Its recorded complete Orca
2.2.4 project supplies the process. For Textured PEI, the native 2.4.2
`Snapmaker PLA @U1` profile has a zero plate temperature and cannot be selected;
the recorded 2.2.4 `Snapmaker PLA Basic @U1` supplies its real 65/220 °C settings.
The same plate resolution is used for explicit and omitted plate selections,
and retained materials are checked too. The result identifies each actual
`process_source` and `material_source`; historical settings must never be
relabeled as 2.4.2 native presets. Catalogue availability does not guarantee
that every material type or plate is supported. OrcaSlicer U1 0.6 mm has no PLA
candidate; SnapmakerOrca 2.4.0 has genuine Generic PLA sources for 0.2/0.6/0.8 mm.

The updater preserves the retained file and its source descriptor across
refreshes. Check its recorded hardware, process provenance, content hash, and
license before copying it. Remove the compatibility descriptor only when an
exact native process and compatible materials become available and the
replacement has been reviewed.

Review the generated source index, profile files, and
`unavailable-sources.json` before continuing. In particular, confirm the source
row still has the expected application version, machine profile, default print
profile, material choices, plate support, and accurate availability flags.

## Reconcile canonical and target bindings

`compatibility/current-src/native-source-map.json` defines the selected
machine/nozzle identities and source preset names. Update it only when the
upstream application actually changes its identities or supported plate set;
do not derive a new machine from a similar printer profile. After reviewing the
source index, run:

```bash
python3 scripts/sync_native_machine_bindings.py --dry-run
python3 scripts/sync_native_machine_bindings.py
```

This deterministically updates `translations/canonical.json`, the seven target
JSON files, and `native-project-sources/unavailable-sources.json`. Review those
diffs together. Hardware volume, nozzle arrays, target default process, plate
bindings, and unavailable source reasons must all agree with the pinned native
profiles. Preserve explicit unavailable combinations instead of inventing a
fallback.

## Refresh explicit process contracts

`scripts/sync_process_contract.py` extracts only the SDK's declared process
subset from reviewed `PrintConfig.cpp` common/FFF definitions. It excludes SLA,
uses each field's enum list (including explicit reused lists), and keeps native
scalar/array serialization. It does not infer feature equivalents. Inspect
preprocessor conditions manually: this limited importer is not a C++ compiler.

```bash
python3 scripts/sync_process_contract.py --slicer OrcaSlicer \
  --print-config /path/to/exact-release/PrintConfig.cpp \
  --definition-version 2.4.2 \
  --source-url https://github.com/OrcaSlicer/OrcaSlicer/blob/v2.4.2/src/libslic3r/PrintConfig.cpp \
  --dry-run
```

Remove `--dry-run` after reviewing the definitions. When the exact public source
is unavailable, supply the recorded baseline version, an exact native
`--export-settings` output via `--native-defaults`, and its `--application-root`.
The app bundle version must match the target. Both definition and export hashes
are recorded; `exact_application_definitions` remains false for an older source.
The export confirms field presence, defaults and serialization, not all possible
enum values. Review those in the native GUI and retain this limitation in docs.
Do not relabel older definitions as current ones. Native `renamed_from` records
resolve preset renames; ambiguous/missing identities remain unavailable.

The same updater writes `translations/native-fields/<target filename>` alongside
the process contract. Supply exact native defaults for each target when updating
the inventory. The source, export and profile hashes identify observed evidence;
no source code or application binaries are shipped. Fields are kept to one line
each to avoid expanding large generated JSON diffs.

Review `registration_scan`: `calls` counts all `this->add` occurrences in the
common/FFF scope, `parsed_calls` counts recognized registrations, `resolved_calls`
counts registrations with known keys, and `unresolved` preserves expressions the
importer cannot name. Axis-loop names come from the native axis declaration.
Conditional definitions remain conditional; missing exports are not absence
proof. Profile-only keys can be stale, renamed or unrecognized by the current
engine and remain unverified. Preset transport fields alone are excluded.

Process enum `values` are field-specific choices; `native_parse_values` come
from the referenced native enum type's token map. A token accepted by the enum
type can still be unsuitable for an individual field. Do not broaden supported
choices from that map automatically, infer equivalence from names, or treat
an older definition map as exact evidence about a newer application.

Query the installed result with `fatcat fields` or `list_native_fields` and
review its coverage counts together with [PROCESS_SETTINGS.md](PROCESS_SETTINGS.md).
The query checks that target identity and source provenance match the process
contract. Keep their refresh atomic in a PR; the inventory is evidence about
explicit process overrides, not a general-purpose native config validator.

同一导入器生成字段清单与工艺契约，查询会核对版本和来源。每次升级需一起审核未解析调用、
旧预设字段和当前导出；较旧源码、同名字段、默认值缺席都不能证明目标不兼容。
原生枚举解析词表与某个字段实际开放的可选项也必须区分。

## Verify and record the update

Run the commands from the repository root:

```bash
python3 -m py_compile scripts/sync_native_project_sources.py \
  scripts/sync_native_machine_bindings.py
cmake -S cpp -B /tmp/fatcat-cpp-check \
  -DFATCAT_BUILD_PYTHON=OFF -DFATCAT_BUILD_TESTS=ON
cmake --build /tmp/fatcat-cpp-check --parallel
ctest --test-dir /tmp/fatcat-cpp-check --output-on-failure
python3 -m pip install --target /tmp/fatcat-python-check .
PYTHONPATH=/tmp/fatcat-python-check python3 -m unittest discover \
  -s cpp/tests -p 'test_*.py' -v
```

The regular C++ suite registers only the locale-independent checks and the C
locale case. The comma-decimal case is opt-in because `de_DE.UTF-8` must exist
on the test host. On Ubuntu, enable it only after generating that locale:

```bash
sudo apt-get update
sudo apt-get install -y locales
sudo locale-gen de_DE.UTF-8
cmake -S cpp -B /tmp/fatcat-cpp-locale-check \
  -DFATCAT_BUILD_PYTHON=OFF -DFATCAT_BUILD_TESTS=ON \
  -DFATCAT_TEST_NON_C_LOCALE=ON
cmake --build /tmp/fatcat-cpp-locale-check --parallel
ctest --test-dir /tmp/fatcat-cpp-locale-check --output-on-failure \
  --no-tests=error -R '^fatcat_locale_test_non_c$'
```

The Python test suite exercises every packaged target using real machine,
process, plate, and material source paths. Record the installed slicer version,
the app bundle's source commit or vendor release, changed identities, and any
unavailable exact profiles in the change description. Review third-party
license source revisions in `licenses/third-party/manifest.json` whenever an
upstream profile source changes.

## Public data root and sparse merged selections

C++ callers pass a public packaged data root to
`compose_builtin_project_settings`, `compose_project_settings_from_data`, and
`compose_model_metadata_from_data`. Fat Cat selects the exact target and
canonical data internally. Existing explicit JSON entry points remain available.
The out-of-tree example builds both a native project and the U1 compatibility
case without reading a target filename or a prebuilt project.

For a merged selection, `source_materials` can describe the ordered complete
palette while `merge_sources[].slots` describes only real source rows. Missing
rows are synthesized using the same native-source path and exact machine/nozzle
UIDs. Actual source temperatures, flow, process, unknown fields, and transition
values remain authoritative. Transition pairs absent from every source require
recorded native defaults; unavailable defaults are errors. The material carrier
retains the source's hardware values and missing-field state, so an omitted
source plate or bed geometry is not replaced by a material-default field.
It starts with the source process and copies only material fields described by
the same slot projection used by the merger. It never supplies a second native
process. Composite `inherits_group` entries retain the process/printer endpoints
and follow the material slot mapping, including newly completed native slots.

Bambu-family merges reject conflicting project/process fields that have no
object-scoped representation in the package contract. Generated project labels,
tower placement and projected material arrays are handled by their respective
composers. Differing process values are never silently selected from the first
input; callers must use matching settings or export separate projects. Prusa's
native object-override policy remains separate.
The explicit JSON
composer accepts `merge_default_project` for these absent transition pairs and
checks its hardware identity. Neither entry infers a substitute machine.

`assemble_project_template` and `assemble_machine_registry_template` retain
their published C++/Python signatures for explicit historical callers. Their
minimal/registry factories are compatibility behavior and are not used by the
current native-source export path. Template assembly no longer selects policy
from a printer brand or display name. Lumina's unused wrappers were removed;
current consumers call the project/settings and metadata composers directly.
