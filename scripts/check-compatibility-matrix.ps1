[CmdletBinding()]
param(
    [string]$MatrixPath,
    [string]$ReportPath
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($MatrixPath)) {
    $MatrixPath = Join-Path $PSScriptRoot '..\docs\COMPATIBILITY-MATRIX.csv'
}
if ([string]::IsNullOrWhiteSpace($ReportPath)) {
    $ReportPath = Join-Path $PSScriptRoot '..\build\m1\compatibility-matrix-validation.json'
}
$root = Split-Path -Parent $PSScriptRoot
$matrix = (Resolve-Path -LiteralPath $MatrixPath).Path
$expectedColumnCount = 19
$widthIssues = @()
Add-Type -AssemblyName Microsoft.VisualBasic
$parser = [Microsoft.VisualBasic.FileIO.TextFieldParser]::new($matrix)
$parser.TextFieldType = [Microsoft.VisualBasic.FileIO.FieldType]::Delimited
$parser.SetDelimiters(',')
$parser.HasFieldsEnclosedInQuotes = $true
$rawRecords = [System.Collections.Generic.List[object]]::new()
while (-not $parser.EndOfData) {
    $rawRecords.Add($parser.ReadFields())
}
$parser.Close()

if ($rawRecords.Count -eq 0) {
    $widthIssues += [pscustomobject]@{ row = 1; id = ''; field = 'csv_width'; message = 'CSV is empty' }
} else {
    $header = $rawRecords[0]
    if ($header.Count -ne $expectedColumnCount) {
        $widthIssues += [pscustomobject]@{ row = 1; id = ''; field = 'csv_width'; message = "expected $expectedColumnCount fields in header, found $($header.Count)" }
    } else {
        for ($index = 1; $index -lt $rawRecords.Count; $index++) {
            $record = $rawRecords[$index]
            if ($record.Count -ne $expectedColumnCount) {
                $recordId = if ($record.Count -gt 0) { ([string]$record[0]).Trim() } else { '' }
                $widthIssues += [pscustomobject]@{ row = $index + 1; id = $recordId; field = 'csv_width'; message = "expected $expectedColumnCount fields, found $($record.Count)" }
            }
        }
    }
}

if ($widthIssues.Count -gt 0) {
    $report = [ordered]@{
        valid = $false
        rows = [Math]::Max(0, $rawRecords.Count - 1)
        uniqueIds = $false
        lineNumberedSourceRows = 0
        lineNumberedSourceLocators = 0
        sourceFiles = 0
        blankExamplesOnExcludedRows = 0
        violations = @($widthIssues)
    }
    $reportDirectory = Split-Path -Parent $ReportPath
    if ($reportDirectory -and -not (Test-Path -LiteralPath $reportDirectory -PathType Container)) {
        New-Item -ItemType Directory -Path $reportDirectory -Force | Out-Null
    }
    $report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $ReportPath -Encoding UTF8
    Write-Output ($report | ConvertTo-Json -Depth 6 -Compress)
    exit 1
}

$rows = @(Import-Csv -LiteralPath $matrix)
$issues = @()
$seenIds = @{}
$sourceFiles = @{}
$lineCounts = @{}
$lineNumberedRows = @{}
$lineNumberedLocators = 0
$blankExcludedExamples = 0
$statusValues = @('not implemented', 'partial', 'implemented but unverified', 'verified', 'not applicable')

foreach ($field in @('id', 'scope', 'js_status', 'native_status', 'editor_status', 'source', 'example')) {
    if (-not $rows[0].PSObject.Properties.Name.Contains($field)) {
        $issues += [pscustomobject]@{ row = 1; id = ''; field = $field; message = "missing column '$field'" }
    }
}

for ($index = 0; $index -lt $rows.Count; $index++) {
    $row = $rows[$index]
    $rowNumber = $index + 2
    $id = ([string]$row.id).Trim()

    if ([string]::IsNullOrWhiteSpace($id)) {
        $issues += [pscustomobject]@{ row = $rowNumber; id = ''; field = 'id'; message = 'ID is blank' }
    } elseif ($seenIds.ContainsKey($id)) {
        $issues += [pscustomobject]@{ row = $rowNumber; id = $id; field = 'id'; message = "duplicate ID; first seen on row $($seenIds[$id])" }
    } else {
        $seenIds[$id] = $rowNumber
    }

    $scope = ([string]$row.scope).Trim()
    if (@('in', 'excluded') -notcontains $scope) {
        $issues += [pscustomobject]@{ row = $rowNumber; id = $id; field = 'scope'; message = "unrecognized scope '$scope'" }
    }

    foreach ($field in @('js_status', 'native_status', 'editor_status')) {
        $value = ([string]$row.$field).Trim()
        if ($statusValues -notcontains $value) {
            $issues += [pscustomobject]@{ row = $rowNumber; id = $id; field = $field; message = "unrecognized status '$value'" }
        }
    }

    if ([string]::IsNullOrWhiteSpace([string]$row.example)) {
        if ($scope -eq 'excluded') {
            $blankExcludedExamples++
        } else {
            $issues += [pscustomobject]@{ row = $rowNumber; id = $id; field = 'example'; message = 'blank example is only allowed on excluded rows' }
        }
    }

    foreach ($locator in (([string]$row.source) -split ';')) {
        $locator = $locator.Trim()
        if ($locator -notmatch '^(?<path>.+?):(?<lines>\d+(?:-\d+)?(?:\s*,\s*\d+(?:-\d+)?)*)\s*$') {
            continue
        }

        $relativePath = $Matches.path.Trim()
        $lineSpec = $Matches.lines
        $lineNumberedLocators++
        $lineNumberedRows[$rowNumber] = $true
        $sourceFiles[$relativePath] = $true
        $fullPath = Join-Path $root ($relativePath -replace '/', '\')

        if (-not (Test-Path -LiteralPath $fullPath -PathType Leaf)) {
            $issues += [pscustomobject]@{ row = $rowNumber; id = $id; field = 'source'; message = "source file not found: $relativePath" }
            continue
        }

        if (-not $lineCounts.ContainsKey($fullPath)) {
            try {
                $lineCounts[$fullPath] = [System.IO.File]::ReadAllLines($fullPath).Count
            } catch {
                $issues += [pscustomobject]@{ row = $rowNumber; id = $id; field = 'source'; message = "source file cannot be read: $relativePath" }
                continue
            }
        }

        foreach ($part in ($lineSpec -split ',')) {
            $bounds = $part.Trim() -split '-'
            $start = [long]$bounds[0]
            $end = $start
            if ($bounds.Count -eq 2) {
                $end = [long]$bounds[1]
            }
            if ($start -lt 1 -or $end -lt $start -or $end -gt $lineCounts[$fullPath]) {
                $issues += [pscustomobject]@{ row = $rowNumber; id = $id; field = 'source'; message = "line $($part.Trim()) does not exist in $relativePath (file has $($lineCounts[$fullPath]) lines)" }
            }
        }
    }
}

$report = [ordered]@{
    valid = ($issues.Count -eq 0)
    rows = $rows.Count
    uniqueIds = ($issues | Where-Object { $_.field -eq 'id' }).Count -eq 0
    lineNumberedSourceRows = $lineNumberedRows.Count
    lineNumberedSourceLocators = $lineNumberedLocators
    sourceFiles = $sourceFiles.Count
    blankExamplesOnExcludedRows = $blankExcludedExamples
    violations = @($issues)
}

$reportDirectory = Split-Path -Parent $ReportPath
if ($reportDirectory -and -not (Test-Path -LiteralPath $reportDirectory -PathType Container)) {
    New-Item -ItemType Directory -Path $reportDirectory -Force | Out-Null
}
$report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $ReportPath -Encoding UTF8
Write-Output ($report | ConvertTo-Json -Depth 6 -Compress)
exit ([int]($issues.Count -gt 0))
