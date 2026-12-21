# SPDX-License-Identifier: GPL-2.0-or-later
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Speech
$s = [System.Speech.Synthesis.SpeechSynthesizer]::new()
try {
    $s.SelectVoice("Microsoft Heami Desktop")
    $s.SetOutputToWaveFile("$PWD\heami.wav")
    $s.Speak("안녕하세요. 오늘은 방송을 하면서 키보드를 두드려 볼게요. 지금 제 목소리가 잘 들리시나요?")
} finally {
    $s.Dispose()
}
