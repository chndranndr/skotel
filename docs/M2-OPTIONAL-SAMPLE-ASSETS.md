# M2 sample availability and optional assets

Updated: 8 October 2026

## Decision

At the user's direction, completeness of the pinned Strudel website sample
profile is not a blocker for M2. Families that are absent, only partly mapped,
or not packaged may stay optional for the default install. Keep their source
identities, coverage gaps, and any licensing questions in the asset audit; do
not describe an incomplete family as a complete offline bank.

The default package currently contains only the isolated Mot4i Garden fixture:
the `bd`, `sd`, and `hh` aliases backed by 18 validated WAV files. Only a
sample present in the installed validated catalog or a successfully imported
local catalog may be shown or suggested as playable. Missing sample names must
produce a visible actionable error and preserve healthy playback. Never
populate a picker or completion list from the full upstream census alone.

The current app has no sample picker, and its optional Strudel completion
catalog is empty. Its native catalog is built from the validated packaged or
imported manifest. Keep this behavior if a picker or sample completion is
added later: it must read the active validated catalog. The Android importer
checks supported formats, paths, and resource limits; it does not determine
whether a user has rights to imported files.

The compatibility matrix only has `in` and `excluded` scope values. Rows marked
`excluded` here mean optional for the default package, not technically
unimportable. The full pinned website profile remains an audit/reference set;
it is not the default app's promised bank list.

## Optional default-package families

| Matrix row | Mapped content | Recorded issue or reason for omission |
| --- | --- | --- |
| `ASSET-PIANO` | 29 mapped Salamander references | Asset map and all payloads are not pinned into the app package. The audit records Alexander Holm and CC BY 3.0 evidence. |
| `ASSET-VCSL` | 1,908 mapped references | Only eight corrected `tom_mallet` payloads have been fetched and hashed; the complete map/payload package is not installed. The audit records CC0 evidence. |
| `ASSET-UZU-WAVETABLES` | 7 groups; 21 references, 16 unique paths | Full payload set is not packaged; wavetable rendering remains M4. Preserve the recorded notices and credits if ever included. |
| `ASSET-DIRT-NUM` | 21 mapped `num/*.wav` recordings | Crosswalk and CC BY 4.0 notice are recorded, but the complete payload set is not packaged. Retain the tim.kahn credit if included. |
| `ASSET-TIDAL-DRUMS` | 2,348 Tidal drum-machine recordings | The inspected source tree has no license or recording-level redistribution grant. |
| `ASSET-DIRT-UNRESOLVED` | 74 Dirt recordings across `casio`, `crow`, `east`, `insect`, `jazz`, `metal`, `numbers`, `space`, and `wind` | No matching source-backed redistribution notice was found for these mapped files. |
| `ASSET-UZU-DRUMKIT` | 41 Uzu drumkit recordings | The root Unlicense scope for contributor-provided recordings is unclear. |
| `ASSET-MRIDANGAM` | 131 Mridangam recordings | The creator's CC BY-SA statement has no version; the curator separately states 4.0. |

The audit retains source revisions, paths, notices, and the evidence still
missing in [M2-ASSET-AUDIT.md](M2-ASSET-AUDIT.md). Do not include recordings
with unresolved redistribution rights in a default build. This optional scope
decision does not clear or change any license. No maintainer has been contacted.

## Required for anything presented as playable

- The sample is in the packaged fixture or a successfully imported local bank.
- Its manifest maps the public Strudel name and variant to a present payload.
- The payload passes format, path, size, and integrity checks before catalog
  publication.
- A missing, corrupt, or unsupported payload is reported visibly; it is never
  silently skipped or replaced with a generic sound, and the last healthy
  playback remains intact.
- Every payload included in the default app retains its source identity,
  reproducible hash/size, and applicable notice or attribution.

Soundfont presets remain a separate M4 matrix row and are outside this M2
decision. Their asset notices and rendering scope remain open under M4; they
are not included in the current M2 APK.

## Acceptance effect

Default M2 asset acceptance covers every file actually bundled and every
sample the app presents as available. It does not require every mapped family
in the upstream website profile. Sampler behavior in M2 remains in scope and
must be verified against samples that are actually available, including Garden
and supported imported banks. The optional source census, missing payloads,
and unresolved rights remain documented follow-up work and do not by
themselves block M2.
