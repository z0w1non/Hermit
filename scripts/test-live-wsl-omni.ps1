[CmdletBinding()]
param([int]$TimeoutSeconds = 900, [switch]$ProbeOperations, [switch]$Dll, [switch]$NaturalHaru,
    [ValidateSet('image', 'image-formats', 'tts', 'tts-voices', 'controls', 'run', 'video-list', 'depth', 'depth-outputs', 'depth-da3', 'video', 'video-trained', 'video-output', 'audio', 'audio-native', 'audio-formats', 'audio-opus-overlay', 'segment', 'segment-native', 'segment-tracker', 'segment-variants', 'segment-video-single', 'edit', 'edit-trained', 'pi0', 'pi0-native', 'pi0-trained', 'video-input', 'video-input-trained', 'haru', 'haru-native', 'bodies-route', 'bodies')][string]$Task = 'image')
$ErrorActionPreference = 'Stop'
if ($NaturalHaru -and ($Task -ne 'haru-native' -or !$Dll -or !$ProbeOperations))
{ throw 'NaturalHaru requires haru-native, Dll and ProbeOperations.' }
if ($Task -eq 'video-output' -and !$Dll) { throw 'Video output probe requires -Dll.' }
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$model = Join-Path $runtime 'models/omni-sdxl-converted'
if ($Task -eq 'bodies-route') { $model = Join-Path $runtime 'models/omni-sdxl-converted' }
if ($Task -eq 'bodies') { $model = Join-Path $runtime 'models/sam3d-body' }
if ($Task -in @('tts', 'tts-voices')) { $model = Join-Path $runtime 'models/transformers/qwen3-tts-customvoice' }
if ($Task -in @('depth', 'depth-outputs')) { $model = Join-Path $runtime 'models/video-depth-small' }
if ($Task -eq 'depth-da3') { $model = Join-Path $runtime 'models/da3-small' }
if ($Task -eq 'video') { $model = Join-Path $runtime 'models/transformers/tiny-wan-fixture' }
if ($Task -in @('video-trained', 'video-output')) { $model = Join-Path $runtime 'models/transformers/wan21-t2v-1.3b' }
if ($Task -in @('audio', 'audio-native', 'audio-formats', 'audio-opus-overlay')) { $model = Join-Path $runtime 'models/transformers/tiny-audio-fixture' }
if ($Task -in @('segment', 'segment-native', 'segment-tracker', 'segment-variants', 'segment-video-single')) { $model = Join-Path $runtime 'models/transformers/tiny-sam3-fixture' }
if ($Task -in @('segment', 'segment-native')) { $model = Join-Path $runtime 'models/transformers/tiny-sam3-legacy-fixture' }
if ($Task -eq 'segment-video-single')
{
    $ffmpeg = (Get-Command ffmpeg.exe -ErrorAction Stop).Source
    $singleVideo = Join-Path $runtime 'fixtures/sam3-single-frame.mp4'
    & $ffmpeg -hide_banner -loglevel error -y -i (Join-Path $runtime 'fixtures/depth-input.mp4') -frames:v 1 -an -c:v libx264 -pix_fmt yuv420p -movflags +faststart $singleVideo
    if ($LASTEXITCODE) { throw 'Could not create one-frame segmentation input.' }
    $env:HERMIT_LIVE_SEGMENT_VIDEO = $singleVideo.Replace('\', '/')
}
if ($Task -eq 'edit') { $model = Join-Path $runtime 'models/transformers/tiny-image-edit-fixture' }
if ($Task -eq 'edit-trained') { $model = Join-Path $runtime 'models/transformers/flux-klein-4b' }
if ($Task -in @('pi0', 'pi0-native')) { $model = Join-Path $runtime 'models/transformers/pi0-random-fixture' }
if ($Task -eq 'pi0-trained') { $model = Join-Path $runtime 'models/transformers/pi0-base' }
if ($Task -eq 'video-input') { $model = Join-Path $runtime 'models/transformers/tiny-qwen-omni-fixture' }
if ($Task -eq 'video-input-trained') { $model = Join-Path $runtime 'models/transformers/qwen2_5_omni_3b' }
if ($Task -eq 'haru') { $model = Join-Path $runtime 'models/transformers/haru-4b' }
if ($Task -eq 'haru-native') { $model = Join-Path $runtime 'models/transformers/haru-4b' }
$verifiedGroup = switch ($Task) {
    'bodies' { 'sam3d-body' }
    'tts' { 'vllm-tts' }
    'tts-voices' { 'vllm-tts' }
    'depth' { 'vllm-depth' }
    'depth-outputs' { 'vllm-depth' }
    'depth-da3' { 'da3' }
    'video-trained' { 'vllm-video' }
    'video-output' { 'vllm-video' }
    'edit-trained' { 'flux-klein' }
    'pi0-trained' { 'pi0-trained' }
    'video-input-trained' { 'qwen-omni' }
    'haru' { 'haru' }
    'haru-native' { 'haru' }
}
if ($verifiedGroup) {
    & (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -VerifyGroup $verifiedGroup | Out-Null
}
$hermit = Join-Path $root 'build-network/hermit.exe'
if (!(Test-Path -LiteralPath $model) -or !(Test-Path -LiteralPath $hermit)) { throw 'Omni model or Hermit build missing.' }
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
try { $port = $listener.LocalEndpoint.Port } finally { $listener.Stop() }
$linuxRoot = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
$pidFile = "/tmp/hermit-vllm-$port.pid"
$info = [Diagnostics.ProcessStartInfo]::new('wsl.exe')
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
$relativeModel = [IO.Path]::GetRelativePath($root, $model).Replace('\', '/')
$serverModel = "$linuxRoot/$relativeModel"
foreach ($arg in @('-d', 'Hermit-vLLM', '-u', 'root', '--', 'bash', "$linuxRoot/scripts/run-live-vllm-omni.sh", "$port", $serverModel, $pidFile, $Task)) { $info.ArgumentList.Add($arg) }
$server = [Diagnostics.Process]::Start($info)
$stdout = $server.StandardOutput.ReadToEndAsync()
$stderr = $server.StandardError.ReadToEndAsync()
$oldPath = $env:PATH
$oldSegmentVideo = $env:HERMIT_LIVE_SEGMENT_VIDEO
try
{
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $ready = $false
    while ([DateTime]::UtcNow -lt $deadline -and !$server.HasExited)
    {
        try { $null = Invoke-RestMethod "http://127.0.0.1:$port/health" -TimeoutSec 3; $ready = $true; break }
        catch { Start-Sleep 2 }
    }
    if (!$ready)
    {
        if ($server.HasExited)
        {
            $diagnostic = $stderr.GetAwaiter().GetResult() + $stdout.GetAwaiter().GetResult()
            $cleanDiagnostic = [regex]::Replace($diagnostic, '\x1B\[[0-9;]*[A-Za-z]', '')
            $types = [regex]::Matches($cleanDiagnostic, '\b[A-Za-z]+(?:Error|Exception)\b') | ForEach-Object Value | Sort-Object -Unique
            $missingModules = [regex]::Matches($cleanDiagnostic, "No module named '([A-Za-z_][A-Za-z_0-9.]*)'") | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique
            $typeCategories = [regex]::Matches($cleanDiagnostic, "TypeError: ([A-Za-z_][A-Za-z_0-9.]*\(\) (?:got an unexpected keyword argument|missing [0-9]+ required positional argument))") | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique
            $typeCategories += @('cannot be converted to','not supported','unexpected keyword argument','required positional argument','NoneType','not callable','unsupported operand','dtype','float','int') | Where-Object { $cleanDiagnostic -match ('TypeError: [^\r\n]*' + [regex]::Escape($_)) }
            $typeSites = [regex]::Matches($cleanDiagnostic, '(?s)File "[^"\r\n]*[/\\]([A-Za-z_0-9]+\.py)", line (\d+), in ([A-Za-z_][A-Za-z_0-9]*)[^\r\n]*\r?\n[^\r\n]*\r?\nTypeError:') | ForEach-Object { "$($_.Groups[1].Value):$($_.Groups[2].Value):$($_.Groups[3].Value)" } | Sort-Object -Unique
            $markers = @('CUDA out of memory','No available memory','Engine core initialization failed','No module named','ImportError','AttributeError','KeyError','FileNotFoundError','size mismatch','not supported','not registered','timeout','failed to start','max_model_len','max_num_batched_tokens','must be divisible','GPU memory') | Where-Object { $cleanDiagnostic -match [regex]::Escape($_) }
            $weightShapes = [regex]::Matches($cleanDiagnostic, '(?:Attempted to load weight[^\r\n]*|size mismatch[^\r\n]*|AssertionError: (?:torch\.Size|\[)[\[\]()0-9, .]+)') | ForEach-Object Value | Select-Object -Unique -Last 4
            Write-Output "Weight shape diagnostics $($weightShapes -join ' / ')"
            $sites = [regex]::Matches($cleanDiagnostic, 'File "[^"\r\n]*[/\\]([A-Za-z_0-9]+\.py)", line (\d+), in ([A-Za-z_][A-Za-z_0-9]*)') | ForEach-Object { "$($_.Groups[1].Value):$($_.Groups[2].Value):$($_.Groups[3].Value)" } | Select-Object -Unique -Last 8
            $innerSites = [regex]::Matches($cleanDiagnostic, 'File "[^"\r\n]*[/\\]([A-Za-z_0-9]+\.py)", line (\d+), in ([A-Za-z_][A-Za-z_0-9]*)') | ForEach-Object { "$($_.Groups[1].Value):$($_.Groups[2].Value):$($_.Groups[3].Value)" } | Where-Object { $_ -match 'haru|vibevoice|runtime|model_loader|gpu_model_runner|config|sampling' } | Select-Object -Unique -Last 25
            throw "Omni exited before readiness (exit $($server.ExitCode); categories $($types -join ', '); missing modules $($missingModules -join ', '); type categories $($typeCategories -join ', '); inner sites $($innerSites -join ', '); markers $($markers -join ', '); sites $($sites -join ', '))."
        }
        throw 'Omni readiness timed out.'
    }
    $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
    if ($ProbeOperations)
    {
        $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
        $group = 'vllm-omni'
        $evidenceGroup = $null
        if ($Task -eq 'tts') { $group = 'vllm-omni-tts' }
        if ($Task -eq 'image-formats') { $group = 'vllm-omni-image-formats'; $evidenceGroup = $group }
        if ($Task -eq 'controls') { $group = 'vllm-omni-controls' }
        if ($Task -eq 'run') { $group = 'vllm-omni-run' }
        if ($Task -eq 'video-list') { $group = 'vllm-omni-video-list' }
        if ($Task -eq 'depth') { $group = 'vllm-omni-depth' }
        if ($Task -eq 'depth-outputs') { $group = 'vllm-omni-depth-outputs'; $evidenceGroup = $group }
        if ($Task -eq 'depth-da3') { $group = 'vllm-omni-depth-da3'; $evidenceGroup = $group }
        if ($Task -eq 'video') { $group = 'vllm-omni-video' }
        if ($Task -eq 'video-trained') { $group = 'vllm-omni-video'; $evidenceGroup = 'vllm-omni-video-trained' }
        if ($Task -eq 'audio') { $group = 'vllm-omni-audio' }
        if ($Task -eq 'audio-native') { $group = 'vllm-omni-audio'; $evidenceGroup = 'vllm-omni-audio-native' }
        if ($Task -eq 'audio-formats') { $group = 'vllm-omni-audio-formats'; $evidenceGroup = $group }
        if ($Task -eq 'audio-opus-overlay') { $group = 'vllm-omni-audio-opus-overlay'; $evidenceGroup = $group }
        if ($Task -eq 'segment') { $group = 'vllm-omni-segment' }
        if ($Task -eq 'segment-native') { $group = 'vllm-omni-segment'; $evidenceGroup = 'vllm-omni-segment-native' }
        if ($Task -eq 'segment-tracker') { $group = 'vllm-omni-segment-tracker'; $evidenceGroup = $group }
        if ($Task -eq 'segment-variants') { $group = 'vllm-omni-segment-variants'; $evidenceGroup = $group }
        if ($Task -eq 'segment-video-single') { $group = 'vllm-omni-segment-video-single'; $evidenceGroup = $group }
        if ($Task -eq 'edit') { $group = 'vllm-omni-edit' }
        if ($Task -eq 'edit-trained') { $group = 'vllm-omni-edit'; $evidenceGroup = 'vllm-omni-edit-trained' }
        if ($Task -eq 'pi0') { $group = 'vllm-omni-pi0' }
        if ($Task -eq 'pi0-native') { $group = 'vllm-omni-pi0-native' }
        if ($Task -eq 'pi0-trained') { $group = 'vllm-omni-pi0-trained'; $evidenceGroup = $group }
        if ($Task -eq 'video-input') { $group = 'vllm-omni-video-input' }
        if ($Task -eq 'video-input-trained') { $group = 'vllm-omni-video-input-trained' }
        if ($Task -eq 'haru') { $group = 'vllm-omni-haru' }
        if ($Task -eq 'haru-native') { $group = 'vllm-omni-haru'; $evidenceGroup = 'vllm-omni-haru-native' }
        if ($Task -eq 'bodies-route') { $group = 'vllm-omni-bodies-route' }
        if ($Task -eq 'bodies') { $group = 'vllm-omni-bodies' }
        if (!$evidenceGroup) { $evidenceGroup = $group }
        if ($Dll)
        {
            if ($Task -notin @('segment-tracker', 'segment-variants', 'segment-video-single', 'depth-da3', 'bodies', 'video', 'video-trained', 'video-output', 'edit', 'edit-trained', 'image-formats', 'audio', 'audio-opus-overlay', 'tts', 'tts-voices', 'controls', 'run', 'pi0-trained', 'video-input-trained', 'haru', 'haru-native')) { throw 'DLL probe is unavailable for this task.' }
            $group = "dll-live-$group"
            if ($Task -in @('video', 'video-trained')) { $group = 'dll-live-vllm-omni-video-lifecycle' }
            $evidenceGroup = $group
            if ($Task -eq 'video-trained') { $evidenceGroup = 'vllm-omni-video-trained-dll' }
            if ($Task -in @('edit', 'edit-trained')) { $group = 'dll-live-vllm-omni-edit'; $evidenceGroup = $group }
            if ($Task -eq 'audio') { $group = 'dll-live-vllm-omni-audio'; $evidenceGroup = $group }
            if ($Task -eq 'tts') { $group = 'dll-live-vllm-omni-tts'; $evidenceGroup = 'vllm-omni-tts-dll' }
            if ($Task -eq 'tts-voices') { $group = 'dll-live-vllm-omni-voices'; $evidenceGroup = 'vllm-omni-voices-dll' }
            if ($Task -eq 'controls') { $group = 'dll-live-vllm-omni-controls'; $evidenceGroup = 'vllm-omni-controls-dll' }
            if ($Task -eq 'run') { $group = 'dll-live-vllm-omni-run'; $evidenceGroup = 'vllm-omni-run-dll' }
            if ($Task -eq 'pi0-trained') { $group = 'dll-live-vllm-omni-pi0'; $evidenceGroup = 'vllm-omni-pi0-trained-dll' }
            if ($Task -eq 'video-input-trained') { $group = 'dll-live-vllm-omni-video-input'; $evidenceGroup = 'vllm-omni-video-input-dll' }
            if ($Task -eq 'video-output') { $group = 'dll-live-vllm-omni-video-output'; $evidenceGroup = 'vllm-omni-video-output-dll' }
            if ($Task -eq 'haru') { $group = 'dll-live-vllm-omni-duplex'; $evidenceGroup = 'vllm-omni-duplex-dll' }
            if ($Task -eq 'haru-native') { $group = 'dll-live-vllm-omni-duplex'; $evidenceGroup = 'vllm-omni-haru-native-dll' }
            if ($NaturalHaru) { $group = 'dll-live-vllm-omni-haru-natural'; $evidenceGroup = 'vllm-omni-haru-natural-dll' }
            if ($Task -eq 'edit-trained') { $evidenceGroup = 'vllm-omni-edit-trained-dll' }
        }
        & $python (Join-Path $PSScriptRoot 'probe-live-operations.py') vllm "$port" $hermit (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime "evidence/$evidenceGroup-operations.json") --group $group
        if ($LASTEXITCODE)
        {
            $null = & wsl.exe -d Hermit-vLLM -u root -- bash "$linuxRoot/scripts/stop-live-vllm.sh" $pidFile
            $null = $server.WaitForExit(15000)
            if ($server.HasExited)
            {
                $diagnostic = $stderr.GetAwaiter().GetResult() + $stdout.GetAwaiter().GetResult()
                $types = [regex]::Matches($diagnostic, '\b[A-Za-z]+(?:Error|Exception)\b') | ForEach-Object Value | Sort-Object -Unique
                $markers = @('UnknownCodecError','libx264','Permission denied','Invalid argument','CUDA out of memory','No such file','mask_video','IndexError','ValueError','shape','size mismatch','must match','invalid for input','expected','Expected','mat1 and mat2','not divisible','out of bounds') | Where-Object { $diagnostic -match [regex]::Escape($_) }
                $sites = [regex]::Matches($diagnostic, 'File "[^"\r\n]*[/\\]([A-Za-z_0-9]+\.py)", line (\d+), in ([A-Za-z_][A-Za-z_0-9]*)') | ForEach-Object { "$($_.Groups[1].Value):$($_.Groups[2].Value):$($_.Groups[3].Value)" } | Select-Object -Unique -Last 10
                Write-Output "Omni error categories $($types -join ', ') markers $($markers -join ', ') sites $($sites -join ', ')"
                $shapes = [regex]::Matches($diagnostic, '(?:shape|size|input of size|sizes of tensors must match except in dimension)\s*[=:]?\s*[\[\(\d, x\]\)]+') | ForEach-Object Value | Sort-Object -Unique | Select-Object -Last 8
                Write-Output "Tensor dimensions $($shapes -join ' / ')"
                $shapeErrors = [regex]::Matches($diagnostic, '(?:shape ''[\[\](), 0-9-]+'' is invalid for input of size [0-9]+|Sizes of tensors must match except in dimension [0-9]+\. Expected size [0-9]+ but got size [0-9]+[^\r\n]*)') | ForEach-Object Value | Select-Object -Unique -Last 4
                Write-Output "Shape errors $($shapeErrors -join ' / ')"
                $rankErrors = [regex]::Matches($diagnostic, '(?:Tensors must have same number of dimensions: got [0-9]+ and [0-9]+|zero-dimensional tensor.*?cannot be concatenated|Dimension out of range[^\r\n]*|Sizes of tensors must match[^\r\n]*|mat1 and mat2 shapes cannot be multiplied[^\r\n]*)') | ForEach-Object Value | Select-Object -Unique -Last 4
                Write-Output "Tensor errors $($rankErrors -join ' / ')"
                $runtimeErrors = [regex]::Matches($diagnostic, '(?m)RuntimeError: (?:Tensors must|Sizes of tensors|The size of tensor|mat1 and mat2|shape|invalid|Dimension out of range|zero-dimensional tensor)[^\r\n]*') | ForEach-Object Value | Sort-Object -Unique | Select-Object -Last 4
                Write-Output "Runtime tensor errors $($runtimeErrors -join ' / ')"
            }
            throw 'Omni probes failed.'
        }
    }
}
finally
{
    $env:PATH = $oldPath
    $env:HERMIT_LIVE_SEGMENT_VIDEO = $oldSegmentVideo
    & wsl.exe -d Hermit-vLLM -u root -- bash "$linuxRoot/scripts/stop-live-vllm.sh" $pidFile | Out-Null
    if (!$server.WaitForExit(15000)) { $server.Kill($true); $server.WaitForExit() }
    $server.Dispose()
}
