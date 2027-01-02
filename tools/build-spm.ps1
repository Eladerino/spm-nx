# One-shot Super Paper Mario build: portable tools -> pinned dependencies -> translate -> configure -> compile.
# Run from anywhere:  powershell -ExecutionPolicy Bypass -File <project>\tools\build-spm.ps1
# Everything it downloads is the pinned set WiiCompiled's own Launcher scripts fetch (llvm-mingw, CMake,
# Ninja, SDL3, Dawn and the other Dependencies/ trees); nothing else is installed. Logs: <project>\build-logs\.
[CmdletBinding()]
param(
    [int]$Jobs = 0,
    [switch]$SkipTools,
    [switch]$SkipTranslate,
    [switch]$ConfigureOnly,
    [switch]$EdgeProbe,  # a test tree only: counts every call for tools\edge-probe.py, far too slow to play or to copy a phone build from
    [switch]$Pal     # the PAL region module (R8PP01): projects\spm\pal, built in wiicompiled\pal, output Play\engine_pal.dll
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 3.0

$root = Split-Path -Parent $PSScriptRoot            # <project>\tools -> <project>
$wc = Join-Path $root 'wiicompiled'
$toolchain = Join-Path $root 'toolchain'
$logs = Join-Path $root 'build-logs'
$project = 'projects/spm/recomp.yml'
$workspace = $wc        # the translator's cwd: runtime\, generated\ and native-build\ live under it
# One Play\SuperPaperMario.exe (the loader, runtime\src\product\engine_loader.cpp) plus one engine module per disc
# region: engine_usa.dll from this build, engine_pal.dll from -Pal. The loader picks by the extracted disc's id.
$module = 'engine_usa'
$game = 'game'
if ($Pal) {
    # Mini workspace wiicompiled\pal: runtime\ = the USA runtime with PAL addresses (make_pal_runtime.py), an
    # aurora-main junction, own generated\ and native-build\. projects\spm\pal\recomp.yml sets workspace_root to it.
    $workspace = Join-Path $wc 'pal'
    $project = Join-Path $wc 'projects\spm\pal\recomp.yml'
    $module = 'engine_pal'
    $game = 'game_pal'
    [IO.Directory]::CreateDirectory($workspace) | Out-Null
    if (-not (Test-Path -LiteralPath (Join-Path $workspace 'aurora-main'))) { cmd /c mklink /J (Join-Path $workspace 'aurora-main') (Join-Path $wc 'aurora-main') | Out-Null }
}
if ($Jobs -le 0) { $Jobs = [Environment]::ProcessorCount }
[IO.Directory]::CreateDirectory($logs) | Out-Null
. (Join-Path $wc 'Launcher\NativeBuildFlags.ps1')

function Set-Status([string]$Text) {
    $line = "{0:HH:mm:ss} {1}" -f (Get-Date), $Text
    Write-Host $line
    Add-Content -LiteralPath (Join-Path $logs 'status.txt') -Value $line
}

# Runs a native tool, keeps its output in build-logs\<name>.log and stops on a non-zero exit code.
function Invoke-Step([string]$Name, [string]$Exe, [string[]]$Arguments, [string]$WorkDir) {
    $log = Join-Path $logs "$Name.log"
    Set-Status "${Name}: started"
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'            # Windows PowerShell 5.1 turns native stderr into errors
    Push-Location $WorkDir
    try { & $Exe @Arguments 2>&1 | ForEach-Object { "$_" } | Out-File -LiteralPath $log -Encoding utf8 }
    finally { Pop-Location; $ErrorActionPreference = $previous }
    $code = $LASTEXITCODE
    if ($code -ne 0) {
        Set-Status "${Name}: FAILED (exit $code), see $log"
        Get-Content -LiteralPath $log -Tail 40
        throw "$Name failed with exit code $code."
    }
    Set-Status "${Name}: ok"
}

Remove-Item -LiteralPath (Join-Path $logs 'status.txt') -ErrorAction SilentlyContinue
Set-Status "build started, project $root, $Jobs jobs"

foreach ($required in @((Join-Path $root "$game\main.dol"), $(if ($Pal) { $project } else { Join-Path $wc $project }))) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing $required" }
}

# 1. Toolchain and dependencies
if (-not $SkipTools) {
    if (-not (Test-Path -LiteralPath (Join-Path $toolchain 'llvm-mingw\bin\x86_64-w64-mingw32-clang++.exe'))) {
        Set-Status 'tools: downloading llvm-mingw, CMake and Ninja'
        & (Join-Path $wc 'Launcher\Prepare-PortableTools.ps1') -Destination $toolchain *>&1 |
            ForEach-Object { "$_" } | Out-File -LiteralPath (Join-Path $logs 'tools.log') -Encoding utf8
    }
    if (-not (Test-Path -LiteralPath (Join-Path $wc 'Dependencies\dawn_prebuilt\bin\webgpu_dawn.dll'))) {
        Set-Status 'dependencies: downloading the pinned source trees and Dawn'
        & (Join-Path $wc 'Launcher\Prepare-Dependencies.ps1') -Destination (Join-Path $wc 'Dependencies') *>&1 |
            ForEach-Object { "$_" } | Out-File -LiteralPath (Join-Path $logs 'dependencies.log') -Encoding utf8
    }
    foreach ($tool in @('llvm-mingw\bin\x86_64-w64-mingw32-clang++.exe', 'CMake\bin\cmake.exe', 'Ninja\ninja.exe')) {
        if (-not (Test-Path -LiteralPath (Join-Path $toolchain $tool))) { throw "Toolchain file missing after setup: $tool (see build-logs\tools.log)" }
    }
    if (-not (Test-Path -LiteralPath (Join-Path $wc 'Dependencies\dawn_prebuilt\bin\webgpu_dawn.dll'))) {
        throw 'Dependencies are incomplete (see build-logs\dependencies.log)'
    }
    Set-Status 'tools and dependencies ready'
}

# 2. Translate (.NET 8 runtime; the translator is already built)
if (-not $SkipTranslate) {
    if ($Pal) {
        Set-Status 'pal: making wiicompiled\pal\runtime from runtime\ (make_pal_runtime.py)'
        $py = Get-Command python -ErrorAction Stop
        & $py.Source -I (Join-Path $wc 'projects\spm\pal\tools\make_pal_runtime.py') $root *>&1 | ForEach-Object { "$_" } | Out-File -LiteralPath (Join-Path $logs 'pal-remap.log') -Encoding utf8
        if ($LASTEXITCODE -ne 0) { throw 'make_pal_runtime.py failed (see build-logs\pal-remap.log)' }
    }
    $dotnet = Get-Command dotnet -ErrorAction SilentlyContinue
    if (-not $dotnet) { throw 'dotnet was not found on PATH (the .NET 8 runtime is enough).' }
    $env:DOTNET_ROLL_FORWARD = 'Major'
    $env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'
    $translator = Join-Path $wc 'translator\src\Translator.Cli\bin\Release\net8.0\Translator.Cli.dll'
    Invoke-Step 'translate' $dotnet.Source @($translator, 'translate-recursive', '0x80006124', '--project', $project,
        '--outdir', 'generated/functions', '--output-metadata', 'generated/base_translation_output.json',
        '--production-source-bundle', 'generated/base_translation_sources.bin',
        '--no-function-files', '--prune-stale', '--threads', "$Jobs") $workspace
    Invoke-Step 'manifest' $dotnet.Source @($translator, 'emit-base-manifest', '--project', $project, '--out', 'build/base',
        '--functions-dir', 'generated/functions', '--translation-output-metadata',
        'generated/base_translation_output.json', '--region', $(if ($Pal) { 'P' } else { 'E' })) $workspace
    Invoke-Step 'data-init' $dotnet.Source @($translator, 'generate-data-init', '--project', $project) $workspace
    Invoke-Step 'shards' $dotnet.Source @($translator, 'emit-build-shards', '--project', $project,
        '--base-metadata', 'generated/base_translation_output.json', '--base-functions-dir', 'generated/functions',
        '--native-source-dir', 'runtime/src', '--out', 'generated/build_shards') $workspace
}

# Hooks for actors waiting past the 4:3 edge (SPM_WINGS, and the [actor] lines of SPM_WIDE_LOG; both off by default) and
# for Tippi's targets past a 16:9 picture's edge (on a wider picture only).
# The rest of the game doesn't need them, so a miss is reported and the build goes on.
if (-not $Pal) {
    $py = Get-Command py, python -ErrorAction SilentlyContinue | Select-Object -First 1
    foreach ($hook in @(@('stage-wings', 'SPM_WINGS will do nothing'), @('tippi-edge', "Tippi's targets stop at the 16:9 edge"))) {
        $name = $hook[0]
        $patched = $false
        if ($py) {
            $ErrorActionPreference = 'Continue'
            & $py.Source (Join-Path $root "switch\scripts\patch-$name.py") (Join-Path $workspace 'generated') *>&1 |
                ForEach-Object { "$_" } | Out-File -LiteralPath (Join-Path $logs "$name.log") -Encoding utf8
            $patched = $LASTEXITCODE -eq 0
            $ErrorActionPreference = 'Stop'
        }
        if ($patched) { Set-Status "${name}: hooked" } else { Set-Status "${name}: NOT hooked, $($hook[1]) (see build-logs\$name.log)" }
    }
}

if ($EdgeProbe) {
    $py = Get-Command py, python -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $py) { throw 'python was not found on PATH (needed for -EdgeProbe).' }
    Invoke-Step 'edge-probe' $py.Source @((Join-Path $root 'tools\patch-edge-probe.py'), (Join-Path $workspace 'generated')) $root
}

# 3. Configure and compile with the portable toolchain on a scrubbed PATH
$env:PATH = Get-MkwToolchainPath $toolchain
$bin = Join-Path $toolchain 'llvm-mingw\bin'
$build = Join-Path $workspace 'native-build'
$configure = Get-MkwNativeConfigureArguments `
    -SourceDirectory (Join-Path $workspace 'runtime') -BuildDirectory $build `
    -Ninja (Join-Path $toolchain 'Ninja\ninja.exe') `
    -CCompiler (Join-Path $bin 'x86_64-w64-mingw32-clang.exe') `
    -CxxCompiler (Join-Path $bin 'x86_64-w64-mingw32-clang++.exe') `
    -ResourceCompiler (Join-Path $bin 'x86_64-w64-mingw32-windres.exe') `
    -DependenciesDirectory (Join-Path $wc 'Dependencies') `
    -AdditionalArguments @("-DMKW_TRANSLATED_COMPILE_JOBS=$Jobs", '-DMKW_ENGINE_MODULE=ON', "-DMKW_ENGINE_MODULE_NAME=$module")
$cmake = Join-Path $toolchain 'CMake\bin\cmake.exe'
Invoke-Step 'configure' $cmake $configure $workspace
if ($ConfigureOnly) { Set-Status 'configure only: done'; exit 0 }
Invoke-Step 'compile' $cmake @('--build', $build, '--target', 'WiiCompiled', 'WiiCompiledLoader', '--parallel', "$Jobs") $workspace
Set-Status "DONE: $build\$module.dll"
# Only the copy running from Play\ locks the files we overwrite; sweeps run their own copy under autotest\ and must survive.
$playExe = [IO.Path]::GetFullPath((Join-Path $root 'Play\SuperPaperMario.exe'))
Get-Process SuperPaperMario -ErrorAction SilentlyContinue | Where-Object { $_.Path -and [IO.Path]::GetFullPath($_.Path) -ieq $playExe } | Stop-Process -Force; Start-Sleep -Seconds 1
Copy-Item -LiteralPath (Join-Path $build "$module.dll") -Destination (Join-Path $root "Play\$module.dll") -Force
Copy-Item -LiteralPath (Join-Path $build 'WiiCompiled.exe') -Destination $playExe -Force
Set-Status "copied to Play\$module.dll and Play\SuperPaperMario.exe"
if (Test-Path (Join-Path $root 'autotest\hq.txt')) {
    Start-Process powershell -WindowStyle Hidden -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'hq-shots.ps1'))
}
# Unattended test run: autotest\autorun.txt present -> start the game (its own autoexit.txt ends it) with logs.
if (Test-Path (Join-Path $root 'autotest\autorun.txt')) {
    $auto = Join-Path $root 'autotest'
    $p = Start-Process -FilePath (Join-Path $root 'Play\SuperPaperMario.exe') -WorkingDirectory (Join-Path $root 'Play') -PassThru `
        -RedirectStandardOutput (Join-Path $auto 'run.log') -RedirectStandardError (Join-Path $auto 'run.err.log')
    $p.WaitForExit(600000) | Out-Null
    if (-not $p.HasExited) { $p.Kill() }
    "autorun finished $(Get-Date -f s)" | Out-File (Join-Path $auto 'done.txt') -Encoding utf8
}
