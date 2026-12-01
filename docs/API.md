# Calling Fat Cat metadata

Fat Cat owns native preset selection, project settings and slicer metadata.
Your generator supplies geometry, its real material palette and its process
choices. Neroued owns writing the 3MF. Neither library changes generated geometry.

## Recommended Python entry points

Discover choices before composing; queries return dictionaries and use the same
native source index and compatibility rules as composition:

```python
import fatcat_metadata as fatcat

targets = fatcat.list_targets()["targets"]
machines = fatcat.list_machines("BambuStudio", "02.09.02.62")["sources"]
choices = fatcat.list_project_options({
    "slicer_id": "BambuStudio", "application_version": "02.09.02.62",
    "machine_uid": "bambu-lab:a1-mini", "nozzle_uid": "nozzle:0.4mm",
    "build_plate_uid": "plate:textured-pei",
})
materials = [item for item in choices["filament_profiles"] if item["available"]]
```

`list_targets` returns exact installed software/version identities.
For an export with an already selected machine, use `native_project_source`
instead of loading the full machine catalog:

```python
source = fatcat.native_project_source({
    "slicer_id": "BambuStudio", "application_version": "02.09.02.62",
    "machine_uid": "bambu-lab:p2s", "nozzle_uid": "nozzle:0.4mm",
})
```

The request requires exactly one of `machine_uid` or
`source_machine_profile_name`, together with slicer, version, and nozzle.
The returned record has the same identity, availability, default process, and
effective hardware fields as a catalog row. Only the selected machine's
inheritance/include chain is opened. Missing selected dependencies still fail;
broken files belonging to other machines do not block the query. Unknown or
ambiguous identities fail without falling back to another printer.
Prusa records additionally expose their `filament_slot_policy`.

`list_machines` accepts an exact version or the unique installed version by
omission. `list_project_options` requires software/version/machine/nozzle; a
plate is optional. It returns `build_plates`, `print_profiles`,
`filament_profiles`, ordered default names, source availability and optional
`compatibility_source`. Choices contain no raw native profile paths. Material
names are suitable for `native_filament_profile_names`; their types describe the
actual inherited preset. Unavailable choices carry `unavailable_reason`.
Availability is a candidate-level source/selection check, not GUI or printer
validation. Final composition retains its full validation. See
[first use](FIRST_USE.md) for the installed command and complete example.

Use dictionaries with the two composers. They call the same C++ implementation
as the published JSON-string API. The wheel installs
`fatcat_metadata-stubs/__init__.pyi` for editor signatures and type checking.
This is a complete stub-only package; it needs no `py.typed` marker and does
not change the runtime extension's import name or location. See the
[mypy packaging guide](https://mypy.readthedocs.io/en/stable/installed_packages.html#creating-pep-561-compatible-packages).
The signatures describe nested palette entries, merged-source slot mappings,
model parts, plate fields and the returned metadata parts/relationships.
The private `TypedDict` names describe dictionary shapes for editors; they are
not runtime classes to instantiate or import. Ordinary dictionaries, including
advanced JSON fields, remain supported.

```python
import fatcat_metadata

selection = {
    "project_source": "fatcat_native",
    "slicer_id": "BambuStudio",
    "application_version": "02.09.02.62",
    "machine_uid": "bambu-lab:a1-mini",
    "nozzle_uid": "nozzle:0.4mm",
    "build_plate_uid": "plate:textured-pei",
    "source_materials": [
        {"name": "PLA", "material_type": "PLA", "colour": "#123456"}
    ],
}
composed = fatcat_metadata.compose_project_settings(selection)
project = composed["project_settings"]
```

`slicer_id` and `application_version` select an exact supported target. Native
composition requires the machine/nozzle identity and the real ordered palette.
An omitted plate uses the native source default. If the machine has a single
supported plate and the source omits its plate setting, that fixed plate takes
precedence over the slicer's general fallback. For Flash Studio's Guider 3 Ultra
this selects High Temp Plate (`plate:smooth-pei`). Explicit process/material
preset names can be selected with `native_print_profile_name` and
`native_filament_profile_names`. Unknown or incompatible selections raise
`ValueError`; they do not select a similar printer or invent material settings.

For built-in process and filament presets, a non-empty native
`compatible_printers` list must contain the exact system printer preset name
(including its nozzle variant). If that list is absent or empty,
`compatible_printers_condition` is evaluated against the resolved machine
settings using the packaged native field types. The list takes precedence,
matching the native slicer. An inherited machine parent is not an alternative
system-printer identity. Unknown condition syntax or missing variables makes
that candidate unavailable, with a reason; it never grants compatibility.
Conditions requiring unresolved relative percentages or enum-array numeric
codes are also unavailable rather than interpreted as plain strings.

An inherited default process is a preference, not proof of compatibility. When
it is incompatible, FatCat selects from compatible instantiated native presets,
preferring its alias and layer height, then lexical preset order. Explicitly
requested incompatible presets are rejected. Options, preflight and export use
the same compatibility policy. The source index retains the original native
default names for provenance; public choices report the effective default.
Caller process overrides are applied after selecting the native base, so
multi-tool heating, standby and tower settings survive product-specific layer
height or infill changes. PrusaSlicer 3 uses its native queried configurations
instead of the Bambu/Orca JSON inheritance path.

### Material selection before composition

In 0.1.1, `resolve_project_materials(selection)` returns `ready`, the ordered
`materials`, shared-compatible `build_plates` and actionable `issues`. It uses
the same resolver as composition; it neither writes a 3MF nor changes process
values. A profile's `available` means it matches the machine and material type;
`supported_build_plate_uids` describes its plate compatibility. Each returned
plate's `compatible` covers the entire requested palette.

```python
plan = fatcat_metadata.resolve_project_materials(selection)
if not plan["ready"]:
    # Present the candidates to the caller; do not silently pick another brand.
    print(plan["issues"], plan["materials"], plan["build_plates"])
    selection["source_materials"][0]["native_filament_profile_name"] = chosen_name
    selection["build_plate_uid"] = chosen_plate_uid
    plan = fatcat_metadata.resolve_project_materials(selection)
if plan["ready"]:
    composed = fatcat_metadata.compose_project_settings(selection)
```

`native_filament_profile_name` selects an exact preset for one source material.
The existing whole-palette `native_filament_profile_names` and material UID
interfaces remain supported; do not combine the selection forms. Missing source
types use the explicitly selected preset's type before the machine default.
Explicitly provided or inferred types remain validated. Composition of an
unresolved request raises `ProjectValidationError`, a `ValueError` subclass;
its `detail` contains the same selection plan. The issue codes distinguish
ambiguity, plate incompatibility, unavailable material and invalid selection.
Other invalid inputs still raise `ValueError`.

Preflight also composes the selected presets' material settings. Incompatible
shared settings or missing exact native defaults produce
`native_material_settings_incompatible` with `material_index: null`, because the
issue concerns the combination rather than one material. A ready plan retains
all native values; it does not invent defaults to make a combination fit.

预检也会实际组合所选预设的材料参数。整组材料的共享设置冲突或缺少精确原生默认值时，
返回 `native_material_settings_incompatible`，`material_index` 为 `null`，表示整组问题。
库保留原生参数，不会为使组合通过而虚构默认值。

Prusa's bundled sources are fixed native configurations. Preflight first checks
their actual tool/feeder capacity, preset identity and material settings. A
request that needs a different native material configuration raises `ValueError`
with an instruction to export that configuration from PrusaSlicer; it cannot
offer a preset absent from the selected source. Use the exported configuration
through the source-project composition API for those materials.

Prusa 内置来源是固定的原生配置，预检先检查真实工具/供料槽容量、预设身份与材料参数。
需要不同材料配置的请求会抛出 `ValueError`，提示从 PrusaSlicer 导出所需配置；
预检不会虚构该来源没有的预设。此类材料应通过来源工程组装接口传入导出的配置。

The C++ SDK exposes `resolve_project_materials(request_json, data_root)` and the
same diagnostic JSON through `ProjectSettingsError::diagnostic_json()`. The
installed CLI exposes `fatcat resolve-materials --request REQUEST.json`.

0.1.1 的材料预检与最终组装共用规则。界面可根据 `issues` 显示原生预设候选与整组
材料共同兼容的板型；用户明确选择后再次预检，再用原来的工艺参数组装。库不会静默
换品牌、换材料或换板型。旧版整组预设名和 UID 接口保持兼容。

The result has one authoritative `project_settings` dictionary. Its
`effective_settings` and `metadata_defaults` describe that final result.
`process_source` and `material_source`, when present, identify actual native or
recorded compatibility sources. See [COMPATIBILITY.md](COMPATIBILITY.md).

PrusaSlicer 3 uses this same entry point and metadata description, with native
typed JSON as `project_settings`. Its flattened `effective_settings` is a
geometry/layout summary; it is not a project to serialize. Per-slot
`source_materials[i].native_settings` applies reviewed native filament values.
Native preset names and IDs are retained; a generator's material `name` labels
its writer-owned base material rather than renaming a Prusa preset.
See [PRUSA.md](PRUSA.md) for the core geometry layout, native capacity policy,
source-preserving merge inputs, layer ranges and remaining limits.

Explicit process overrides share one target-specific contract across native and
user-project composition. Query `list_project_options(request)` or `fatcat choices`
for `process_settings_contract`; see [PROCESS_SETTINGS.md](PROCESS_SETTINGS.md)
for aliases, accepted values, scalar/array serialization and error behavior.
Unknown nested process keys now raise errors. Existing unknown source-project
fields remain preserved.
`list_native_fields(slicer_id, application_version="")` queries versioned native
evidence, process coverage and unknowns without requiring a machine. This returns
a dictionary; the CLI `fatcat fields` and C++ `native_field_inventory` return the
same JSON contract. See [PROCESS_SETTINGS.md](PROCESS_SETTINGS.md) for status
definitions and the distinction between native field evidence and SDK support.

For a user-provided project, call
`compose_project_settings(source_project, request)`. This request omits
`project_source`; it supplies the target and its source-preservation or material
selection policy. Existing unknown project fields are retained. `None` as the
source is equivalent to the one-argument native-source call.

For Bambu and Orca imports, the input project and the selected output target can
have different versions. Pass `source_slicer` and `source_version` in the request
when the producer is known (for example, `BambuStudio` and `02.08.02.61`). In a
merge, these fields can be supplied on each `merge_sources` entry. When omitted,
the SDK uses the project's version and the available native layout metadata.
`read_project_material_slots` (also available as `extract_source_material_slots`)
and `read_project_layout` accept the same source hints and validate the same slot
boundaries as the composer.

The OrcaSlicer 2.5.3 composition target accepts templates saved by OrcaSlicer
2.5.1. OrcaSlicer 2.5.1 and BambuStudio 02.08.01.55 both save project version
`02.08.01.55`. Archive readers use the Application metadata to identify the
producer. For settings alone, supply `source_slicer` to select the corresponding
schema. Without that hint, a changed slot order or count requires both schemas
to agree on each affected field's axis. An unindexed Orca version uses the
axes shared by its indexed releases, including when the owner vector is absent.
A selection that needs an ambiguous axis raises `ProjectValidationError`.
This also applies to a PETG substitution that writes temperature limits while
keeping the original slot order and count. When every existing value of an
unresolved field already meets the substitution, its original encoding is
preserved. The diagnostic names the field that needs a change.

A slot selection moves the material, its nozzle variants, its device settings
and the corresponding rows and columns of every flush matrix together.
OrcaSlicer 2.5.1 can store short owner and variant tables, a single first-slot route,
and four default load/unload pairs. The composer completes these before selecting
materials. A short label list keeps its prefix and gains the default variant for
missing slots. A single nozzle route keeps its first value and adds zero for each
remaining slot. The optional printer condition stays at the end of the machine
compatibility group.
Native slot vectors can also arrive as a JSON string. Orca uses commas for
numeric vectors and semicolons for string lists, with quotes and escapes for
embedded separators. The SDK decodes these before selecting slots. Physical
nozzle routes are checked at every source position, including one-slot projects.
Bambu 2.9.2 device width directories are rewritten for the output order.
If a material overrides a device field, its parent's width no longer identifies
that segment. With one unknown segment the SDK can use the remaining length.
For older templates with unresolvable material boundaries, an unchanged layout
retains the original field. A selection that needs those boundaries raises
`ProjectValidationError` with `detail["kind"] == "template_layout_error"`.
The diagnostic's `field`, `domain`, slot counts, source version and `reason` can be used to
explain the failure without exposing preset values.

Set `project_preset_name` to a non-empty string to give the exported process
preset its own project identity. This works through the same composer for
built-in sources, imported projects and merges. For Bambu-compatible projects,
it sets `print_settings_id` while retaining the original `default_print_profile`;
only the process entry in `inherits_group` is detached, leaving material and
printer inheritance intact. The project already contains resolved process values;
the slicer can then load a separate project preset instead of editing a system
preset with the same name. For Prusa 3, it changes the native print preset's
display name and retains its source ID and conditions. All process values,
material/hardware identities and unknown source settings are retained. Omit the
field to retain the source's existing preset name.

`project_preset_name` 为非空字符串时，FatCat 为导出的工艺预设赋予独立项目名称。
内置来源、导入工程和合并共用同一合成入口。Bambu 兼容工程修改 print_settings_id，
保留原生 default_print_profile，仅解除工艺继承，保留材料／机器继承和已展开的工艺值；
Prusa 3 修改显示名称，保留来源 ID 和适用条件。
工艺参数、材料／硬件身份及未知来源设置不变；省略该字段则保留原有预设名称。

Bambu projects also receive any missing native flush-volume vector, matrix and
nozzle multipliers. FatCat expands the recorded slicer defaults to the actual
material and physical-nozzle counts, avoiding dependence on the slicer's previous
project. Existing nozzle multipliers retain their prefix; missing nozzle entries
receive native defaults. Mixed old/new source merges prefer explicit transition
values and use defaults only when no source supplies a value. Complete source
matrices are retained; this does not calculate purging
volumes from colours or validate physical print results.

Bambu 工程缺少原生冲刷向量、矩阵或喷嘴倍率时，FatCat 按实际材料数和物理喷嘴数
展开已记录的切片软件默认值，避免受切片软件上一个工程的状态影响。已有喷嘴倍率保留，
仅补缺少的喷嘴项；新旧工程合并优先采用明确的冲刷值，仅在没有来源值时使用默认。
已有完整矩阵保留；
这里不按颜色预测冲刷量，也不代表实体打印已验证。

Pass the final project and real model facts to
`compose_model_metadata(project, model_request)`. The model request includes
the exact target, real object/assembly IDs, ordered parts/material indices,
plate and `component_inputs`. The result describes `root_model`, `parts`,
`content_types` and `relationships` for the writer. Binary resources such as
thumbnails remain caller-owned bytes.

For a single model, the caller supplies `assembly_id`, `instance_id`,
`identify_id`, `source_file` and `parts`. Each part describes its real writer
`part_id`, zero-based `material_index`, name, source IDs, matrix and offsets.
`plate` supplies `plater_id`, `plater_name` and `locked`; `component_inputs`
can be empty. For merged models, supply `objects` instead of the single-model
fields; each object's `model_index` follows the final one-based build order,
with source XML, part/slot mappings and actual placement.

For targets with XML model settings, a single model can also supply `transform`
(12 finite numbers in 3MF transform order) and `offset_mm` (three finite offsets
in millimetres). Supply both fields together. The SDK writes an `<assemble_item>`
under `<assemble>` with the plate instance's object and instance IDs, the transform
and the native `offset` attribute. Omitting both fields preserves the original XML.
PrusaSlicer uses its native project format and the writer's build placement.

对于使用 XML 模型设置的目标，单件模型可同时传入 `transform`（按 3MF 变换顺序排列的
12 个有限数值）和 `offset_mm`（3 个以毫米计的有限偏移量）。SDK 在 `<assemble>` 下写入
一个 `<assemble_item>`，沿用打印盘实例的对象 ID 和实例 ID，并写入变换矩阵及原生 `offset`
属性。两项均省略时，原 XML 保持不变。PrusaSlicer 使用其原生工程格式，摆放位置由写入方指定。

For Bambu Studio, set `plate.filament_maps` to assign a physical print head
to every final material slot, including unused slots. Head IDs start at 1 and
may repeat. On P3C, `extruder_max_nozzle_count` sets the upper bound of 7.
`extruder_nozzle_count` gives the installed count. Each inventory entry pairs
its zero-based `extruder_nozzle_slot` with its `extruder_nozzle_volume_type`.
Without a complete slot list, the SDK writes consecutive physical slots starting at 0.
It preserves complete per-slot diameter tables. To fill a missing or partial
`extruder_nozzle_diameter`, the available diameters and the printer's
`nozzle_diameter` must identify a single positive diameter. Conflicting values raise an error.
The SDK writes `Nozzle Manual`, logical extruder 1, the physical slots in
`filament_nozzle_map` and their volume types in the project and plate maps.
Selecting an uninstalled head raises `ProjectValidationError`. For the caught
exception `exc`, `exc.detail["kind"]` is `"hotend_not_installed"`.
For an X2D with red, yellow, blue, black and white slots in that order,
`[1, 1, 1, 2, 1]` assigns black to head 2. The SDK writes `Manual` and
`1 1 1 2 1` to the plate in `Metadata/model_settings.config`. On a merge,
the array follows the final output slot order and overrides the first source
plate's routing. Omit the array to retain the target's usual plate settings.

Bambu Studio 支持用 `plate.filament_maps` 为每个最终材料槽指定物理喷头，包括未使用的材料槽。
喷头编号从 1 开始，多个材料槽可以共用一把喷头。P3C 的 `extruder_max_nozzle_count` 指定编号上限 7，
`extruder_nozzle_count` 指定实装数量。每条库存记录用 `extruder_nozzle_slot` 标出从 0 开始的物理槽位，
用同一条记录的 `extruder_nozzle_volume_type` 指定容积类型。槽位表不完整时，SDK 从 0 起按记录顺序写全物理槽号。
完整的逐槽口径表按原顺序保留。`extruder_nozzle_diameter` 缺失或长度不符时，已有口径与打印机
`nozzle_diameter` 必须能确定唯一正口径才能补齐，数值冲突时报错。
SDK 写入 `Nozzle Manual`、逻辑挤出机 1、物理槽位表 `filament_nozzle_map` 及工程和打印盘的容积类型表。
选择未安装的喷头会抛出 `ProjectValidationError`。捕获异常 `exc` 后，
`exc.detail["kind"]` 的值为 `"hotend_not_installed"`。
以红、黄、蓝、黑、白五槽的 X2D 为例，
`[1, 1, 1, 2, 1]` 表示黑料用 2 号喷头，其余用 1 号。合并时传入该数组会覆盖
首个来源打印盘上的映射。省略该字段沿用原有打印盘设置。

With Bambu Studio 02.09.02.62, P3C CLI slicing follows `filament_nozzle_map`.
The desktop application omits the plate-level physical nozzle table when saving an
unsliced 3MF, including after manual grouping. On reopening the project, the
grouping dialog defaults to head 1. Reassign the AMS and fixed groups before
slicing in the desktop application. Bambu Studio sets the order within the fixed group.

Bambu Studio 02.09.02.62 的 CLI 对 P3C 按 `filament_nozzle_map` 实际切片。
桌面版保存未切片 3MF 时未写入打印盘级物理喷嘴表，手动分组后另存的原厂工程也如此。
重开工程时，分组弹窗默认将材料放回 1 号喷头。在桌面版切片前需重新分配 AMS 组和固定组，
固定组内的顺序由 Bambu Studio 排定。

The [minimal example](../cpp/examples/python_neroued_consumer/minimal.py)
shows the three integration steps without the complete CLI's options. The
[complete independent generator](../cpp/examples/python_neroued_consumer/)
shows both requests and registers the description with
`fatcat_metadata_neroued`, then writes the builder once.

## Existing JSON and advanced interfaces

The same compositor names still accept JSON strings and return JSON strings.
Their project result retains its existing `project_settings_json` field.
Choose one style for a call; mixed dictionary/string arguments are unsupported.
The dictionary project result uses `project_settings` instead, with no duplicate
serialized field. JSON-compatible values are required; non-finite numbers are
rejected by the dictionary serializer.

Read-only `metadata_target`, `native_project_source_catalog` and
`metadata_resource_specs` return packaged target/catalogue JSON. Source reading,
template import, slot extraction, layout reading and `patch_wipe_tower` are
advanced JSON/XML operations; their existing signatures are listed in the
installed stub and public headers.

`read_project_layout` reports tower volumes in mm³. Snapmaker Orca 2.4.2
templates may store one value shared by all spools and flow modes, one value
per spool, or one per declared flow mode. When spools are reordered, shared
values are repeated for each selected spool and other columns keep their groups.
On this target,
`purge_volume` includes the minimum purge of each spool's active flow mode.
`tower_tool_purge_volumes` gives the physical allowance for each destination
tool. The native tool-change planner also indexes the packed settings by tool
number, so its paths can exceed the active minimum. Consumers sizing a tower
can budget these per-tool volumes. Other targets return an empty list.

Snapmaker Orca 2.4.2 的耗材模板支持所有卷和流量档共享一个值、每卷一个值、每个流量档一个值。
重排耗材时，每个选中的槽位得到同一共享值，其他字段保留各自的分组。`purge_volume` 计入每卷耗材当前流量档的最小冲刷量。
其原生换头规划还会按工具号读取展开的数组，因此实际路径可能用掉更多材料。
`tower_tool_purge_volumes` 给出各目标工具的占地预算，其他目标返回空列表。

For Bambu projects that
enable `handle_hotend_as_extruder`, `purge_volume` also covers the largest
`filament_prime_volume_nc`. The separate `nozzle_change_volume` converts the
largest `filament_change_length_nc` to volume using the filament diameter,
and is zero when hotend tool changes are disabled.

`read_project_layout` 以 mm³ 返回冲刷塔布局所需的体积。拓竹工程开启
`handle_hotend_as_extruder` 后，`purge_volume` 也会考虑各材料中最大的换嘴冲刷量。
`nozzle_change_volume` 将最大换嘴进料长度按料丝直径换算为体积，关闭该模式时为 0。

For build provenance, read `__version__`, `__source_revision__` and
`__source_dirty__` from the installed extension. The revision records the build
checkout and the flag is `True` for local changes, `False` for clean Git sources,
or `None` when unavailable. Git-free source archives report revision `"unknown"`
unless their packaging workflow supplies build provenance as described in
[DISTRIBUTIONS.md](DISTRIBUTIONS.md).
These identify the library build; `metadata_target(slicer_id)` and the returned
`process_source`/`material_source` identify the selected configuration sources.

`assemble_project_template` and `assemble_machine_registry_template` remain
published historical interfaces. New native-source generators use the two
composers above. These compatibility factories are retained for existing callers.

Lumina placement warnings and merged-slot annotations are optional product
extensions. For example, `output_options.emit_lumina_merged_slots_json` is
opt-in and requires merged objects. Independent generators need no Lumina code.

## C++ consumption

The CLI and C++ consumers share `metadata_target_catalog(data_root)` and
`native_project_options(request_json, data_root)` in
`fatcat/native_project_source.h`. The existing machine catalogue and both
composers remain unchanged. CLI examples and stdout/exit-code contracts are
documented in [FIRST_USE.md](FIRST_USE.md).

Public headers preserve their existing JSON-string contracts. Use
`compose_builtin_project_settings`, `compose_project_settings_from_data` and
`compose_model_metadata_from_data` with one public data root; Fat Cat resolves
the native and target file layout internally.

For an installed SDK:

```cmake
find_package(FatCatMetadata 0.1.0 CONFIG REQUIRED)
target_link_libraries(my_generator PRIVATE FatCatMetadata::Core)
# FatCatMetadata_DATA_DIR is the installed public data root.
```

Build/install commands and a consumer that supports both installed and source
use are in [cpp/README.md](../cpp/README.md). Python wheels contain the extension,
adapter, stub and data; the standalone C++ SDK is a separate opt-in installation.

## Native tower wall styles

The tower dialect may declare `wall_type` with a native `key`, logical-to-native
`values` (`rib` and/or `rectangle`), and an optional `source_url`. The layout
reader exposes these supported logical styles as `tower_wall_types`.
`patch_wipe_tower` accepts optional `wall_type` only when the dialect declares
that style. Changing the style preserves tower enablement and purge volumes;
the existing process-difference index records the native field change.

塔方言可声明 wall_type，包含原生字段 key、rib／rectangle 到原生值的 values
映射及可选 source_url。布局读取器通过 tower_wall_types 返回支持的形状；
patch_wipe_tower 仅接受目标已声明的 wall_type。形状选择保留擦料塔启用与
冲刷量，原有工艺差异索引记录对应原生字段的变化。
