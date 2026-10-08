# Pinned Strudel reference corpus

This is a partial M1/T03/T04 event inventory. `manifest.json` covers deterministic event and pattern semantics, including the unchanged Garden alias pattern; `reference-t04.json` separately pins the two T04 selection/playback-control cases. The corpus does not cover the full Strudel feature inventory, all native sample audio, Android behavior, editor workflows, or full M1/M2 acceptance.

Run a fresh M1 capture from the repository root:

```powershell
node web/reference.mjs --capture
```

To write the T03 event capture without overwriting the existing M1 build
artifact:

```powershell
node web/reference.mjs --capture --output build/m2/t03/garden-event-capture.json
```

Capture the supplemental T04 event cases without replacing the M1 fixture:

```powershell
node web/reference.mjs --capture --output build/m2/t04/garden-event-capture.json
```

Routine web checks run from the repository root as `npm.cmd --prefix web run check`; they compare the approved M1/T03 and T04 fixtures separately. Review event/provenance changes before promoting a capture.


The runner writes under `build/`; capture is deliberately separate from
comparison, and routine web checks never rewrite a reference result.

The browser audio capture uses the pinned Strudel packages and audio-worklet
plugin from `vendor/strudel`, plus the local Garden manifest assets. Install
the upstream lockfile dependencies and start its capture page:

```powershell
pnpm --dir vendor/strudel install --frozen-lockfile --ignore-scripts
node web/garden-audio-capture.mjs
```

Open the printed localhost URL and click **Capture 2 cycles at 48 kHz**. Each
browser page writes to a unique output directory; after its report is saved,
the button locks to prevent overwrites. If report saving fails, the page shows
the WAV path and save error, and the button remains enabled to resubmit the
same report without rerunning Strudel or replacing the WAV artifact. It uses
`renderPatternAudio` from the pinned `@strudel/webaudio`, keeps the unchanged `s("bd sd hh sd")`, validates the
renderer's RIFF/WAVE PCM data as stereo 48 kHz with exactly 96,000 frames, and
records local sample loads, Strudel log errors, browser errors, provenance, and
the WAV. Output is isolated under `build/m2/t03/garden-audio/`; it does not
modify the committed fixture or use a remote sample catalog.

For T04 audio, use the capture page's **Capture T04 selection, rate, reverse, and regions** link (the URL has `?case=t04`) and click the same capture button. This uses the six-line patterned T04 source, validates the 48 kHz stereo 96,000-frame WAV, and writes under `build/m2/t04/garden-audio/`; T03 remains isolated under `build/m2/t03/garden-audio/`.


The event runner requires every vendored Strudel path in its esbuild metafile
input closure to be listed and hash-match `manifest.json`'s path-to-SHA-256
map before loading the oracle. The browser runner verifies the separately
recorded audio-route closure from the same canonical `vendor/strudel` checkout
before serving.
Dependencies remain pinned by `web/package-lock.json` and `vendor/strudel/pnpm-lock.yaml`.
Node and esbuild versions are recorded; routine web checks never rewrite the
reviewed `reference.json` event snapshot. Promote a new event capture only
after reviewing the event and provenance diff.

