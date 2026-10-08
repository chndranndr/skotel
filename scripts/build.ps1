[CmdletBinding()]
param(
    [switch]$SkipWeb,
    [switch]$SkipHostCheck,
    [switch]$SkipApk,
    [switch]$RunInstrumentation
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$androidRoot = Join-Path $repoRoot 'android'

function Invoke-Step {
    param(
        [string]$FilePath,
        [string[]]$ArgumentList,
        [string]$Label,
        [string]$WorkingDirectory = $repoRoot
    )

    Write-Host "==> $Label"
    Push-Location -LiteralPath $WorkingDirectory
    try {
        & $FilePath @ArgumentList
        $exitCode = $LASTEXITCODE
    } finally {
        Pop-Location
    }
    if ($exitCode -ne 0) {
        throw "$Label failed with exit code $exitCode"
    }
}

function Resolve-CommandPath {
    param([string[]]$Names)
    foreach ($name in $Names) {
        $command = Get-Command $name -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($null -ne $command) {
            return $command.Source
        }
    }
    return $null
}

function Resolve-CMakePath {
    param([string]$SdkRoot)

    $vswhere = Resolve-CommandPath @('vswhere.exe', 'vswhere')
    if ($null -eq $vswhere) {
        $programFilesX86 = [Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
        if ($programFilesX86) {
            $candidate = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
            if (Test-Path -LiteralPath $candidate) {
                $vswhere = $candidate
            }
        }
    }
    if ($null -ne $vswhere) {
        $vsCMake = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.CMake.Project `
            -find 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' |
            Select-Object -First 1
        if ($null -ne $vsCMake) {
            $vsCMake = ([string]$vsCMake).Trim()
        }
        if ($null -ne $vsCMake -and (Test-Path -LiteralPath $vsCMake)) {
            return $vsCMake
        }
    }

    $fromPath = Resolve-CommandPath @('cmake.exe', 'cmake')
    if ($null -ne $fromPath) {
        return $fromPath
    }

    $sdkCMake = Get-ChildItem -LiteralPath (Join-Path $SdkRoot 'cmake') -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName 'bin\cmake.exe' } |
        Where-Object { Test-Path -LiteralPath $_ } |
        Select-Object -First 1
    if ($null -ne $sdkCMake) {
        return $sdkCMake
    }

    return $null
}

if (-not (Test-Path -LiteralPath $androidRoot)) {
    throw "Android project is missing: $androidRoot"
}

$sdkRoot = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } elseif ($env:ANDROID_SDK_ROOT) { $env:ANDROID_SDK_ROOT } else { $null }
if ([string]::IsNullOrWhiteSpace($sdkRoot) -or -not (Test-Path -LiteralPath $sdkRoot)) {
    throw 'Set ANDROID_HOME or ANDROID_SDK_ROOT to an installed Android SDK.'
}
$sdkRoot = (Resolve-Path -LiteralPath $sdkRoot).Path
$env:ANDROID_HOME = $sdkRoot
$env:ANDROID_SDK_ROOT = $sdkRoot

$jdkRoot = $env:JAVA_HOME
if ([string]::IsNullOrWhiteSpace($jdkRoot)) {
    $javaPath = Resolve-CommandPath @('java.exe', 'java')
    if ($null -ne $javaPath) {
        $jdkRoot = Split-Path (Split-Path $javaPath -Parent) -Parent
    }
}
if ([string]::IsNullOrWhiteSpace($jdkRoot) -or -not (Test-Path -LiteralPath (Join-Path $jdkRoot 'bin\java.exe'))) {
    throw 'Set JAVA_HOME to a JDK or put java.exe from a JDK on PATH.'
}
$env:JAVA_HOME = (Resolve-Path -LiteralPath $jdkRoot).Path

$localProperties = Join-Path $androidRoot 'local.properties'
$sdkProperty = $sdkRoot.Replace('\', '/')
[System.IO.File]::WriteAllText($localProperties, "sdk.dir=$sdkProperty`n", [System.Text.UTF8Encoding]::new($false))

if (-not $SkipWeb) {
    $webRoot = Join-Path $repoRoot 'web'
    if (-not (Test-Path -LiteralPath (Join-Path $webRoot 'package.json'))) {
        throw "Web package.json is missing: $webRoot"
    }
    $npm = Resolve-CommandPath @('npm.cmd', 'npm.exe', 'npm')
    if ($null -eq $npm) {
        throw 'npm was not found on PATH.'
    }
    Invoke-Step $npm @('ci') 'web npm ci' $webRoot
    Invoke-Step $npm @('run', 'build') 'web npm run build' $webRoot
    Invoke-Step $npm @('run', 'check') 'web npm run check' $webRoot
}

if (-not $SkipHostCheck) {
    $nativeRoot = Join-Path $repoRoot 'native'
    if (-not (Test-Path -LiteralPath (Join-Path $nativeRoot 'CMakeLists.txt'))) {
        throw "Native CMake project is missing: $nativeRoot"
    }
    $cmake = Resolve-CMakePath $sdkRoot
    if ($null -eq $cmake) {
        throw 'cmake.exe was not found on PATH, in the Android SDK, or through vswhere.'
    }
    $hostBuild = Join-Path $repoRoot 'build\host'
    New-Item -ItemType Directory -Force -Path $hostBuild | Out-Null
    Invoke-Step $cmake @('-S', $nativeRoot, '-B', $hostBuild, '-DCMAKE_BUILD_TYPE=Release') 'native CMake configure'
    Invoke-Step $cmake @('--build', $hostBuild, '--target', 'skotel_check', '--config', 'Release') 'native skotel_check build'
    $hostExecutables = Get-ChildItem -LiteralPath $hostBuild -Recurse -File |
        Where-Object { $_.Name -eq 'skotel_check.exe' -or $_.Name -eq 'skotel_check' }
    $hostExecutable = $hostExecutables |
        Where-Object { $_.FullName -match '[\\/]Release[\\/]' } |
        Select-Object -First 1
    if ($null -eq $hostExecutable) {
        $hostExecutable = $hostExecutables |
            Where-Object { $_.FullName -notmatch '[\\/]Debug[\\/]' } |
            Select-Object -First 1
    }
    if ($null -eq $hostExecutable) {
        throw "native skotel_check build succeeded but the executable was not found under $hostBuild"
    }
    $runtimeBundle = Join-Path $repoRoot 'web\dist\runtime.js'
    $sampleAssets = Join-Path $repoRoot 'android\app\src\main\assets'
    $proofWave = Join-Path $repoRoot 'build\proof.wav'
    if (-not (Test-Path -LiteralPath $runtimeBundle)) {
        throw "runtime bundle is missing: $runtimeBundle"
    }
    Invoke-Step $hostExecutable.FullName @($runtimeBundle, $proofWave, $sampleAssets) 'native skotel_check run'
}

if (-not $SkipApk) {
    $gradle = Join-Path $androidRoot 'gradlew.bat'
    if (-not (Test-Path -LiteralPath $gradle)) {
        throw "Gradle wrapper is missing: $gradle"
    }
    Invoke-Step $gradle @(':app:assembleDebug') 'Android assembleDebug' $androidRoot
    $apk = Join-Path $androidRoot 'app\build\outputs\apk\debug\app-debug.apk'
    if (-not (Test-Path -LiteralPath $apk)) {
        throw "assembleDebug succeeded but APK is missing: $apk"
    }
    Write-Host "APK: $apk"

    if ($RunInstrumentation) {
        $adb = Join-Path $sdkRoot 'platform-tools\adb.exe'
        if (-not (Test-Path -LiteralPath $adb)) {
            throw "ADB is missing from the configured Android SDK: $adb"
        }
        $adbOutput = @(& $adb devices 2>&1)
        $adbExitCode = $LASTEXITCODE
        if ($adbExitCode -ne 0) {
            throw "ADB preflight failed with exit code $adbExitCode."
        }
        $adbTargets = @(
            $adbOutput |
                ForEach-Object {
                    if ([string]$_ -match '^\s*(?<serial>.+?)\s+(?<state>device|offline|unauthorized|no permissions|bootloader|recovery|sideload|authorizing|connecting|unknown)\s*$') {
                        [pscustomobject]@{
                            Serial = $Matches.serial.Trim()
                            State = $Matches.state
                        }
                    }
                }
        )
        $physicalTargets = @($adbTargets | Where-Object { $_.Serial -notlike 'emulator-*' })
        if ($physicalTargets.Count -gt 0) {
            $serials = ($physicalTargets | ForEach-Object Serial) -join ', '
            throw "ADB preflight refused: physical/non-emulator target(s) detected ($serials). Disconnect them and leave exactly one emulator-* target online."
        }
        $onlineTargets = @($adbTargets | Where-Object { $_.State -eq 'device' })
        if ($onlineTargets.Count -ne 1) {
            throw "ADB preflight refused: expected exactly one online emulator target, found $($onlineTargets.Count)."
        }
        if ($onlineTargets[0].Serial -notlike 'emulator-*') {
            throw "ADB preflight refused: online target '$($onlineTargets[0].Serial)' is not an emulator-* serial."
        }
        Invoke-Step $gradle @(':app:connectedDebugAndroidTest') `
            'Android instrumentation smoke checks' $androidRoot
    }
}
