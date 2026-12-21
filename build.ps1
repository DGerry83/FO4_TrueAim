$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
Push-Location $PSScriptRoot
try {
    $f4seCommit = 'ea143b59b14346d941f5efe42d97769cac83fa38'
    $f4seRoot = Join-Path $PSScriptRoot 'vendor/f4se-v0.6.23'
    $f4seFiles = @(
        @{ RelativePath = 'f4se/PluginAPI.h'; Sha256 = '3f84da49ded09234a0b20991ebdac365f8490f57720b16d91f17c1c203a540d2' },
        @{ RelativePath = 'f4se/GameThreads.h'; Sha256 = 'd55a8e71ee85e5774882d1e7313a007d68eca3672673adcf3c84d11ab17e2895' },
        @{ RelativePath = 'f4se_common/f4se_version.h'; Sha256 = '559548c4cac02e0d8b02b61bc0d64c55251e9c5ee441da16aedae0491e6e730e' }
    )
    foreach ($file in $f4seFiles) {
        $destination = Join-Path $f4seRoot $file.RelativePath
        if (-not (Test-Path -LiteralPath $destination)) {
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
            Invoke-WebRequest -Uri "https://raw.githubusercontent.com/ianpatt/f4se/$f4seCommit/$($file.RelativePath)" -OutFile $destination
        }
        $actualHash = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($actualHash -ne $file.Sha256) {
            throw "F4SE header hash mismatch: $($file.RelativePath)"
        }
    }

    $msbuildCommand = Get-Command MSBuild.exe -ErrorAction SilentlyContinue
    $msbuild = if ($msbuildCommand) {
        $msbuildCommand.Source
    } else {
        'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
    }
    if (-not (Test-Path -LiteralPath $msbuild)) {
        throw "MSBuild not found: $msbuild"
    }

    & $msbuild (Join-Path $PSScriptRoot 'TrueAim.vcxproj') /m /p:Configuration=Release /p:Platform=x64

    $dll = Join-Path $PSScriptRoot 'dist/F4SE/Plugins/TrueAim.dll'
    $pdb = Join-Path $PSScriptRoot 'dist/F4SE/Plugins/TrueAim.pdb'
    if (-not (Test-Path -LiteralPath $dll)) { throw "DLL missing: $dll" }
    if (-not (Test-Path -LiteralPath $pdb)) { throw "PDB missing: $pdb" }

    $llvmCommand = Get-Command llvm-readobj.exe -ErrorAction SilentlyContinue
    $llvm = if ($llvmCommand) { $llvmCommand.Source } else { 'C:\Program Files\LLVM\bin\llvm-readobj.exe' }
    if (-not (Test-Path -LiteralPath $llvm)) { throw "llvm-readobj not found: $llvm" }
    & $llvm --coff-exports $dll
    Get-FileHash -LiteralPath $dll -Algorithm SHA256
} finally {
    Pop-Location
}
