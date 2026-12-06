[CmdletBinding()]
param(
    [switch]$Test,
    [switch]$CheckDeps
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = $PSScriptRoot
$buildDir = Join-Path $root 'build'
if (-not (Test-Path $buildDir)) {
    New-Item -ItemType Directory -Path $buildDir | Out-Null
}

$libs = @(
    '-lgdiplus',
    '-ldwmapi',
    '-luuid',
    '-loleacc',
    '-lole32',
    '-loleaut32',
    '-lshcore',
    '-lshell32',
    '-lshlwapi',
    '-ladvapi32',
    '-lgdi32',
    '-luser32'
)

$resOut = Join-Path $buildDir 'app.res'
$exeOut = Join-Path $buildDir 'BlobLang.exe'

Write-Host '[1/2] Compiling resources (res/app.rc -> build/app.res)...'
& windres (Join-Path $root 'res/app.rc') -O coff -o $resOut
if ($LASTEXITCODE -ne 0) {
    throw "windres failed with exit code $LASTEXITCODE"
}

$srcFiles = @(Get-ChildItem -Path (Join-Path $root 'src') -Filter '*.cpp' | Sort-Object Name | ForEach-Object { $_.FullName })
if ($srcFiles.Count -eq 0) {
    throw 'No .cpp files found in src/'
}

Write-Host "[2/2] Building build/BlobLang.exe ($($srcFiles.Count) sources)..."
$appArgs = @(
    '-std=c++20',
    '-O2',
    '-s',
    '-ffunction-sections',
    '-fdata-sections',
    '-Wl,--gc-sections',
    '-Wall',
    '-Wextra',
    '-D_WIN32_WINNT=0x0A00',
    '-DWINVER=0x0A00',
    '-DUNICODE',
    '-D_UNICODE',
    '-municode',
    '-mwindows',
    '-static',
    '-static-libgcc',
    '-static-libstdc++'
) + $srcFiles + @($resOut, '-o', $exeOut) + $libs

& g++ @appArgs
if ($LASTEXITCODE -ne 0) {
    throw "g++ build failed with exit code $LASTEXITCODE"
}

$exeInfo = Get-Item $exeOut
$sizeKb = [Math]::Round($exeInfo.Length / 1KB, 1)
Write-Host "Built $exeOut ($($exeInfo.Length) bytes / $sizeKb KB)"

if ($CheckDeps) {
    Write-Host '[CheckDeps] Inspecting imported DLLs via objdump -p...'
    $dump = & objdump -p $exeOut
    if ($LASTEXITCODE -ne 0) {
        throw "objdump failed with exit code $LASTEXITCODE"
    }
    $dlls = @($dump | Select-String -Pattern '^\s*DLL Name:\s*(\S+)' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    Write-Host ("Imported DLLs ($($dlls.Count)): " + ($dlls -join ', '))

    $forbidden = @($dlls | Where-Object {
        $_ -match '^(libstdc\+\+|libgcc|libwinpthread|msys-|cygwin)'
    })
    if ($forbidden.Count -gt 0) {
        throw ("Forbidden MSYS/MinGW runtime DLL dependencies detected: " + ($forbidden -join ', '))
    }
    Write-Host '[CheckDeps] PASS: 0 MSYS/MinGW runtime DLLs.'
}

if ($Test) {
    $testFile = Join-Path $root 'tests/unit_tests.cpp'
    if (Test-Path $testFile) {
        $testExe = Join-Path $buildDir 'unit_tests.exe'
        $libSrcs = @($srcFiles | Where-Object { [System.IO.Path]::GetFileName($_) -ne 'main.cpp' })

        Write-Host '[Test] Building build/unit_tests.exe...'
        $testArgs = @(
            '-std=c++20',
            '-O2',
            '-Wall',
            '-Wextra',
            '-D_WIN32_WINNT=0x0A00',
            '-DWINVER=0x0A00',
            '-DUNICODE',
            '-D_UNICODE',
            '-I', (Join-Path $root 'src'),
            '-static',
            '-static-libgcc',
            '-static-libstdc++',
            $testFile
        ) + $libSrcs + @('-o', $testExe) + $libs

        & g++ @testArgs
        if ($LASTEXITCODE -ne 0) {
            throw "unit_tests build failed with exit code $LASTEXITCODE"
        }

        Write-Host '[Test] Running build/unit_tests.exe...'
        & $testExe
        if ($LASTEXITCODE -ne 0) {
            throw "unit_tests failed with exit code $LASTEXITCODE"
        }
        Write-Host '[Test] PASS.'
    } else {
        Write-Host '[Test] Skipped: tests/unit_tests.cpp not found.'
    }
}
