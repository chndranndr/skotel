[CmdletBinding()]
param(
    [string]$MatrixPath,
    [string]$CheckerPath
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($MatrixPath)) {
    $MatrixPath = Join-Path $PSScriptRoot '..\docs\COMPATIBILITY-MATRIX.csv'
}
if ([string]::IsNullOrWhiteSpace($CheckerPath)) {
    $CheckerPath = Join-Path $PSScriptRoot 'check-compatibility-matrix.ps1'
}
$MatrixPath = (Resolve-Path -LiteralPath $MatrixPath).Path
$CheckerPath = (Resolve-Path -LiteralPath $CheckerPath).Path

$expectedColumnCount = 19
$expectedRows = [ordered]@{
    'ASSET-VCSL' = [ordered]@{ target_milestone = 'M2'; owner = 'native/audio + asset licensing' }
    'ASSET-MRIDANGAM' = [ordered]@{ target_milestone = 'M2'; owner = 'native/audio + asset licensing' }
}
$failures = [System.Collections.Generic.List[string]]::new()
$observations = [System.Collections.Generic.List[string]]::new()
$tempRoot = Join-Path ([System.IO.Path]::GetTempPath()) "skotel-compatibility-matrix-width-$PID"
New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null

try {
    Add-Type -AssemblyName Microsoft.VisualBasic
    $parser = [Microsoft.VisualBasic.FileIO.TextFieldParser]::new($MatrixPath)
    $parser.TextFieldType = [Microsoft.VisualBasic.FileIO.FieldType]::Delimited
    $parser.SetDelimiters(',')
    $parser.HasFieldsEnclosedInQuotes = $true
    $records = [System.Collections.Generic.List[object]]::new()
    while (-not $parser.EndOfData) {
        $records.Add($parser.ReadFields())
    }
    $parser.Close()

    if ($records.Count -eq 0) {
        $failures.Add('matrix has no CSV records')
    } else {
        $header = $records[0]
        if ($header.Count -ne $expectedColumnCount) {
            $failures.Add("matrix header has $($header.Count) fields; expected $expectedColumnCount")
        }

        $importRows = @(Import-Csv -LiteralPath $MatrixPath)
        foreach ($id in $expectedRows.Keys) {
            $raw = @($records | Where-Object { $_[0] -eq $id })[0]
            $row = @($importRows | Where-Object { $_.id -eq $id })[0]
            if ($null -eq $raw) {
                $failures.Add("missing matrix row $id")
                continue
            }
            if ($raw.Count -ne $expectedColumnCount) {
                $failures.Add("$id raw field count is $($raw.Count); expected $expectedColumnCount")
            }
            if ($null -eq $row) {
                $failures.Add("Import-Csv did not return matrix row $id")
                continue
            }

            $targetMilestone = ([string]$row.target_milestone).Trim()
            $owner = ([string]$row.owner).Trim()
            $observations.Add("$id rawFields=$($raw.Count) target_milestone='$targetMilestone' owner='$owner'")
            if ($targetMilestone -ne $expectedRows[$id].target_milestone -or $owner -ne $expectedRows[$id].owner) {
                $failures.Add("$id shifted values target_milestone='$targetMilestone' owner='$owner'; expected target_milestone='$($expectedRows[$id].target_milestone)' owner='$($expectedRows[$id].owner)'")
            }
        }
    }

    $headerLine = (Get-Content -LiteralPath $MatrixPath -TotalCount 1)
    $malformedPath = Join-Path $tempRoot 'malformed.csv'
    $validPath = Join-Path $tempRoot 'valid.csv'
    $malformedRow = 'FIXTURE-BAD,sampler,VCSL samples,,,,,s("bd"),,in,Offline sample/soundfont playback is part of the MVP.,not implemented,not implemented,not applicable,REF-FIX,,M2,native/audio + asset licensing,valid,extra'
    $validRow = 'FIXTURE-GOOD,sampler,VCSL samples,,,,,s("bd"),,in,Offline sample/soundfont playback is part of the MVP.,not implemented,not implemented,not applicable,REF-FIX,,M2,native/audio + asset licensing,valid'
    Set-Content -LiteralPath $malformedPath -Value @($headerLine, $malformedRow) -Encoding UTF8
    Set-Content -LiteralPath $validPath -Value @($headerLine, $validRow) -Encoding UTF8

    $malformedReport = Join-Path $tempRoot 'malformed.json'
    $malformedOutput = (& $CheckerPath -MatrixPath $malformedPath -ReportPath $malformedReport 2>&1 | Out-String).Trim()
    $malformedExit = [int]$LASTEXITCODE
    if ($malformedExit -eq 0) {
        $failures.Add("malformed fixture was accepted; checker output: $malformedOutput")
    }

    $validReport = Join-Path $tempRoot 'valid.json'
    $validOutput = (& $CheckerPath -MatrixPath $validPath -ReportPath $validReport 2>&1 | Out-String).Trim()
    $validExit = [int]$LASTEXITCODE
    if ($validExit -ne 0) {
        $failures.Add("valid fixture was rejected with exit $validExit; checker output: $validOutput")
    }

    $fullReport = Join-Path $tempRoot 'full.json'
    $fullOutput = (& $CheckerPath -MatrixPath $MatrixPath -ReportPath $fullReport 2>&1 | Out-String).Trim()
    $fullExit = [int]$LASTEXITCODE
    if ($fullExit -ne 0) {
        $failures.Add("full matrix was rejected with exit $fullExit; checker output: $fullOutput")
    }

    $observations | ForEach-Object { Write-Output $_ }
    Write-Output "malformed fixture checker exit=$malformedExit"
    Write-Output "valid fixture checker exit=$validExit"
    Write-Output "full matrix checker exit=$fullExit"
    if ($failures.Count -eq 0) {
        Write-Output 'PASS compatibility matrix width regression'
        exit 0
    }

    $failures | ForEach-Object { Write-Output "FAIL $_" }
    exit 1
} finally {
    if (Test-Path -LiteralPath $tempRoot -PathType Container) {
        Remove-Item -LiteralPath $tempRoot -Recurse -Force
    }
}
