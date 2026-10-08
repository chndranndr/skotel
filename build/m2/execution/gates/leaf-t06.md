# Gates: M2-T06 sample helpers and generative loading

Scope: Implement unchanged Strudel sample registration and duration helpers with bounded asynchronous preparation and cancellation-safe late asset loading.

- [x] G1: Pinned reference cases for object maps, source URLs/`github:` identities, alias maps, sound aliases, and duration helper aliases produce literal expected results offline.
  CHECK: `npm.cmd --prefix web run check`
  EXPECT: `PASS`
  EVIDENCE: Parent fresh build/check passed with `ok:true` and 14 reference cases. Focused Release loader/catalog checks passed 40/40, including original/lookup identity conflicts, GitHub shorthand, shared payload URL metadata, and native QuickJS playback.

- [x] G2: Native checks decode actual later-window files and prove missing/corrupt asset, timeout, capacity, Pause/focus cancellation, and supersession preserve the healthy program without stale adoption or automatic resume.
  CHECK: `./scripts/build.ps1 -SkipWeb -SkipApk`
  EXPECT: `PASS`
  EVIDENCE: Parent fresh Release host suite: 248 passed, 0 failed. Includes actual later-window and positive-nudge delayed-file cases, candidate failure/recovery, timeout, queue capacity, cancellation, and preserved active playback.

- [x] G3: Every callback-side sample reference is immutable and bounded; loading, file access, and final-owner destruction stay outside the audio callback.
  EVIDENCE: Parent Release host suite passes the atomic sample-pin and off-callback final-owner retirement checks. Independent T06 review found no callback-safety or Android status JSON flags.

- [x] G4: A validated immutable catalog version can be installed for subsequent Updates while active programs and queued/playing events retain the version and sample owners they already use.
  CHECK: `./scripts/build.ps1 -SkipWeb -SkipApk`
  EXPECT: Existing playback remains valid and a later Update resolves the newly installed local source mapping.
  EVIDENCE: Parent focused Release loader/catalog check passes the install case: previous Garden PCM and live pins survive adoption; a later Update resolves the URL-backed imported map; the retired snapshot clears after leases drain. Catalog identity includes a manifest digest.

- [x] G5: The T06-owned source files and behavior checks pass parent review against the recorded data contract.
  EVIDENCE: Parent web build/check, full Release host (248/248), and focused loader/catalog (40/40) are green.
  REVIEW: Independent GPT-5.6-sol reviewer reported “No flags” for the frozen shorthand fix and the full T06 contract.
