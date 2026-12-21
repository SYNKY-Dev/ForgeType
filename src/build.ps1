# SPDX-License-Identifier: GPL-2.0-or-later
# PowerShell 7, Windows x64. Run in a clean output directory.
param([string]$Out = (Join-Path $PSScriptRoot '.local/build'))
$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSVersion.Major -lt 7) { throw 'PowerShell 7 required' }
$obs = Get-Item "$env:ProgramFiles\obs-studio\bin\64bit\obs.dll"
if ($obs.VersionInfo.ProductVersion -ne '32.2.2') { throw 'Expected OBS Studio 32.2.2 x64' }
New-Item -ItemType Directory -Path $Out -Force | Out-Null
Push-Location $Out
try {
    if (Get-ChildItem -Force | Where-Object { $_.Name -notin @('rn.tar.gz','model.tar.gz','obs.tar.gz') }) {
        throw 'Choose a fresh -Out folder. Only the three verified tarballs may be present.'
    }
    function Get-VerifiedArchive($file, $url, $sha256) {
        if (!(Test-Path -LiteralPath $file)) {
            curl.exe --fail --location --proto '=https' --silent --show-error $url -o $file
            if ($LASTEXITCODE) { throw "Download failed for $file" }
        }
        if ((Get-FileHash -LiteralPath $file).Hash -ne $sha256) { throw "Unexpected digest for $file" }
    }
    Get-VerifiedArchive 'obs.tar.gz' 'https://codeload.github.com/obsproject/obs-studio/tar.gz/refs/tags/32.2.2' '35D3CD0979D65664FADA7119FDB612ECA7C34B61A1623A330CAEC74BF72626C4'
    Get-VerifiedArchive 'rn.tar.gz' 'https://codeload.github.com/xiph/rnnoise/tar.gz/refs/tags/v0.2' 'E4A17EB1493B7551F9F7781D2ACC67B8847D6ED7C4B64DB0FD62C017021AE1EC'
    Get-VerifiedArchive 'model.tar.gz' 'https://media.xiph.org/rnnoise/models/rnnoise_data-0b50c45.tar.gz' '4AC81C5C0884EC4BD5907026AAAE16209B7B76CD9D7F71AF582094A2F98F4B43'
    tar.exe -xf obs.tar.gz obs-studio-32.2.2/frontend/api/obs-frontend-api.h obs-studio-32.2.2/libobs obs-studio-32.2.2/deps/w32-pthreads obs-studio-32.2.2/COPYING
    if ($LASTEXITCODE) { throw 'OBS headers missing' }
    tar.exe -xf rn.tar.gz
    if ($LASTEXITCODE) { throw 'RNNoise source missing' }
    tar.exe -xf model.tar.gz -C rnnoise-0.2 src/rnnoise_data.c src/rnnoise_data.h
    if ($LASTEXITCODE) { throw 'RNNoise model missing' }
    $name = 'typing-privacy'
    $pkg = "package/$name"
    New-Item -ItemType Directory -Path "$pkg/bin/64bit","$pkg/data/locale","package/source" | Out-Null
    foreach ($item in @('engine.hpp','personal.hpp','voice_prior.hpp','make_voice_prior.py','detector.hpp','hybrid.hpp','presence.hpp','activity_link.hpp','activity.cpp','plugin.cpp','test.cpp','compile.cmd','obsconfig.h','build.ps1','compare.py','sample_test.py','test_purity.py','benchmark.py','speech.ps1','README.md',
                        'tap_features.hpp','tap_weights.hpp','tap_extract.cpp','tap_extract.cmd','train_taps.py',
                        'snacks.csv','holdout.csv','blind.csv','sources.csv','session_results.csv','evaluate_sessions.py','CALIBRATION.md',
                        'features.hpp','weights.hpp','extract.cpp','extract.cmd','train.py','evaluate.py',
                        'fetch.py','clips.csv','TRAINING.md','calibration.hpp','timbre.hpp','enrollment.hpp','wasapi.hpp','profile_store.hpp','timing_option.hpp','keyboard.cpp','quickstart.hpp','setup.cs','calls.cpp')) {
        Copy-Item -LiteralPath "$PSScriptRoot/$item" -Destination 'package/source'
        Copy-Item -LiteralPath "$PSScriptRoot/$item" -Destination .
    }
    foreach ($d in 'keyveil','package/source/keyveil') {
        New-Item -ItemType Directory $d | Out-Null
        foreach ($file in 'KeyVeil.h','KeyVeil.cpp','Mechanical.inc','LICENSE','sounds.md') {
            Copy-Item -LiteralPath "$PSScriptRoot/keyveil/$file" -Destination $d
        }
    }
    & .\compile.cmd
    if ($LASTEXITCODE) { throw 'Build or tests failed' }
    # Keep the optional recorder and local renderer separate from OBS installation.
    New-Item -ItemType Directory -Path 'package/source/trials','package/trials' | Out-Null
    foreach ($file in 'render.cpp','compile.cmd','compare_trials.py','record.html','README.md','extra-60.html','test-recorder.cjs') {
        Copy-Item -LiteralPath "$PSScriptRoot/trials/$file" -Destination 'package/source/trials'
    }
    & "$PSScriptRoot/trials/compile.cmd" (Get-Location).Path
    if ($LASTEXITCODE) { throw 'Trial renderer compilation failed' }
    Copy-Item -LiteralPath 'trial-render.exe','package/source/trials/compare_trials.py','package/source/trials/record.html' -Destination 'package/trials'
    $hash = (Get-FileHash "$name.dll").Hash
    $helper = 'TypeForge-Activity-0140B2.exe'
    $keyboard = 'TypeForge-Keyboard-0140B2.exe'
    $keyboardHash = (Get-FileHash -LiteralPath $keyboard).Hash
    $activity = (Get-FileHash -LiteralPath $helper).Hash
    "internal static class Integrity { public const string Sha = ""$hash""; public const string Activity = ""$activity""; public const string Keyboard = ""$keyboardHash""; }" |
        Set-Content -Encoding ascii integrity.cs
    & "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:winexe /platform:x64 /codepage:65001 /optimize+ /reference:System.Windows.Forms.dll /reference:System.Drawing.dll /resource:typing-privacy.dll,plugin /resource:TypeForge-Keyboard-0140B2.exe,keyboard /resource:TypeForge-Activity-0140B2.exe,activity /out:TypeForge-Setup-0.14.0-beta.2.exe setup.cs integrity.cs
    if ($LASTEXITCODE) { throw 'Setup compilation failed' }
    $test = Start-Process -FilePath '.\TypeForge-Setup-0.14.0-beta.2.exe' -ArgumentList '--self-test' -WindowStyle Hidden -Wait -PassThru
    if ($test.ExitCode) { throw "Setup self-test failed ($($test.ExitCode))" }
    Write-Host 'Setup extraction, repeated setup, one-time request and unknown DLL/helper guards OK'
    Copy-Item "$name.dll",$helper,$keyboard "$pkg/bin/64bit"
    Copy-Item 'TypeForge-Setup-0.14.0-beta.2.exe','TypeForge-Calls.exe',$keyboard -Destination package
    Copy-Item 'keyveil/LICENSE' 'package/KeyVeil-MIT.txt'
    Copy-Item 'keyveil/sounds.md' 'package/SOUNDS.txt'
    Get-FileHash 'TypeForge-Setup-0.14.0-beta.2.exe','TypeForge-Calls.exe',$keyboard,$helper |
        ForEach-Object { "$($_.Hash)  $(Split-Path -Leaf $_.Path)" } | Set-Content package/EXE-SHA256.txt
    "$((Get-FileHash 'package/trials/trial-render.exe').Hash)  trials/trial-render.exe" |
        Add-Content -Encoding ascii package/EXE-SHA256.txt
    Copy-Item 'obs-studio-32.2.2/COPYING' 'package/COPYING.txt'
    Copy-Item 'rnnoise-0.2/COPYING' 'package/RNNoise-LICENSE.txt'
    (Get-Content -Raw -Encoding utf8 'README.md').Replace('(TRAINING.md)', '(source/TRAINING.md)').Replace('(CALIBRATION.md)', '(source/CALIBRATION.md)') |
        Set-Content -Encoding utf8 'package/README.txt'
    Set-Content "$pkg/data/locale/ko-KR.ini" 'Name="TypeForge (베타)"'
    Set-Content "$pkg/data/locale/en-US.ini" 'Name="TypeForge (Beta)"'
    (Get-FileHash "$name.dll").Hash | Set-Content package/SHA256.txt
    Compress-Archive -Path 'package/*' -DestinationPath "TypeForge-win64-0.14.0-beta.2.zip"
    Get-FileHash "TypeForge-win64-0.14.0-beta.2.zip"
} finally {
    Pop-Location
}
