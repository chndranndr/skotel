# Gates: canonical asset and rights audit

Scope: Retain the full canonical website census for audit, verify the default Garden package, and record incomplete-profile and rights issues without making full-profile sample completeness a default-package gate.

- [x] G1: The default-scope packaged/imported samples have source identities and validated manifests; incomplete profile families and unavailable payloads remain in the audit and are not presented as playable.
  EVIDENCE: The parent inspected the editor (no sample picker; optional completion is off and `soundMap` is unset), Android has no INTERNET permission and blocks WebView network loads, and the native catalog is built from validated manifests. The asset audit and optional policy retain all omitted families and gaps.

- [x] G2: Corrected VCSL paths are confirmed against upstream and the actual payloads are fetched, format-checked, hashed, and mapped without changing public aliases or variant ordering.
  EVIDENCE: docs/M2-VCSL-Corrections.json and docs/M2-ASSET-AUDIT.md record all eight corrected tom_mallet paths in original order. Each payload returned HTTP 200, passed RIFF/WAVE checks, and has a size and SHA-256 hash.

- [x] G3: Each highlighted rights issue is resolved or names the exact affected files and missing grant/version evidence. No payload with unresolved redistribution rights is packaged.
  EVIDENCE: docs/M2-ASSET-AUDIT.md links each exact map/profile path set: all 2,348 Tidal files, 74 Dirt files across nine folders, the 21 `num` paths crosswalked to CC BY 4.0 source filenames and IDs, all 41 Uzu drumkit files, and all 131 Mridangam files. The APK source assets contain only the isolated Garden fixture; none of the unresolved payloads is packaged. The Tidal, 74 Dirt, Uzu drumkit, and Mridangam rows are now optional for default packaging under docs/M2-OPTIONAL-SAMPLE-ASSETS.md.

- [x] G4: Every default-bundled sample has a reproducible manifest, per-file hash/size, source notice, and verified public alias, within the bounded resource policy.
  EVIDENCE: Parent rerun verified 18 Garden manifest entries (`bd`, `sd`, `hh`), 18/18 RIFF/WAVE payloads and SHA-256/size values, the Mot4i notice, and the APK's exact Garden path set/hashes. APK sample assets contain no other family. Optional families remain audit-only default scope.
