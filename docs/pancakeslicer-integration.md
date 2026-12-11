# PancakeSlicer integration plan

This document records a possible future integration of PancakeSlicer's
non-planar slicing work. It is not an authorization to copy its source, does
not represent an upstream agreement, and does not make Contour printer-ready.

## Goals

- Preserve PancakeSlicer's authorship, history, license, and provenance.
- Keep PancakeSlicer improvements easy to update and submit upstream.
- Avoid importing its desktop, web, printer-network, or packaging layers.
- Keep non-planar behavior disabled by default until it passes Contour's
  headless, C API, Rust API, coverage, and safety gates.

## Recommended source relationship

Use PancakeSlicer as a pinned upstream project rather than copying selected
files into Contour as new, unattributed files.

The preferred layout is:

1. Track `ZimengXiong/PancakeSlicer` as an upstream Git remote.
2. Add the smallest required PancakeSlicer engine subset as a Git submodule
   pinned to a reviewed commit. If distributing a submodule is not suitable
   later, vendor the same tree with `git subtree` **without squash**, so its
   original commits and authors remain available.
3. Build a Contour-owned compatibility target around that pinned tree. Contour
   adapters should translate interfaces and configuration; they should not
   reimplement PancakeSlicer algorithms in parallel.
4. Put fixes that belong to PancakeSlicer in a small public fork/branch and open
   upstream pull requests first. Contour may temporarily consume those commits,
   identified by their commit hash and upstream URL, while they are reviewed.
5. Keep genuinely Contour-specific wiring outside the imported tree. This
   separation makes later merges and eventual adoption of an upstream fix
   explicit.

Do not use a squash import or untracked patch bundle. A direct copy obscures
attribution and makes it difficult to distinguish an upstream change from a
local adaptation. A wholesale rebase onto PancakeSlicer is also unsuitable:
Contour is headless and exposes a narrow C/Rust boundary, while PancakeSlicer
includes broader product and UI concerns.

## License and provenance

PancakeSlicer and Contour are AGPL-3.0 projects. Compatible licensing does not
remove the need to retain notices, authorship, and source availability.
Third-party notices inside the imported dependency closure must be reviewed
separately. Each pinned revision should be recorded with:

- upstream repository and commit;
- PancakeSlicer release or branch, if applicable;
- imported components and exclusions;
- local adapter or carry patch commits;
- upstream pull request links;
- any additional third-party licenses.

Repository maintainers should establish contact with the PancakeSlicer
maintainer before carrying substantial or long-lived divergence. Permission,
review, and coordination are not substitutes for AGPL compliance, but they
are important for responsible collaboration.

## Minimal technical boundary

The first integration should target three-axis curved tops only. The initial
dependency closure is expected to center on PancakeSlicer's `Nonplanar`
geometry, head-envelope, clearance, and flow-modulation code, plus the code
that adapts:

- `Print` and `PrintObject` state and invalidation;
- extrusion-path representation and cloning;
- G-code XYZ emission, travel, and flow;
- non-planar configuration;
- printer-head resource/profile loading.

The Contour side should expose these through an adapter with neutral
interfaces rather than spreading PancakeSlicer-specific calls throughout the
slicer. This preserves a replaceable implementation boundary if Pancake's
APIs change or if the feature is eventually moved upstream.

Do not import PancakeSlicer's desktop frontend, web UI, printer transports,
or unrelated product features.

## Staged implementation

All stages remain separate from the current conversion and coverage campaign.
Non-planar integration begins only after the conversion has a stable baseline.

### 1. Dependency spike

Pin a reviewed PancakeSlicer commit, compile its required headless source
closure, and inventory its dependencies. Keep the existing CMake build and
production behavior unchanged.

Gate: Contour's existing tests pass, and the imported target builds without
GUI, network, or printer-host dependencies.

### 2. Curved path representation and emission

Add a disabled curved-path representation, XYZ emission, flow adjustment, and
Z-speed limits. Verify planar slicing emits byte-equivalent or explicitly
documented-equivalent output when the feature is disabled.

Gate: deterministic G-code parser tests for finite coordinates, monotonic
state, extrusion accounting, travel, Z speed, and path cloning/reversal.

### 3. Curved-top geometry

Adapt the narrow curved-top/morphing pipeline for a single model, single
nozzle, and a validated printer profile. Do not silently turn unsupported
configurations into planar or non-planar output.

Gate: geometric contracts for layer surfaces, projected paths, containment,
fallback, and configuration invalidation.

### 4. Clearance and fail-closed export

Port head-envelope loading and chronological clearance verification for
deposited material and travel. Require an explicit supported head profile or
use a clearly diagnosed conservative fallback.

Gate: seeded collision fixtures, malformed/missing profiles, neighboring
objects, travel collisions, repair behavior, and blocked export on an unsafe
result.

### 5. C/Rust diagnostics and expansion

Expose warnings, fallback decisions, and blocking clearance results through a
versioned C API and the safe Rust wrapper. Expand to multiple objects,
materials, nozzles, or other non-planar modes only as separate reviewed
stages.

## Verification and physical safety

Collision checking is necessary but is not proof that a printer can safely
perform generated motion. Before any broader support claim, the project needs
supervised physical calibration prints, printer-specific documentation,
sanitizer coverage, and a conservative exported-G-code warning.

Contour should continue to describe experimental output as not printer-ready
until that evidence exists.

## Merge policy

For every PancakeSlicer-derived change:

- retain the original author in Git history;
- link the upstream commit or pull request;
- keep the imported revision pin visible;
- prefer upstreaming generic fixes before maintaining Contour-specific patches;
- document any intentional semantic divergence;
- update the pin only as an explicit, tested change;
- avoid rebasing, squashing, or renaming upstream history;
- never imply PancakeSlicer endorses Contour's output.

This approach treats PancakeSlicer as a collaborating upstream dependency,
not as a source from which work is silently extracted.
