[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root '.tools/live-backends/fixtures'
$null = New-Item -ItemType Directory -Force -Path $directory
$file = Join-Path $directory 'speech-16k.wav'
if (Test-Path -LiteralPath $file) { return }
Add-Type -AssemblyName System.Speech
$synth = [System.Speech.Synthesis.SpeechSynthesizer]::new()
try
{
    $format = [System.Speech.AudioFormat.SpeechAudioFormatInfo]::new(16000,
        [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen,
        [System.Speech.AudioFormat.AudioChannel]::Mono)
    $synth.SetOutputToWaveFile($file, $format)
    $synth.Speak('The quick brown fox jumps over the lazy dog.')
}
finally { $synth.Dispose() }
