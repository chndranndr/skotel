# Gates: compatibility matrix CSV defect

Scope: Add a behavior-based regression for CSV row width/field alignment, then correct the shared validation and quote the two malformed rows without changing IDs or requirements.

- [x] G1: Reconstructed the pre-fix quoting defects: `ASSET-VCSL` and `ASSET-MRIDANGAM` each parse as 21 fields; the old `Import-Csv` path shifts VCSL milestone/owner and accepts the malformed row.
  CHECK: `powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/check-compatibility-matrix-width.ps1 -MatrixPath build/m2/execution/matrix-baseline-malformed.csv`
  EXPECT: Nonzero exit; both malformed asset rows report 21 fields and VCSL alignment fails.
  EVIDENCE: `build/m2/execution/csv-baseline-red.txt` (exit 1; both 21-field rows rejected)

- [x] G2: The corrected matrix is valid, all data rows have exactly 19 columns, and all asset rows retain their IDs, scope decision, milestone, and owner under the 8 October user-directed availability policy.
  CHECK: `powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/check-compatibility-matrix-width.ps1`
  EXPECT: `PASS compatibility matrix width regression`; VCSL and Mridangam remain M2-owned by `native/audio + asset licensing`.
  EVIDENCE: Parent rerun passed; the eight optional canonical-profile asset families remain `excluded`/M2, Garden remains `in`/M2, and soundfonts remain `in`/M4.

- [x] G3: The shared checker rejects malformed row widths and accepts the corrected full matrix.
  CHECK: `powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/check-compatibility-matrix.ps1 -ReportPath build/m2/execution/matrix-validation.json`
  EXPECT: `"valid":true`
  EVIDENCE: 1,353 rows; unique IDs; 554 line-numbered source rows and locators; 10 source files; zero violations.
