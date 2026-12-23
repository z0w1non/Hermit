[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$directory = Join-Path $runtime 'style-bert-vits2'
$commit = '66de777e06392c0f313600be03c43ef96658b244'
$oldCache = $env:UV_CACHE_DIR
try
{
    $env:UV_CACHE_DIR = Join-Path $runtime 'uv-cache'
    if (!(Test-Path -LiteralPath (Join-Path $directory '.git')))
    {
        & git clone https://github.com/litagin02/Style-Bert-VITS2.git $directory
        if ($LASTEXITCODE) { throw 'Clone failed.' }
        & git -C $directory checkout --detach $commit
        if ($LASTEXITCODE) { throw 'Checkout failed.' }
    }
    if ((& git -C $directory rev-parse HEAD).Trim() -ne $commit) { throw 'Unexpected revision.' }
    $venv = Join-Path $directory '.venv'
    $python = Join-Path $venv 'Scripts/python.exe'
    if (!(Test-Path -LiteralPath $python))
    {
        & uv venv --python (Join-Path $runtime 'python/cpython-3.10-local/python.exe') $venv
        if ($LASTEXITCODE) { throw 'Virtual environment creation failed.' }
    }
    & uv pip install --python $python --no-deps -e $directory
    if ($LASTEXITCODE) { throw 'Package installation failed.' }
    & uv pip install --python $python --index-url https://pypi.org/simple --extra-index-url https://download.pytorch.org/whl/cpu --index-strategy unsafe-best-match 'torch==2.1.2+cpu' cmudict cn2an g2p_en jieba loguru 'nltk<=3.8.1' num2words numba 'numpy<2' onnxruntime 'pydantic>=2' pyopenjtalk-dict pypinyin pyworld-prebuilt safetensors 'transformers==4.44.2' 'fastapi<0.116' uvicorn GPUtil psutil scipy pyyaml sentencepiece protobuf librosa soundfile accelerate
    if ($LASTEXITCODE) { throw 'Dependency installation failed.' }
    $voice = Join-Path $directory 'model_assets/jvnv-F1-jp'
    $bert = Join-Path $directory 'bert/deberta-v2-large-japanese-char-wwm'
    $null = New-Item -ItemType Directory -Force -Path $voice, $bert
    $voiceBase = 'https://huggingface.co/litagin/style_bert_vits2_jvnv/resolve/205830ca1d49e666ddfbf2a755f0108e9cade4dd/jvnv-F1-jp'
    $bertBase = 'https://huggingface.co/ku-nlp/deberta-v2-large-japanese-char-wwm/resolve/547b0e8b044fba3f9b84d0ab9f990440bd130c8b'
    foreach ($file in @('config.json', 'style_vectors.npy')) { Invoke-WebRequest "$voiceBase/$file" -OutFile (Join-Path $voice $file) }
    foreach ($file in @('config.json', 'tokenizer_config.json', 'special_tokens_map.json', 'tokenizer.json', 'vocab.txt')) { Invoke-WebRequest "$bertBase/$file" -OutFile (Join-Path $bert $file) }
    $downloader = Join-Path $PSScriptRoot 'download-ranged.py'
    & $python $downloader "$voiceBase/jvnv-F1-jp_e160_s14000.safetensors" (Join-Path $voice 'jvnv-F1-jp_e160_s14000.safetensors') 'a90fa6c9444d9235c9ec4db99daf7c5c6a21cc26ca141b4c48455d66a3257d01'
    if ($LASTEXITCODE) { throw 'Voice download failed.' }
    & $python $downloader "$bertBase/pytorch_model.bin" (Join-Path $bert 'pytorch_model.bin') 'bf0dab8ad87bd7c22e85ec71e04f2240804fda6d33196157d6b5923af6ea1201'
    if ($LASTEXITCODE) { throw 'BERT download failed.' }
    Write-Output 'Style-Bert-VITS2 CPU environment ready.'
}
finally { $env:UV_CACHE_DIR = $oldCache }
