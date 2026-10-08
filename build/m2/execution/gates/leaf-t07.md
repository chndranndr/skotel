# Gates: M2-T07 community-bank imports

Scope: Import a local bank, validate it fully, atomically publish its original-source mapping, and preserve the prior bank and playback on failure.

- [x] G1: A real local bank imported through Android's system picker resolves unchanged source-address code offline after process restart.
  EVIDENCE: Parent rerun on the disposable Android 14/API 34 x86_64 AVD imported WAV and MP3 banks through the system directory picker, added a second source without discarding the first, and replaced only the first source. After force-stop and a fresh service process, both the original URL and github source identities resolved; startup removed the superseded immutable versions. A repeated restart check with Android airplane mode enabled also resolved both identities.

- [x] G2: Wrong version, missing/corrupt file, unsafe path, unsupported codec, resource-limit, mapping-conflict, cancellation, and storage-failure cases reject without changing the old bank or playback.
  EVIDENCE: The parent reran wrong-version, missing, corrupt, traversal, unsupported-codec, entry-cap, 256 MiB storage-cap, source-conflict, picker/provider cancellation, and provider-storage failure cases. Assertions confirmed the prior catalog mapping and healthy draft/active/playback were preserved.

- [x] G3: The picker/storage/native boundary is reviewed and its data path is verified on an Android runtime, with destructive scenarios confined to a disposable emulator.
  EVIDENCE: Parent source review covered staged manifest validation, payload copy/fsync and limits, immutable per-source/aggregate publication, rollback, decoder validation, process-restore cleanup, and cancellation results. The clean-state import/restart phases and existing SmokeInstrumentation passed on emulator-5554. The only app-data clear was on that disposable AVD after detecting prior test mappings; no tablet command reached the device.
