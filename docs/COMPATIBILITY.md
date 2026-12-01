# Recorded compatibility sources

Native profiles are retained unchanged with their actual version and provenance.
Catalogue availability does not imply every material type or build plate works.

Bambu Studio 02.09.02.62 includes Bambu Lab P3C profiles for 0.2, 0.4, 0.6
and 0.8 mm. Its SwapTek changer carries seven tools on one extruder. Standard
and High Flow are available at all four diameters. TPU285 is available at 0.4,
0.6 and 0.8 mm. Textured PEI is the default bed. Engineering and Cool Plate
SuperTack are also selectable when the material preset supports them.

OrcaSlicer 2.5.3 supplies native Snapmaker U1 process and material profiles for
all four diameters. Its 0.4 mm standard process selects `Snapmaker PLA Basic @U1`
on Textured PEI. The recorded Orca 2.2.4 project retains its original provenance.
Templates created with 2.4.2 and 2.5.1 use their source release's slot layout.
Orca 2.5.1 and 2.5.3 share saved format `02.08.01.55`. The root model's
OrcaSlicer metadata identifies the exact application when present.

The installed Elegoo pack is 01.05.03.08. Snapmaker Orca 2.4.2 bundles pack
02.03.09.00. For the full snapshot matrix and refresh procedure see
[MAINTAINERS.md](MAINTAINERS.md).

PrusaSlicer 3.0.0-alpha15 is a preview target with a separate typed project
format. Its sources come from native CLI preset resolution, not generated mesh
projects or renamed Orca profiles. The catalogue covers the application's 32
default-nozzle FFF selections, each with a native 0.20 mm process and Prusament
PLA. Arbitrary nozzles and materials require an explicit native configuration.
The SDK preserves native tool count, feeder slot capacity and typed values.
Native hardware/data availability is separate from GUI acceptance: only MK4S,
MK4S MMU3 and XL 5T representative outputs were opened and sliced in the earlier alpha12 acceptance.
Current-version checks are recorded separately in [the November refresh](SLICER_REFRESH_20261106.md).
See [PRUSA.md](PRUSA.md) for unsupported operations and exact import semantics.
