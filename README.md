# Contour

Contour is an engine-first fork of Bambu Studio. The goal is a portable,
headless slicing backend with a Rust API, independently tested before adding
desktop, mobile, or server frontends.

**Current scope: component characterization and experimental FFF isolation.**
The default lightweight build exercises Clipper2 and Bambu's standalone G-code
checker. An opt-in `contour-slice` target connects STL loading to the upstream
FFF pipeline and raw G-code export, without building the desktop application or
printer transport. A narrow C library and safe Rust wrapper expose that same
operation without upstream C++ types. It is not a printer-ready slicer.

The upstream baseline is recorded in [`engine/upstream.json`](engine/upstream.json).
Slicing algorithms and printer profiles remain unchanged. Initial upstream
source patches supply a missing standard header in the G-code checker and
normalize CRLF input so validation is consistent across operating systems.
The experimental build also separates network-backed desktop logging from the
slicing library; it supports local, unencrypted file logging only.

The future non-planar integration strategy, including attribution and an
upstream-trackable approach to PancakeSlicer, is documented in
[`docs/pancakeslicer-integration.md`](docs/pancakeslicer-integration.md).

## Building the characterization baseline

Requires CMake 3.21+, Ninja, and a C++17 compiler:

```sh
cmake -S engine -B build/contour -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/contour --parallel 2
ctest --test-dir build/contour --output-on-failure
```

For an isolated build with Docker or rootless Podman:

```sh
podman build -f engine/Containerfile -t contour-engine-dev .
podman run --rm -v "$PWD:/src:ro" contour-engine-dev sh -c \
  'cmake -S /src/engine -B /tmp/build -G Ninja -DCMAKE_BUILD_TYPE=Debug &&
   cmake --build /tmp/build --parallel 2 &&
   ctest --test-dir /tmp/build --output-on-failure'
```

The image also includes an ARM64 cross-compiler and QEMU. To execute the same
tests as ARM64 Linux binaries, add
`-DCMAKE_TOOLCHAIN_FILE=/src/engine/cmake/linux-aarch64.cmake` to the configure
command. This uses QEMU directly and needs no privileged container or host
`binfmt_misc` changes. It is not Android validation or a performance benchmark.

On GCC/Clang, `-DCONTOUR_ENABLE_SANITIZERS=ON` enables address and undefined
behaviour sanitizers. GCC builds can instead use
`-DCONTOUR_ENABLE_COVERAGE=ON` for gcov instrumentation. These options apply only
to enabled Contour targets. Checker coverage is not whole-engine coverage.

## Experimental model-to-G-code build

The initial dependency recipe targets Linux. It retains upstream geometry,
CAD-import and texture-processing dependencies rather than replacing algorithms
or pretending the complete library has already been slimmed down. Resin-only
processing and the network-backed desktop log sink are excluded. No desktop
application, rendering loop or proprietary printer-network plugin is built.
Mesh booleans use upstream's MCUT fallback, not its default OpenMeshCraft
backend; equivalence between those backends has not been established.

From the repository root:

```sh
podman build -f engine/slicer/Containerfile -t contour-slicer-dev .
mkdir -p build/contour-slicer
podman run --rm --network none \
  -v "$PWD:/src:ro" -v "$PWD/build/contour-slicer:/build" \
  contour-slicer-dev sh -c \
  'cmake -S /src/engine -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release \
     -DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG" \
     -DCONTOUR_BUILD_SLICER=ON &&
   cmake --build /build --parallel 2 &&
   ctest --test-dir /build --output-on-failure'
```

The executable accepts
`contour-slice INPUT.stl OUTPUT.gcode [CONFIG.ini]`. Existing output paths are
rejected. The optional INI file overrides upstream configuration keys, for
example:

```ini
layer_height = 0.1
initial_layer_print_height = 0.1
```

The default configuration is a generic, single-filament Marlin experiment, not
an X2D profile. Models retain their XY coordinates and are placed on the bed in
Z. Output is raw G-code, not a Bambu printer-ready package: **do not send these
experiments to a printer**. Printer profiles, machine start/end sequences,
multi-material compatibility and Android remain separate work.

The pipeline contract tests generate synthetic STL boxes, exercise the actual
CLI and repeated direct C calls without a display, and independently inspect
layer heights, finite motion and positive extrusion. The Rust example runs
through the same contracts. They also exercise configuration changes and failures
that must not produce or overwrite an output file. This is initial end-to-end
evidence, not comprehensive slicing correctness or printer-safety certification.

Additional synthetic feature contracts compare enabled/disabled support,
brim and sparse infill, distinguish rectilinear from gyroid deposition, and
check continuous spiral-vase extrusion against a planar control. Assertions
inspect positive-extrusion paths and their geometry rather than trusting feature
comments. These contracts run through the CLI, repeated C calls and Rust example;
they are targeted checks, not a general G-code equivalence comparator.

## Experimental Rust API

The slicing build also produces `libcontour_engine` and the C-compatible header
[`contour/engine.h`](engine/slicer/include/contour/engine.h). The CLI calls this
same boundary. Exceptions become status codes and bounded, caller-owned error
messages; no C++ objects or allocator ownership cross the boundary. Calls are
blocking and serialized because upstream process-global state is not yet
verified for concurrent slices. The API is experimental, not a frozen ABI.

The dependency-free crate in [`rust/contour-engine`](rust/contour-engine) links
the prebuilt shared library rather than rebuilding the C++ engine through Cargo:

```rust
contour_engine::slice_stl("model.stl", "output.gcode", None)?;
```

In the dependency container, after the CMake build above:

```sh
export CONTOUR_ENGINE_LIB_DIR=/build/slicer
export LD_LIBRARY_PATH=/build/slicer
export CARGO_TARGET_DIR=/build/rust-target
cargo test --manifest-path /src/rust/contour-engine/Cargo.toml --offline --locked
cargo build --manifest-path /src/rust/contour-engine/Cargo.toml \
  --offline --locked --example slice
python3 /src/engine/slicer/test_pipeline.py /build/rust-target/debug/examples/slice
python3 /src/engine/slicer/test_features.py /build/rust-target/debug/examples/slice
```

The container includes Rust 1.75+ build, formatting and lint tools. Outside it,
use the corresponding absolute build paths and ensure the native library and
its runtime dependencies can be found by the platform loader. Native builds
remain Linux-first; adding a Rust API does not establish Windows, macOS or
Android slicing support. Unix paths retain native bytes; other platforms
currently require UTF-8 paths, and Windows narrow-path handling remains unverified.

Existing-output rejection is not atomic, and late export failures may leave
partial files. This is not a multi-tenant server API. C++ exceptions are caught,
but native crashes are not isolated; process isolation is still required for
untrusted models. Configuration remains upstream INI rather than a portable
backend-neutral settings schema. No preview, cancellation, progress reporting,
printer transport or X2D output support is added by these bindings.

## What the tests establish

- Polygon intersections with offset nozzle envelopes, holes and fill rules,
  inward offsets, overlapping islands, and translation invariance.
- Characterization of the upstream G-code checker's extrusion-width checks,
  positioning modes, arcs, malformed moves, tool selection, and line endings.
- Explicit known-limit tests: the checker accepts out-of-bed travel and can
  accept a dual-nozzle temperature mismatch. Passing it is **not** permission
  to print. Test G-code is synthetic and is not a printer job.

CI is configured for Linux x86-64/ARM64, Windows, macOS, sanitizers, and ARM64
Linux execution under QEMU, with a separate gcov artifact for the checker.
These jobs cover the lightweight baseline. Model-to-G-code CI runs separately
on native Linux x86-64 and ARM64, including the same output contracts through
the Rust example; Windows, macOS and Android slicing are not yet
verified.
A configured job is not evidence that it passed.
Broad model-to-G-code regressions, X2D output verification, and physical print
validation are still required before describing Contour as a usable slicer.

## Compiled FFF coverage and recovered tests

The headless build also runs the original polygon, polygon-offset, mutable-polygon,
Clipper-utility, indexed triangle-mesh, STL, indirect-AABB, mesh-boolean, time,
debounce, optimizer, 3MF and Voronoi test sources. The original 3MF suite is run in full; the Voronoi suite runs except the
two exact topology-count mismatches, which are characterized separately.
Their assertions are unchanged. The shared test OBJ
loader is adapted to the current upstream API, with explicit load-error handling.

**Known upstream quality-test failure, not fixed or dismissed:** `Simplify mesh by Quadric edge collapse
to 5%` fails its reverse surface-distance assertion on the frog mesh
(`tests/libslic3r/test_indexed_triangle_set.cpp:282`). Forty-seven other original
cases (354 assertions) pass. This case is separated from the passing suite and executed by
`contour.upstream-known-regression`, which requires exactly the recorded failing
assertion and no others. An unexpected pass also requires re-triage. Its JUnit
artifact retains the failure; a green characterization check does **not** mean
mesh simplification is validated. Running `contour_upstream_tests` unfiltered
still exposes the original failure.
Whether the implementation or inherited tolerance needs correction remains to
be triaged; neither the assertion nor its tolerance has been relaxed.

Current Bambu master and Prusa master were cross-referenced for inherited
failures. Prusa removed the old config test and convex/concave scenario, and
its placeholder-parser test is empty; Bambu still carries stale copies. We
removed the obsolete config-key, parser, and threshold scenarios. The 3MF
fixed coordinate fixture was also removed after an independent projection of
every transformed mesh vertex matched the production hull exactly. Only two
Voronoi component-count mismatches remain; those still exist in both upstream
slicers and are not safely disposable.

Not every inherited failure means the slicing algorithm is broken:

| Candidate | What happened | Interpretation |
|---|---|---|
| Config / placeholder parser | The old tests request removed Prusa keys (`perimeters`, `perimeter_extrusion_width`, `gcode_comments`) and stale setup. Prusa removed/emptied the corresponding suites. | **Obsolete test/API drift**. Removed; current Bambu options, validation, booleans and parser expressions have dedicated contracts. |
| Geometry convex/concave counts | A 2023 implementation changed the nonzero threshold to select turns sharper than the threshold, while the 2022 test expected every square/triangle corner. Prusa removed the scenario. | **Obsolete threshold expectations**. Removed and replaced by explicit current boundary semantics. |
| Voronoi offsets | The output component count differs at two distances. | **Real output mismatch**, but count alone cannot distinguish a bad contour from a topology split/merge near a transition. Inspect validity, area and containment before calling it an algorithm defect. |
| 3MF sinking-object hull | The transformed 2D hull has six points instead of the stored seven-point reference. | **Obsolete fixed-coordinate fixture**. Removed after an independent projection of every transformed source-mesh vertex exactly matched the production cache. |
| Quadric simplification | The simplified frog mesh exceeds the reverse surface-distance quality tolerance. | **Confirmed quality-contract failure** in one direction. The production simplifier still needs a numeric diagnosis; no code or tolerance has been changed. |

Passing coverage and a failure-free subset do not reclassify these mismatches.
They remain explicit until an independent geometry/config oracle separates
stale expectations from real defects.

End-to-end feature contracts now also compare tree support, an inner brim,
disconnected islands, a ring with a nested island, and top-surface ironing
against geometric disabled controls. They inspect positive-extrusion locations,
heights and continuity, not comments alone.

The next feature wave adds support-interface deposition, skirt footprint/height,
real bridge extrusion, concentric and triangular infill, enabled/disabled shell
layers, and elephant-foot compensation. All compare physical extrusion geometry
to an off/control configuration; seven mutation checks remove or substitute the
feature and are rejected by independent coordinate/continuity assertions.

The pattern wave expands that matrix with normal-support interface patterns
(`rectilinear` and `concentric`), support-base patterns (`rectilinear` and
`honeycomb`), and `grid`/`cubic` sparse infill. Each check distinguishes
direction families or progressive loop spans from positive deposited moves and
retains a disabled control. The recovered mutable-priority-queue suite adds
five cases and 46,803 assertions covering addressing, queue order, rescheduling,
and complex pop behavior.

The original unit suite also now covers TriangleSelector paint stream truncation
and integer overflow, PNG signature/resolution/pixel round trips, current config
INI/flow/tool-change/bed-shape behavior, and Emboss line/font shaping. The two
remaining old config scenarios were removed rather than normalized: valid full
config cereal support lacks `ConfigOptionPointsGroups`, and the skirt magic
number predates the current flow-derived geometry. Current skirt monotonicity and
Bambu option access are tested separately.

Use a fresh build directory for each coverage baseline. In the slicing
dependency container, configure with both `-DCONTOUR_BUILD_SLICER=ON` and
`-DCONTOUR_ENABLE_COVERAGE=ON`, then build and run CTest and the Rust checks above.
Coverage uses GCC with atomic counters because slicing runs worker threads.
Instrumented feature suites have a 2400-second CTest deadline instead of the
normal 180 seconds. Set `CONTOUR_FEATURE_SLICE_TIMEOUT=300` before the coverage
Rust checks to allow slower instrumented subprocesses (normal default: 60 seconds);
CTest sets this automatically for its coverage feature suites.
Generate reports inside that same container/mount layout:

```sh
python3 /src/engine/coverage/report.py --root /src --build /build \
  --output /build/report
```

The separate `Contour compiled FFF coverage` workflow contains the complete
recipe. Its artifact includes annotated HTML, raw gcovr JSON, per-subsystem
line/function/branch summaries, zero-hit files and a translation-unit inventory.
The inventory rejects missing instrumentation, non-atomic counters and a
component-only build masquerading as a core report. Adapter, slicing-core and
bundled-source totals stay separate; the checker has its own existing report.
The baseline intentionally has no arbitrary percentage gate yet.

A clean GCC/gcovr 8.9 [CI run of `3e041f085`](https://github.com/Xearus/contour/actions/runs/47375642817)
measured the following increase over the initial compiled-core baseline:

| Core metric | Initial | Expanded |
|---|---:|---:|
| Lines | 20.89% | 24.58% |
| Functions | 29.30% | 33.30% |
| Branches | 10.41% | 12.30% |

This adds 5,565 executed core lines; support/adhesion line coverage rises from
4.68% to 16.65%. Both runs audit 280 production translation units. Additional
test-instantiated header code expands the line denominator from 150,343 to
150,382; uncovered files remain included. These are execution measurements,
not correctness percentages.

A subsequent clean GCC/gcovr 8.9 [CI run of `78d9785d6`](https://github.com/Xearus/contour/actions/runs/47388486294),
covering the expanded feature and upstream suites, reached **27.54% lines**,
**36.22% functions**, and **13.81%** branches (41,501/150,701 core lines).
Relative to the first expanded baseline, this executes 4,536 additional core
lines: supports/adhesion rises from 16.65% to 37.72%, extrusion/fill from 37.39%
to 40.10%, and geometry from 31.42% to 33.84%. Header instantiations exercised
by the recovered tests expand the denominator; zero-hit files remain included.

A clean [triage-wave run](https://github.com/Xearus/contour/actions/runs/47410930299)
then reached **28.91% lines**, **38.17% functions**, and **14.59% branches**
(43,576/150,709 core lines). It executes 2,075 additional core lines over the
previous clean baseline: models/meshes rises from 7.66% to
13.80%, and geometry from 33.84% to 40.59%. This wave adds current Bambu
config/parser contracts, an independent full-mesh projection oracle, 13 passing
original Voronoi cases and 2 passing original 3MF cases. The two Voronoi
mismatches still run as exact failure characterizations.

The source-aligned cleanup then replaced obsolete Bambu/Prusa fixtures with
current contracts and imported Prusa's newer Voronoi repair/planarity checks.
A clean [cross-reference run](https://github.com/Xearus/contour/actions/runs/47428555329)
reaches **28.95% lines**, **38.24% functions**, and **14.62%** branches
(43,636/150,718 core lines), adding 60 executed core lines over the previous
clean baseline while deleting 438 obsolete source lines.

A clean [substantive-coverage run](https://github.com/Xearus/contour/actions/runs/47480540980)
then reached **29.65% lines**, **39.14% functions**, and **14.94% branches**
(44,743/150,903 core lines). It executes **1,107 more core lines** through
14 recovered cases/70 assertions plus seven geometric
pipeline contracts. The largest gains are `core/other` (+739 lines),
configuration (+127), geometry (+105), extrusion/fill (+56), and the layer
pipeline (+50). The denominator increases because recovered tests instantiate
and execute an additional production translation unit; uncovered files remain
included.

The first 100%-campaign wave reached **29.95% lines**, **39.71% functions**, and
**15.01% branches** (45,349/151,404 core lines). It executes 606 additional core
lines: 543 in `core/other` and 64 in extrusion/fill, while the
mutable-priority-queue tests instantiate 501 additional executable header
lines. Raw percentage therefore moves slowly even when hundreds of real lines
are newly exercised; instantiated template code remains in the denominator.

The fill/format/G-code wave reached **32.32% lines**, **42.10% functions**, and
**16.22% branches** (48,937/151,423 core lines), executing **3,588 additional
core lines**. Extrusion/fill gains 1,511 lines, G-code 594, models/meshes 860,
geometry 323 and `core/other` 93. It adds 33 conformal/radial fill cases with
920 passing assertions, a real Bambu 3MF fixture load, exact fill/3MF runtime
failure characterizations, and seam/crossing/retraction/cooling G-code controls.

The following support/preset/fix wave reaches **36.31% lines**, **46.91%**
functions, and **18.71% branches** (54,992/151,445 core lines). It adds current
support/raft/wipe contracts, nozzle-inventory preset coverage, exhaustive
round trips for all current print-option string forms, and a production fix for
Bambu 3MF store: cloned generic enum options now retain their enum key maps.
The store/load test verifies mesh count, dimensions and placement instead of
characterizing a crash.

The processor/preset/wipe wave reaches **37.33% lines**, **48.11% functions**,
and **19.38% branches** (56,548/151,470 core lines). It executes 1,556
additional core lines through 503 G-code processor assertions, six preset
lifecycle cases/88 assertions, and four wipe-tower geometry, purge-volume and
no-op cases. `Preset`, `GCodeProcessor`, `WipeTower` and bundled JSON paths that
were previously nearly absent are now executed through deterministic public
interfaces.

The presets/3MF/Print/processor/wipe wave reaches **40.28% lines**, **50.39%**
functions, and **21.41% branches** (61,023/151,488 core lines). It executes
6,031 additional core lines and crosses 50% for both total functions and G-code
lines. The new coverage includes 23 feature contracts, 19 preset cases,
six multi-object/invalid 3MF cases, expanded direct normal/tree/raft support
matrix, four full-print ordering/tool-change cases, 503 processor assertions,
and four wipe-tower transition/purge/no-op cases. Zero-hit files fall from 279
to 254 while the report retains them in the denominator.

The deep presets/3MF/Print/support wave reaches **41.95% lines**, **51.49%**
functions, and **22.40% branches** (63,555/151,503 core lines), adding 2,532
executed core lines. It expands Bambu 3MF to 15 cases, presets to 28 cases,
support to 16 cases, and direct Print ordering/export to eight cases with
89,572 assertions. G-code line coverage reaches 52.97%, support 54.27%, and
configuration 64.34%; zero-hit files fall from 254 to 251 without exclusions.

The operations/multimaterial deepening reaches **43.73% lines**, **53.28%**
functions, and **23.46% branches** (66,250/151,507 core lines). It adds 5,227
executed core lines through 15 3MF cases/194 assertions, 41 preset cases/468
assertions, 20 processor cases/1,297 assertions, 12 direct Print/support cases,
and model cut, paint reproject, and multi-material segmentation round trips.
Layer/pipeline coverage rises to 41.91%, G-code to 53.12%, and zero-hit files
fall from 251 to 242.

The all-bundled-format/AppConfig/wipe expansion reaches **45.31% lines**,
**54.95% functions**, and **24.48% branches** (68,671/151,574 core lines),
adding 2,421 executed core lines. It loads three valid plus four intentionally
invalid calibration 3MF inputs, exercises 14 AppConfig cases, expands to 16
wipe parameter/determinism cases, and adds adaptive-cubic/lightning/honeycomb
infill plus multi-material and cut-operation contracts. Zero-hit files fall to
233.

The compatible legacy-recovery wave reaches **46.00% lines**, **55.58%**
functions, and **24.95% branches** (69,767/151,681 core lines), adding 1,096
executed core lines. Eight current-compatible Flow/GCodeWriter/Print cases run;
nine stale cases are excluded for removed options, fixed-count geometry
expectations, invalid flow settings, or pre-assertion crashes. Zero-hit files
fall from 233 to 232.

The measurement/calibration/fill wave reaches **47.42% lines**, **57.64%**
functions, and **25.77% branches** (72,066/151,969 core lines), adding 2,299
executed core lines. It covers extracted planes, edges, corners, circles,
distance and assembly operations; pressure-advance speed and pattern
generation across material/nozzle/layer modes; and adaptive, radial-zigzag,
and conformal infill on solid and holed geometry. It also recovers the
current-compatible geometry and marching-squares suites, documenting the
remaining three raster topology expectations as unresolved behavior.

The model/build-volume wave reaches **47.90% lines**, **58.43% functions**,
and **26.07% branches** (72,808/151,986 core lines), adding 742 executed core
lines. Sixteen deterministic cases cover model ownership, copy/clone IDs,
volumes and materials, instances and bed placement, deletion, transforms,
duplication, 3MF round trips, rectangular/circular/convex/custom beds,
extruder limits, and G-code path containment.

The recovered PrintObject/modifier/support wave reaches **48.12% lines**,
**58.67% functions**, and **26.22% branches** (73,130/151,986 core lines).
It restores periodic wall/modifier behavior, object layer-height generation,
and seven support-on-wipe-tower material/tool cases. The wipe-tower
determinism contract now serializes process-global print fixtures before
comparison, eliminating an ARM-only overlap failure.

The assembly/extrusion-simulation wave reaches **49.00% lines**, **59.47%**
functions, and **26.81% branches** (74,478/151,993 core lines), adding 1,348
executed core lines. Eleven deterministic cases cover assembly step/tree
serialization, model rebinding, invalid and multi-object inputs, extrusion
paths and accumulators, coordinate shifts, reset, and every simulation mode.

The triangle/format/mixing wave reaches **50.31% lines**, **60.73%**
functions, and **27.51% branches** (76,472/152,007 core lines), adding 1,994
executed core lines. Twenty-four cases cover TriangleSelector mutation,
painting, subdivision and persistence; 3MF, OBJ, STL and AMF round trips and
invalid inputs; and filament blending, mixed-material validation, flush
prediction, gradient parsing and multi-nozzle mappings.

The slicing/cut/mesh wave reaches **51.02% lines**, **61.61% functions**,
and **27.88% branches** (77,557/152,015 core lines), adding 1,085 executed
core lines. Twenty-two cases cover fixed/adaptive/edited layer profiles,
cube/pyramid/tilted slicing, cut planes and connectors, CutSurface/model
conversion, and TriangleMesh transforms, split/merge, repair, hull, STL and
invalid/empty states.

The perimeter/fill/config wave reaches **51.39% lines**, **61.92% functions**,
and **28.11% branches** (78,096/151,958 core lines), adding 539 executed core
lines. Twelve cases cover classic and Arachne perimeter tool paths, direct
rectilinear/concentric factory variants on solid and holed islands, and
PrintApply model/configuration lifecycle and invalidation.

The orientation/color/SVG wave reaches **52.06% lines**, **62.97% functions**,
and **28.48% branches** (79,118/151,976 core lines), adding 1,022 executed
core lines. Fifteen cases cover model/mesh orientation, perimeter-region line
and extrusion segmentation, RGB/RGBA and recipe behavior, SVG drawing/static
serialization, NanoSVG parsing, bounds and polygon conversion.

The circle/placeholder wave reaches **52.28% lines**, **63.26% functions**,
and **28.59% branches** (79,453/151,978 core lines), adding 335 executed
core lines. Eight cases cover circle fitting, arc clipping/splitting, helper
geometry, placeholder configuration and overrides, timestamps, expressions,
and deterministic syntax errors.

The EdgeGrid wave reaches **52.49% lines**, **63.37% functions**, and
**28.72% branches** (79,781/151,979 core lines), adding 328 executed core
lines. Four cases cover contour cell construction, signed-distance fallback,
open/closed segmentation, intersections, and simplified contour output.

The preset/3MF/tool-order wave reaches **52.80% lines**, **63.58% functions**,
and **28.91% branches** (80,243/151,984 core lines), adding 462 executed core
lines. Thirteen cases deepen preset clone/rename/delete/default/compatibility,
3MF load strategy/progress/cancellation/error paths, and tool ordering, sparse
layer, invalid mapping, and wipe compaction behavior.

The layer/support/config wave reaches **53.05% lines**, **63.98% functions**,
and **29.11% branches** (80,845/152,396 core lines), adding 602 executed core
lines. It covers layer backup/restore, merged slices, flows, adaptive state and
simplification; support plane collection, offsets, layer ordering and
parameters; and deep config cloning, serialization, substitutions, validation,
nozzle maps, geometry gates, and indexed application.

The brim/support/tooling wave reaches **53.25% lines**, **64.19% functions**,
and **29.18% branches** (81,153/152,396 core lines), adding 308 executed core
lines. It covers outer/inner/combined brim output, gaps and ears, support
storage/layer merge/contact parameters, flow solver capacity/group behavior,
custom tool ordering, wipe no-ops, and G-code custom-marker index alignment.

The multimaterial/emboss/interlocking wave reaches **54.26% lines**, **65.10%**
functions, and **29.86% branches** (82,704/152,425 core lines), adding 1,551
executed core lines. It covers face-color and volume segmentation, paint and
threshold paths, headless font/glyph/shape/projection emboss operations,
voxel walking/dilation, overlap segmentation, and connector entry states.

The plane-path/merge/SVG wave reaches **54.81% lines**, **65.61%**
functions, and **30.14% branches** (83,538/152,425 core lines), adding 834
executed core lines. It covers Archimedean/Hilbert/Octagram fill and ironing,
adaptive merge eligibility/bands/slabs, and centered headless SVG extrusion,
transforms, compound holes, strokes, gradients, and invalid inputs.

The filament-group utility wave reaches **54.88% lines**, **65.70%**
functions, and **30.18% branches** (83,646/152,425 core lines), adding 108
executed core lines. It covers color/metadata ordering, capacity derivation,
unprintable limit remapping, multi-nozzle change estimates, used-value updates,
and preferred candidate retention.

The Print/WipeTower state wave reaches **55.12% lines**, **65.98%**
functions, and **30.34% branches** (84,019/152,426 core lines), adding 373
executed core lines. It covers lifecycle status/invalidation, previous-G-code
reload, multi-object timelapse/sequencing, spiral export, purge matrices and
multipliers, sparse/priming/scrape/bridge no-ops, tool counts, fine layers,
serialization, and unwritable-output failure.

The filament planner/classification wave reaches **55.32% lines**, **66.12%**
functions, and **30.43% branches** (84,315/152,427 core lines), adding 296
executed core lines. It exercises complete flush/match/best-fit planner modes
and constrained filament assignment. `Arrange`, texture-to-color painting and
the disabled STEP loader are now characterized in `engine/upstream.json` as
compiled operations that are not reachable from Contour's STL-to-G-code path.

The TreeSupport matrix wave reaches **55.44% lines**, **66.18% functions**,
and **30.54% branches** (84,510/152,427 core lines), adding 195 executed core
lines. Strong, hybrid and organic supports run across perforated, bridge and
enforcer geometry with branch-angle, threshold, interface, layer, critical
region, build-plate and determinism checks.

The generated filament-planner wave reaches **55.60% lines**, **66.35%**
functions, and **30.62% branches** (84,753/152,427 core lines), adding 243
additional core lines beyond the prior planner/classification wave. Seeded
property cases execute mode, strategy, timing, capacity, and constrained-slot
transitions without masking the five inherited oversubscription regressions.
The finalized capacity repair raises it to **55.62% lines**, **66.34%**
functions, and **30.63% branches** (84,841/152,550 lines): the final selected
nozzle map is rebalanced within compatible extruder/nozzle capacity, all five
inherited failing seeds now satisfy their constraints, and the full generated
60-case FilamentGroup property matrix passes.

The bundled-preset construction wave reaches **55.74% lines**, **66.42%**
functions, and **30.70% branches** (85,042/152,569 core lines), adding 201
executed core lines. Real one-filament, multi-filament, and extruder-variant
Anker configurations now construct safely, preserving every filament ID,
compatibility condition, and inheritance entry.

The three-dimensional infill wave covers the previously unexecuted 3D
Honeycomb and CrossHatch implementations across solid and holed topology,
density, angle, and layer phases. It executes **125/132 Honeycomb lines** and
**118/122 CrossHatch lines**, with 243 production lines reached in total.

The bridge-detection wave exercises owned and borrowed regions, automatic and
forced directions, precise and standard coverage, unsupported edges, and the
fully airborne case. It raises `BridgeDetector.cpp` from zero to **215/224
lines**, **258/436 branches**, and **11/11 functions**.

The G-code smoothing wave covers sparse cooling-node IDs, feed-rate filtering,
recalculation, non-adjustable lines, and zero-duration segments. It executes
**98/128 lines**, **79/132 branches**, and **7/10 functions** in
`Smoothing.cpp`; the remaining three private layer-time functions have no
production caller in the headless smoothing pipeline. Recalculation now
iterates the cooling-node map instead of treating sparse IDs as dense indices.

The print-conflict wave exercises cross-object overlap and crossing detection,
same-object and support-role suppression, positive/negative raster directions,
and multi-object layer queues. It raises `ConflictChecker.cpp` from 2 to
**110/205 lines**, **126/366 branches**, and **8/14 functions**.

The headless log-redaction wave covers direct field masking, recursive JSON
objects and arrays, embedded JSON, numeric sensitive fields, and unknown
field pass-through. It reaches **107/125 lines**, **179/357 branches**, and
**10/10 functions**, and fixes IPv4 masking to preserve the dotted suffix.

The clean re-evaluation from a newly configured and fully rebuilt coverage tree
reaches **56.33% lines**, **66.99% functions**, and **31.04% branches**
(85,938/152,566 core lines). It runs all 53 tests against matching gcov notes;
the serial rerun of the timing-sensitive FilamentGroup property suite removes
CPU-contention timing noise from the measurement.

Run `engine/coverage/run.sh` to rebuild, clear old counters, execute the full
suite serially, and regenerate a clean report. Set `CONTOUR_COVERAGE_FRESH=1`
for a completely new CMake tree or override
`CONTOUR_COVERAGE_BUILD_DIR`/`CONTOUR_COVERAGE_REPORT_DIR`.

The arc-fitting wave exercises circular, linear, mixed, reversed, short, and
zero-tolerance paths. It reaches **76/80 lines**, **72/120 branches**, and
**2/2 functions** in `ArcFitter.cpp`; the clean core total rises to
**56.39% lines**, **67.03% functions**, and **31.08% branches**
(86,033/152,566 core lines).

The support-recommendation wave resolves bundled JSON and typed parameter
variants, then validates all built-in material-pair rules and priority
selectors. It reaches **114/144 lines**, **217/514 branches**, and **8/8
functions** in `SupportRecommendedParams.cpp`; the clean core total is
**56.45% lines**, **67.08% functions**, and **31.14% branches**
(86,133/152,572 core lines).

The interlocking wave slices real overlapping two-material volumes, then runs
filtered, unfiltered, rotated, and unrotated connector generation. It reaches
**224/319 lines**, **246/546 branches**, and **12/19 functions** in
`InterlockingGenerator.cpp`; the clean core total is **56.61% lines**,
**67.19% functions**, and **31.24% branches** (86,368/152,572 core lines).

The mesh-boolean wave covers CGAL difference/union/intersection, MCUT
conversion, all four boolean modes, callbacks, cancellation, empty inputs, and
disconnected components. It reaches **295/553 lines**, **298/1,044 branches**,
and **28/57 functions** in `MeshBoolean.cpp`; the clean core total is
**56.78% lines**, **67.35% functions**, and **31.32% branches**
(86,635/152,588 core lines). The tests also repair the MCUT `B_NOT_A`
dispatcher, which previously returned an empty result.

After merging Bambu Studio through `e80c5de18`, the upstream source closure grew
to 284 translation units and 156,628 core lines. A fresh serial 53-test run
re-establishes the baseline at **56.08% lines**, **66.95% functions**, and
**30.90% branches** (87,832/156,628 core lines). The merge also restores
custom-printer multi-nozzle fallback and expands preserved filament maps when a
new solver result adds slots.

The conformal-fill cleanup removes 321 retained-but-unreachable polar/chart
helper lines; the public implementation has used radial ZigZag exclusively.
The remaining live implementation executes **66/82 lines** and **3/3
functions**, reducing the denominator before coverage is added.
The abandoned `FillConformalChart` translation unit is also removed after
confirming it has no production callers. This eliminates another 783 executable
lines and leaves the post-cleanup compiled core at **56.26% lines**,
**67.10% functions**, and **30.99% branches** (87,504/155,524 lines).

Coverage reports now retain the compiled-core total and additionally publish an
evidence-based **reachable FFF core** metric. Exact GUI-, resin-, disabled-,
texture-, preview-, and no-caller files are listed in
`engine/coverage/reachability.json`; the current reachable result is
**58.51% lines**, **69.09% functions**, and **32.26% branches**
(87,834/150,124 lines) before the chart removal, and
**58.59% lines**, **69.09% functions**, and **32.29% branches**
(87,504/149,341 lines) afterward.

The SVG utility wave covers CSS class folding, clip paths, fill and stroke
conversion, color-region partitioning, overlap ordering, disk caching, and
malformed/missing inputs. It raises `NSVGUtils.cpp` to **385/494 lines**,
**394/836 branches**, and **26/28 functions**; core coverage reaches
**56.46% lines** and reachable FFF coverage reaches **58.79% lines**.

The PNG utility wave covers RGB/RGBA/gray encode and decode, scaling, stream
reads, orientation, signature checks, invalid payloads, and write failures.
It raises `PNGReadWrite.cpp` to **148/175 lines**, **122/281 branches**, and
**17/21 functions**; core coverage reaches **56.53% lines** and reachable FFF
coverage reaches **58.87% lines**.

The external-resource wave covers UTF-8 percent decoding, file URI authorities,
Windows portable paths, case-insensitive path walks, ambiguity/failure cases,
relative resolution, and basename fallback. It raises
`ResourcePathUtils.hpp` to **126/136 lines** and **12/12 functions**; core
coverage reaches **56.60% lines** and reachable FFF coverage reaches
**58.95% lines**.

The core utility wave covers directory state, copy/rename/check operations, file
classifiers, UTF-8/path/string helpers, XML, powers, time formatting, process and
memory metadata, and MD5-backed file IO. It raises `utils.cpp` to **334/518
lines**, **255/811 branches**, and **55/70 functions**; core coverage reaches
**56.77% lines** and reachable FFF coverage reaches **59.12% lines**.

The multi-diameter support wave now exercises the enabled planner, not only its
disabled guard: two material regions, fine/coarse maps, pinned support/interface
filaments, adaptive bands, slab folding, and lookup boundaries. It raises
`SupportMergePlan.cpp` to **244/270 lines**, **210/364 branches**, and
**24/24 functions**; core coverage reaches **56.88% lines** and reachable FFF
coverage reaches **59.24% lines**.

This measures the **compiled FFF source closure**, including compiled but unused
import/CAD functionality, not every upstream capability. System libraries,
disabled source files, preprocessor-disabled code and uninstantiated templates
are outside its denominator. Translation units with no reported executable
lines are listed explicitly rather than silently treated as covered. Rust
wrapper execution exercises the C++ engine but Rust source coverage is separate.
Full-pipeline sanitizer/fuzzing campaigns and broader feature fixtures remain
subsequent reliability work; the lightweight sanitizer job is not that evidence.

## Paired models and reference G-code

[`engine/fixtures/reference-corpora.json`](engine/fixtures/reference-corpora.json)
pins the [OpenGCode MultiSlicer Corpus](https://github.com/fsprojekti/opengcode-multislicer-corpus)
release and commit. It provides 20 source geometries paired with 60 G-code
outputs from PrusaSlicer, CuraEngine and OrcaSlicer, plus source/output hashes,
slicer versions, profiles and generation metadata. These are comparison
candidates, **not trusted ground truth or printable Contour jobs**.

The initial selected pair is an MIT-licensed rack hinge STL with outputs from
all three engines. Large assets are optional and stay outside Git and default
CI. To import the pinned release archive (approximately 413 MB):

```sh
mkdir -p build/reference-cache
gh release download v1.0.0 --repo fsprojekti/opengcode-multislicer-corpus \
  --pattern opengcode-multislicer-corpus-v1.0.0.zip --dir build/reference-cache
python3 engine/fixtures/import_reference.py \
  --archive build/reference-cache/opengcode-multislicer-corpus-v1.0.0.zip \
  --output build/reference-cache/verified
```

The offline importer checks the archive and selected STL/G-code sizes and
SHA-256 hashes, preserves accompanying attribution/license manifests and
profiles, rejects path escapes and differing existing files, and writes a local
provenance record. It never executes downloaded code or sends G-code to a
printer. The corpus has per-model licenses, not one blanket data license.
Its virtual Prusa XL setup is not an X2D reference.

**Semantic comparison remains to be implemented.** The intended comparison is
not text equality, equal bounds, equal layer counts or equal total filament.
It must interpret positioning/extrusion modes, resets, units, tools and arcs;
distinguish retractions, primes and Z hops from deposited material; and compare
per-layer/per-tool deposition footprints and material distribution with explicit
geometric tolerances. Missing holes or thin features must not disappear behind
an acceptable whole-object average. Thermal, cooling, travel and ordering
constraints need separate checks: similar deposited geometry alone does not
prove similar printability, strength or safety. Same-engine regressions and
cross-slicer comparisons need different tolerances and matched effective
settings. We do not yet claim the three reference outputs are equivalent.

The inherited project and applicable Contour changes are licensed under
AGPLv3; bundled dependencies retain their own licenses. The original Bambu
Studio documentation follows.

---

![image](https://user-images.githubusercontent.com/106916061/179006347-497d24c0-9bd6-45b7-8c49-d5cc8ecfe5d7.png)
# BambuStudio
Bambu Studio is a cutting-edge, feature-rich slicing software.  
It contains project-based workflows, systematically optimized slicing algorithms, and an easy-to-use graphic interface, bringing users an incredibly smooth printing experience.

Prebuilt Windows, macOS 64-bit and Linux releases are available through the [github releases page](https://github.com/bambulab/BambuStudio/releases/).

Bambu Studio is based on [PrusaSlicer](https://github.com/prusa3d/PrusaSlicer) by Prusa Research, which is from [Slic3r](https://github.com/Slic3r/Slic3r) by Alessandro Ranellucci and the RepRap community.

See the [wiki](https://github.com/bambulab/BambuStudio/wiki) and the [documentation directory](https://github.com/bambulab/BambuStudio/tree/master/doc) for more information.

# What are Bambu Studio's main features?
Key features are:
- Basic slicing features & GCode viewer
- Multiple plates management
- Remote control & monitoring
- Auto-arrange objects
- Auto-orient objects
- Hybrid/Tree/Normal support types, Customized support
- multi-material printing and rich painting tools
- multi-platform (Win/Mac/Linux) support
- Global/Object/Part level slicing parameters

Other major features are:
- Advanced cooling logic controlling fan speed and dynamic print speed
- Auto brim according to mechanical analysis
- Support arc path(G2/G3)
- Support STEP format
- Assembly & explosion view
- Flushing transition-filament into infill/object during filament change

# How to compile
Following platforms are currently supported to compile:
- Windows 64-bit, [Compile Guide](https://github.com/bambulab/BambuStudio/wiki/Windows-Compile-Guide)
- Mac 64-bit, [Compile Guide](https://github.com/bambulab/BambuStudio/wiki/Mac-Compile-Guide)
- Linux, [Compile Guide](https://github.com/bambulab/BambuStudio/wiki/Linux-Compile-Guide)
  - currently we only provide linux appimages on [github releases](https://github.com/bambulab/BambuStudio/releases) for Ubuntu/Fedora, and a [flathub version](https://flathub.org/apps/com.bambulab.BambuStudio) can be used for all the linux platforms

# Report issue
You can add an issue to the [github tracker](https://github.com/bambulab/BambuStudio/issues) if **it isn't already present.**

# License
Bambu Studio is licensed under the GNU Affero General Public License, version 3. Bambu Studio is based on PrusaSlicer by PrusaResearch.

PrusaSlicer is licensed under the GNU Affero General Public License, version 3. PrusaSlicer is owned by Prusa Research. PrusaSlicer is originally based on Slic3r by Alessandro Ranellucci.

Slic3r is licensed under the GNU Affero General Public License, version 3. Slic3r was created by Alessandro Ranellucci with the help of many other contributors.

The GNU Affero General Public License, version 3 ensures that if you use any part of this software in any way (even behind a web server), your software must be released under the same license.

The bambu networking plugin is based on non-free libraries. It is optional to the Bambu Studio and provides extended networking functionalities for users.
By default, after installing Bambu Studio without the networking plugin, you can initiate printing through the SD card after slicing is completed.

