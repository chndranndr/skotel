# M2 T08 canonical website sample profile audit

Profile census captured 2026-10-07 UTC; the `num` source crosswalk was verified 2026-10-08 UTC. This audit follows the website preload in [prebake.mjs](../vendor/strudel/website/src/repl/prebake.mjs), not the standalone REPL profile. The vendored Strudel directory has no Git metadata, so this local profile snapshot is identified by SHA-256 E6D2849312B25CBD5F5FA71339634F87EFA69B2D4C5FA3AB40F137C2EFF3FD77.

The audit records upstream statements and file identities. It does not interpret legal scope. The `num` crosswalk below compares the pinned Dirt files with public Freesound previews; those comparison downloads were transient and remain outside the app assets. The eight VCSL payload hashes below are read from the durable [VCSL correction record](M2-VCSL-Corrections.json). The downloaded WAV files remain in the local execution evidence folder.

By user decision on 8 October 2026, Tidal drum machines, 74 Dirt files, Uzu
drumkit, and Mridangam are optional for the default M2 package while their
recording-level rights remain unclear. The [optional asset decision](M2-OPTIONAL-SAMPLE-ASSETS.md)
and matrix record that scope change. The user also decided that incomplete
sample-profile families are optional for the default package, including Dirt
`num` despite its recorded CC BY 4.0 notice. These decisions do not resolve or
replace any source license evidence. The default app currently contains only
the validated Garden fixture; absent families must not be advertised as
playable.

## How the website profile resolves samples

The website preload requests six JSON maps from https://strudel.b-cdn.net/, defines Dirt's ten banks inline, and loads a separate Tidal alias map. The pinned samples() loader uses a fetched map's _base when it exists, ahead of the fallback base supplied by the caller. See [sampler.mjs](../vendor/strudel/packages/superdough/sampler.mjs). The current VCSL and Tidal maps therefore resolve to raw GitHub branch URLs. Dirt uses the explicit https://strudel.b-cdn.net/Dirt-Samples/ base.

The live map responses were fetched in memory on 2026-10-07. The SHA-256 column fingerprints the exact raw JSON response bytes at that time. The source commits in the next table are the branch heads observed during this audit. The website still names mutable branches, so those observed commit IDs are not pins in Skotel.

## Map inventory

"Path refs" counts every relative file path in the map. "Unique paths" counts distinct path strings within that family and source base. The count does not deduplicate equal audio content across repositories.

| Family | Map keys | Path refs / unique paths | Map bytes | Observed raw-map SHA-256 |
| --- | ---: | ---: | ---: | --- |
| Piano | 1 | 29 / 29 | 768 | 635d7ca83500996eaf971db5e599008b730ea91f43bdeb040986806c3c04b824 |
| VCSL | 128 | 1,908 / 1,908 | 184,126 | e4b96ea8e57a94c9797a8251f166482ffa78b9ff9702e2716a97679069ab6e78 |
| Tidal drum machines | 683 | 2,348 / 2,348 | 124,375 | 0651f9335be81b75347ef4392ad3e20520c9935681d91092927f41669f240c94 |
| Uzu drumkit | 16 | 41 / 41 | 1,771 | 212559ef6c856ab5e8b4357ca6ebc4085562885cccd407e259b7fd662a18ec04 |
| Uzu wavetables | 7 | 21 / 16 | 987 | c5c7ab0786ee1362c20ddfc944269a5bd427e9bcc7ff1c2bbd94a0f7a09f5add |
| Mridangam | 13 | 131 / 131 | 4,996 | 1b73ffc8e25d15d841ae9fc06a0e4d14cf2d0bc5cf0fb0e4485264f4f896945c |
| Dirt, inline in prebake.mjs | 10 | 95 / 95 | n/a | Profile source SHA above |

The six JSON maps contain 848 keys and 4,478 path references to 4,473 unique path strings. Dirt adds ten keys and 95 unique paths. The complete sample map therefore names 858 keys and 4,573 path references to 4,568 unique path strings. Uzu wavetables contributes the five repeated references. The separate [Tidal alias map](https://strudel.b-cdn.net/tidal-drum-machines-alias.json) has 66 key/value mappings. It is not a sample bank. Its raw response was 1,772 bytes with SHA-256 2de712d34fa998ab7a9bc0811175dfe8f77334ba5b5a1708b2c119c873c8797e.

All sample paths in the six maps matched the corresponding upstream Git trees listed below after applying the eight VCSL prefix corrections. All 95 inline Dirt paths matched the Dirt-Samples tree. This validates path presence at those commits. It does not prove that a CDN-served payload has the same bytes as the corresponding repository object.

| Family | Effective source base | Upstream commit observed on 2026-10-07 |
| --- | --- | --- |
| Piano | raw.githubusercontent.com/felixroos/dough-samples/main/piano/ | [9eacfc86ec4393e68a463ff52b01c19cfaa77f38](https://github.com/felixroos/dough-samples/tree/9eacfc86ec4393e68a463ff52b01c19cfaa77f38) |
| VCSL | raw.githubusercontent.com/sgossner/VCSL/master/ | [c1ea7bcc3c7309650ab0da9d15c9cd1fbc4a4c7e](https://github.com/sgossner/VCSL/tree/c1ea7bcc3c7309650ab0da9d15c9cd1fbc4a4c7e) |
| Tidal drum machines | raw.githubusercontent.com/ritchse/tidal-drum-machines/main/machines/ | [6577395a4d05031728ced2ec3e5637fa89d8be48](https://github.com/geikha/tidal-drum-machines/tree/6577395a4d05031728ced2ec3e5637fa89d8be48) |
| Uzu drumkit | raw.githubusercontent.com/tidalcycles/uzu-drumkit/main/ | [2f3e05c70ab4d73ad053a1467adec89bd27377a0](https://github.com/tidalcycles/uzu-drumkit/tree/2f3e05c70ab4d73ad053a1467adec89bd27377a0) |
| Uzu wavetables | raw.githubusercontent.com/tidalcycles/uzu-wavetables/main/ | [3432ce3f35746356728f9bea3fea4b76624f98cd](https://github.com/tidalcycles/uzu-wavetables/tree/3432ce3f35746356728f9bea3fea4b76624f98cd) |
| Mridangam | raw.githubusercontent.com/yaxu/mrid/main/ | [5ba409cabb2893e6e8a52a15a2812c35585cdadb](https://github.com/yaxu/mrid/tree/5ba409cabb2893e6e8a52a15a2812c35585cdadb) |
| Dirt | strudel.b-cdn.net/Dirt-Samples/ | [c74fc80f8db8038f6a33648ffef5ac00a07ad402](https://github.com/tidalcycles/Dirt-Samples/tree/c74fc80f8db8038f6a33648ffef5ac00a07ad402) |

At this capture the Piano, Uzu, Mridangam, and Tidal alias JSON bytes matched the vendored public JSON files. VCSL and Tidal CDN bodies include _base. After removing that property, their public keys, values, and order match the vendored maps. The live maps retain the same listed paths while changing the asset base. Optional families may remain absent from the default package; the required mappings still need local immutable maps and payloads for offline use.

## Rights and provenance

| Family | Source evidence | Exact remaining evidence |
| --- | --- | --- |
| Piano, 29 MP3 files | The pinned [dough-samples README](https://github.com/felixroos/dough-samples/blob/9eacfc86ec4393e68a463ff52b01c19cfaa77f38/README.md) identifies Alexander Holm and CC BY 3.0 for Salamander. It links to the [Salamander archive record](https://archive.org/details/SalamanderGrandPianoV3). | Pin the effective map and all payload hashes, byte sizes, and attribution data in the bundle. |
| VCSL, 1,908 files | The pinned [VCSL README](https://github.com/sgossner/VCSL/blob/c1ea7bcc3c7309650ab0da9d15c9cd1fbc4a4c7e/README.md) states CC0 use for software and media. The pinned [LICENSE](https://github.com/sgossner/VCSL/blob/c1ea7bcc3c7309650ab0da9d15c9cd1fbc4a4c7e/LICENSE) contains CC0 1.0. | Apply the eight path-prefix fixes below without changing the public key or variant order. Pin all mapped payloads and their hashes and sizes. |
| Tidal drum machines, 2,348 files | The [pinned repository tree](https://github.com/geikha/tidal-drum-machines/tree/6577395a4d05031728ced2ec3e5637fa89d8be48) contains the 2,348 mapped paths and no license, copyright, or notice files. Its [README](https://github.com/geikha/tidal-drum-machines/blob/6577395a4d05031728ced2ec3e5637fa89d8be48/README.md) gives setup instructions but no license statement. The CDN map's old ritchse base resolves through the repository transfer to the current geikha repository. | No redistribution grant or per-recording license was found. This family is optional for the default M2 package; any later inclusion requires source-backed distribution terms and applicable attribution. |
| Uzu drumkit, 41 files | The exact source commit has one notice, the [root Unlicense](https://github.com/tidalcycles/uzu-drumkit/blob/2f3e05c70ab4d73ad053a1467adec89bd27377a0/LICENSE). It calls the contents "free and unencumbered software" and dedicates "any and all copyright interest in the software." The complete [README](https://github.com/tidalcycles/uzu-drumkit/blob/2f3e05c70ab4d73ad053a1467adec89bd27377a0/README.md) credits Mot4i, Switch Angel, and joint Switch Angel/Ludens contributors. | The repository tree contains no file-level exception or other license. The root Unlicense is broad, but its wording does not name WAV recordings or explain how third-party contributions enter the dedication. This family is optional for the default package; retain the notice and contributor credits if later included under source-backed terms. |
| Uzu wavetables, 16 unique files | The pinned [README](https://github.com/tidalcycles/uzu-wavetables/blob/3432ce3f35746356728f9bea3fea4b76624f98cd/readme.md) credits Glossing for the five wt_digital files and Adventure Kid for the eleven wt_vgame files. The wt_digital directory contains its own [Unlicense](https://github.com/tidalcycles/uzu-wavetables/blob/3432ce3f35746356728f9bea3fea4b76624f98cd/wt_digital/LICENSE). Every wt_vgame map file has an exact Git blob match in the [AKWF-FREE tree at commit 8de90bf94376670947369e69de0af6b9fbd19286](https://github.com/KristofferKarlAxelEkstrand/AKWF-FREE/tree/8de90bf94376670947369e69de0af6b9fbd19286), whose [LICENSE.md](https://github.com/KristofferKarlAxelEkstrand/AKWF-FREE/blob/8de90bf94376670947369e69de0af6b9fbd19286/LICENSE.md) states CC0 1.0. | Keep both source credits and the matching source paths. Pin all 16 payloads and record their byte hashes and sizes. Wavetable rendering remains outside M2. |
| Mridangam, 131 files | The source [creator README at commit 5ba409cabb2893e6e8a52a15a2812c35585cdadb](https://github.com/yaxu/mrid/blob/5ba409cabb2893e6e8a52a15a2812c35585cdadb/README.md) names Arthur Carabott and performer Harishankar V Menon, then says "creative commons attribution share-alike license" without a version. The pinned [dough-samples README](https://github.com/felixroos/dough-samples/blob/9eacfc86ec4393e68a463ff52b01c19cfaa77f38/README.md) cites CC BY-SA 4.0 for the curated Mridangam pack. | The creator repository does not specify the version. This family is optional for the default package; any later inclusion requires creator-side version evidence and applicable attribution. |

### Exact mapped files with open evidence

These are the canonical profile's exact path sources for the open rows above; their hashes and source commits are recorded in the inventory tables. They identify the affected files without treating a map entry, repository host, or successful download as a redistribution grant.

| Family | Exact mapped file set | Open evidence |
| --- | --- | --- |
| Optional Tidal drum machines | All 2,348 paths in the pinned [`tidal-drum-machines.json`](../vendor/strudel/website/public/tidal-drum-machines.json), rooted at the source commit above. | No distribution notice was found. Omission is allowed for the default package; later inclusion requires source-backed rights and any applicable attribution. |
| Optional Dirt-Samples | 74 paths in the inline [`prebake.mjs` profile](../vendor/strudel/website/src/repl/prebake.mjs): `casio/` (3), `crow/` (4), `east/` (9), `insect/` (3), `jazz/` (8), `metal/` (10), `numbers/` (9), `space/` (18), and `wind/` (10). | No matching notice was found. Omission is allowed for the default package; the exact relative filenames remain in the pinned profile. |
| Required Dirt-Samples `num` | `num/00.wav` through `num/20.wav` (21 mapped paths) in the same inline profile. | The crosswalk below binds every mapped WAV to the notice's source filename and Freesound ID. The pinned folder notice identifies tim.kahn and Attribution 4.0 for each source recording. Per-file size and SHA-256 are in the linked result manifest. Retain the notice and attribution if packaged. |
| Optional Uzu drumkit | All 41 paths in the pinned [`uzu-drumkit.json`](../vendor/strudel/website/public/uzu-drumkit.json), rooted at the source commit above. | Contributor scope remains unclear. Omission is allowed for the default package; retain the exact path set and notice for any future re-evaluation. |
| Optional Mridangam | All 131 paths in the pinned [`mridangam.json`](../vendor/strudel/website/public/mridangam.json), rooted at the source commit above. | The creator's CC BY-SA version remains unspecified. Omission is allowed for the default package. |

### Dirt `num` path-to-source crosswalk

The pinned [Dirt `num` notice](https://github.com/tidalcycles/Dirt-Samples/blob/c74fc80f8db8038f6a33648ffef5ac00a07ad402/num/_readme_and_license.txt) lists each original filename, Freesound ID, tim.kahn credit, and Attribution 4.0 license. The [Freesound pack](https://freesound.org/people/tim.kahn/packs/4372/) is titled “Numbers 0-20”. I matched each of the 21 pinned Dirt WAVs against all 26 notice-listed previews after decoding both sides to mono 22.05 kHz and computing maximum normalized sliding cross-correlation. Each expected recording was the unique top match: top scores ranged from 0.9506 to 0.9973, while the next-best candidate for each path ranged from 0.4302 to 0.7681. The [verification script](../build/m2/execution/verify-dirt-num-crosswalk.py) recreates the check without saving preview media; its [per-file results](../build/m2/execution/num-crosswalk-results.tsv) record the source IDs, correlation scores, payload sizes, and SHA-256 hashes. This resolves the source-name/ID crosswalk; it does not replace the notice or its attribution requirements.

| Dirt path | Notice source filename | Freesound sound ID |
| --- | --- | ---: |
| `num/00.wav` | `67738__timkahn__0.wav.wav` | [67738](https://freesound.org/s/67738/) |
| `num/01.wav` | `67739__timkahn__1.wav.wav` | [67739](https://freesound.org/s/67739/) |
| `num/02.wav` | `67750__timkahn__2.wav.wav` | [67750](https://freesound.org/s/67750/) |
| `num/03.wav` | `67752__timkahn__3.wav.wav` | [67752](https://freesound.org/s/67752/) |
| `num/04.wav` | `67753__timkahn__4.wav.wav` | [67753](https://freesound.org/s/67753/) |
| `num/05.wav` | `67754__timkahn__5.wav.wav` | [67754](https://freesound.org/s/67754/) |
| `num/06.wav` | `67755__timkahn__6.wav.wav` | [67755](https://freesound.org/s/67755/) |
| `num/07.wav` | `67756__timkahn__7.wav.wav` | [67756](https://freesound.org/s/67756/) |
| `num/08.wav` | `67757__timkahn__8.wav.wav` | [67757](https://freesound.org/s/67757/) |
| `num/09.wav` | `67758__timkahn__9.wav.wav` | [67758](https://freesound.org/s/67758/) |
| `num/10.wav` | `67740__timkahn__10.wav.wav` | [67740](https://freesound.org/s/67740/) |
| `num/11.wav` | `67741__timkahn__11.wav.wav` | [67741](https://freesound.org/s/67741/) |
| `num/12.wav` | `67742__timkahn__12.wav.wav` | [67742](https://freesound.org/s/67742/) |
| `num/13.wav` | `67743__timkahn__13.wav.wav` | [67743](https://freesound.org/s/67743/) |
| `num/14.wav` | `67744__timkahn__14.wav.wav` | [67744](https://freesound.org/s/67744/) |
| `num/15.wav` | `67745__timkahn__15.wav.wav` | [67745](https://freesound.org/s/67745/) |
| `num/16.wav` | `67746__timkahn__16.wav.wav` | [67746](https://freesound.org/s/67746/) |
| `num/17.wav` | `67747__timkahn__17.wav.wav` | [67747](https://freesound.org/s/67747/) |
| `num/18.wav` | `67748__timkahn__18.wav.wav` | [67748](https://freesound.org/s/67748/) |
| `num/19.wav` | `67749__timkahn__19.wav.wav` | [67749](https://freesound.org/s/67749/) |
| `num/20.wav` | `67751__timkahn__20.wav.wav` | [67751](https://freesound.org/s/67751/) |

The Dirt repository also has notices under bass1, bass2, bass3, and tabla2. None of those folders is in the canonical profile. Issue [#20](https://github.com/tidalcycles/Dirt-Samples/issues/20) proposes metadata fields for license and copyright per sample. Its example is a proposal, not a grant.

### Uzu drumkit contributor review

The upstream map has 16 keys and 41 distinct files. The mapped filenames include ten mot4i names, 28 Switch Angel names, and three names without a contributor label. Five of the Switch Angel names also include Ludens. The README says Mot4i supplied analog-processed samples, Switch Angel supplied synthesized processed drums, and Switch Angel and Ludens recorded the miscellaneous samples.

The Uzu README links Mot4i's Garden source. The Garden README at the exact [T01 commit](https://github.com/mot4i/garden/blob/e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13/README.md) permits use, sharing, and adaptation with credit. A comparison of the ten mapped Uzu mot4i Git blob IDs against every blob in that Garden commit found no exact match. That rules out byte-identical files in this comparison. It does not rule out processed derivatives. The repository sources do not identify which Garden file, if any, corresponds to each Uzu recording.

No per-file exception to the root Unlicense appears in the exact Uzu tree. The remaining evidence question is whether the root dedication covers each contributor-provided recording and the three unattributed filenames. The source files do not answer that question. This is an evidence gap, not a finding that an exception exists.

## VCSL path corrections

The live VCSL JSON retains eight tom_mallet entries without the leading Membranophones/ directory. Each corrected URL in the existing record returned HTTP 200. The entries remain in source variant order and keep the tom_mallet key. The corrected payload SHA-256 values are:

| Corrected relative path | Bytes | SHA-256 |
| --- | ---: | --- |
| Membranophones/Struck%20Membranophones/Tom%201/Mallet/TomH_HitM_v2_rr1_Mid.wav | 444,968 | 8bb344fbbc163e4a028551b4e9a12ff899e36c01d7d3f8c1ab30646078796497 |
| Membranophones/Struck%20Membranophones/Tom%201/Mallet/TomH_HitM_v2_rr2_Mid.wav | 462,680 | fb76f451133cfdc9f66ca6e45cf705be2c5e66191f0cc66c973a720f1418bb0f |
| Membranophones/Struck%20Membranophones/Tom%201/Mallet/TomH_HitM_v3_rr1_Mid.wav | 497,412 | f39c17ddb76504dcab90d0d14bbf2b722eda87eb533401a662a3ef454b76bea0 |
| Membranophones/Struck%20Membranophones/Tom%201/Mallet/TomH_HitM_v3_rr2_Mid.wav | 460,900 | 835e8c61672c0ab87afab3c65de5c50f168fbebeac4013e2e919d4d7a1f4d360 |
| Membranophones/Struck%20Membranophones/Tom%201/Mallet/TomH_HitM_v4_rr1_Mid.wav | 462,416 | a57ac74e93079d72c0cde41ac97391db757a450a167e85f115b7248a726c9b02 |
| Membranophones/Struck%20Membranophones/Tom%201/Mallet/TomH_HitM_v4_rr2_Mid.wav | 493,220 | 9264c223229aeb76b73302d3e6be15e147e6a346f0260556d9a9615b8c52ea0c |
| Membranophones/Struck%20Membranophones/Tom%201/Mallet/TomH_RollM_v1_rr1_Mid.wav | 2,005,448 | 7269f47fdd359a39a32d845fd39b4571a0c04f166c031d8a7edc79a21452f0bf |
| Membranophones/Struck%20Membranophones/Tom%201/Mallet/TomH_RollM_v2_rr1_Mid.wav | 1,446,552 | af079a1666e2292a65cb15f6f01b8c178f42468df41455b1b11a7de38101b0e3 |

These hashes identify the corrected CDN responses in the existing record. The live VCSL map's _base points to raw GitHub. The source-tree comparison also confirmed the eight corrected relative paths at VCSL commit c1ea7bcc3c7309650ab0da9d15c9cd1fbc4a4c7e. Packaging must preserve one chosen payload base and verify the packaged bytes against their manifest.

## Optional audit follow-up

1. Keep the Tidal, 74 Dirt, Uzu drumkit, and Mridangam source issues recorded as optional rows; do not include these payloads in the default package. If later included, first obtain source-backed distribution terms and attribution.
2. Retain the `num` pack's CC BY 4.0 notice and tim.kahn credit in the audit. Its 21 payloads are optional for the default package; their crosswalk does not mean they are installed.
3. Keep the effective maps, aliases, and missing-payload sets for all audited families documented. Per-file package hashes and notices are required only for payloads actually shipped; full website-profile completeness and size are optional follow-up work.
4. Verify every sample presented by the app against the installed packaged/imported catalog. A live CDN map or successful URL is not offline evidence.

The [M2 implementation plan](M2-Implementation-plan.md) keeps soundfonts in M4. This census excludes that separate row.

## Reproducing the live JSON census

This PowerShell block uses Node.js to fetch the six JSON maps into memory. It hashes each raw response and counts keys, path references, and unique path strings. It writes no files. A later run may see different hashes or counts if the CDN changes. The inline Dirt count comes from the ten arrays in prebake.mjs.

~~~powershell
$script = @'
import { createHash } from 'node:crypto';

const maps = [
  ['piano', 'https://strudel.b-cdn.net/piano.json'],
  ['vcsl', 'https://strudel.b-cdn.net/vcsl.json'],
  ['tidal', 'https://strudel.b-cdn.net/tidal-drum-machines.json'],
  ['uzu_drumkit', 'https://strudel.b-cdn.net/uzu-drumkit.json'],
  ['uzu_wavetables', 'https://strudel.b-cdn.net/uzu-wavetables.json'],
  ['mridangam', 'https://strudel.b-cdn.net/mridangam.json'],
];

function collectPaths(value) {
  if (typeof value === 'string') return [value];
  if (Array.isArray(value)) return value.flatMap(collectPaths);
  if (value && typeof value === 'object') {
    return Object.entries(value)
      .filter(([key]) => key !== '_base')
      .flatMap(([, child]) => collectPaths(child));
  }
  return [];
}

for (const [name, url] of maps) {
  const response = await fetch(url);
  if (!response.ok) throw new Error(name + ': HTTP ' + response.status);
  const bytes = Buffer.from(await response.arrayBuffer());
  const map = JSON.parse(bytes.toString('utf8'));
  const paths = collectPaths(map);
  const result = {
    name,
    keys: Object.keys(map).filter((key) => key !== '_base').length,
    pathRefs: paths.length,
    uniquePaths: new Set(paths).size,
    bytes: bytes.length,
    sha256: createHash('sha256').update(bytes).digest('hex'),
    sourceBase: map._base ?? '(caller base)',
  };
  console.log(JSON.stringify(result));
}
'@
node --input-type=module -e $script
if ($LASTEXITCODE -ne 0) { throw "Live map census failed with exit code $LASTEXITCODE" }
~~~

## Principles applied

- model-the-domain kept map keys, path references, unique paths, alias pairs, source identities, and license statements as separate fields. This avoided counting alias metadata as audio.
- prove-it-works drove direct checks of CDN map bytes, all map paths against source commit trees, and the eight corrected VCSL responses. Repository names alone were not treated as proof that a URL or payload exists.
- sequence-verifiable-units set the audit order: identify the loaded profile, fingerprint the maps, check paths at source commits, then review notices. That exposed the mutable _base values before any asset-coverage claim.
- build-the-lever produced the in-document PowerShell census block so a reviewer can refresh the live JSON counts and hashes.
