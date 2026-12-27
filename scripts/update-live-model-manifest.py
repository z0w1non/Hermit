"""Refresh the live model catalog from pinned distributor metadata.

Only metadata and small Git-tracked files are downloaded. Model weights use
the distributor's LFS SHA-256. Run explicitly when changing model revisions.
"""
import base64
import hashlib
import json
import pathlib
import urllib.parse
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS = ROOT / 'scripts'
CATALOG = {}
METADATA = {}


def read_url(url):
    with urllib.request.urlopen(url, timeout=60) as response:
        return response.read()


def add_hf(group, directory, repo, revision, names):
    key = (repo, revision)
    if key not in METADATA:
        url = f'https://huggingface.co/api/models/{repo}/revision/{revision}?blobs=true'
        info = json.loads(read_url(url))
        if info['sha'] != revision:
            raise ValueError('A full commit revision is required')
        METADATA[key] = {item['rfilename']: item for item in info['siblings']}
    for name in names:
        if name not in METADATA[key]:
            raise ValueError(f'{group}: missing distributor file {name}')
        item = METADATA[key][name]
        url = f'https://huggingface.co/{repo}/resolve/{revision}/{urllib.parse.quote(name, safe="/")}'
        digest = item.get('lfs', {}).get('sha256')
        if digest:
            evidence = 'huggingface-lfs-sha256'
            source_hash = 'sha256:' + digest
        else:
            if item['size'] > 16 * 1024 * 1024:
                raise ValueError('Unrecognized large Git object')
            data = read_url(url)
            git_hash = hashlib.sha1(f'blob {len(data)}\0'.encode() + data).hexdigest()
            if git_hash != item['blobId'] or len(data) != item['size']:
                raise ValueError('Git object mismatch')
            digest = hashlib.sha256(data).hexdigest()
            evidence = 'huggingface-git-blob-verified'
            source_hash = 'git-blob-sha1:' + item['blobId']
        alias = {
            ('fim-model', 'qwen2.5-coder-0.5b-instruct-q4_k_m.gguf'): 'qwen-coder-0.5b-q4.gguf',
            ('sd15', 'v1-5-pruned-emaonly-fp16.safetensors'): 'sd15-fp16.safetensors',
        }.get((group, name), name)
        target = f'{directory}/{alias}' if directory else alias
        CATALOG.setdefault(group, []).append(dict(path=target, url=url, sha256=digest,
                                                  size=item['size'], evidence=evidence,
                                                  source_hash=source_hash))


def pinned(group, path, url, digest, evidence):
    CATALOG.setdefault(group, []).append(dict(path=path, url=url, sha256=digest, evidence=evidence,
                                              source_hash='sha256:' + digest))


def ollama(group, repo, tag, expected):
    base = f'https://registry.ollama.ai/v2/library/{repo}'
    data = read_url(f'{base}/manifests/{tag}')
    digest = hashlib.sha256(data).hexdigest()
    if digest != expected:
        raise ValueError('Ollama tag changed; review the new manifest before updating')
    manifest = json.loads(data)
    for item in [manifest['config'], *manifest['layers']]:
        algorithm, value = item['digest'].split(':')
        if algorithm != 'sha256' or len(value) != 64:
            raise ValueError('Unexpected Ollama digest')
        CATALOG.setdefault(group, []).append(dict(
            path=f'models/ollama/blobs/sha256-{value}', url=f'{base}/blobs/sha256:{value}',
            sha256=value, size=item['size'], evidence='ollama-registry-manifest',
            source_hash=item['digest']))
    CATALOG[group].append(dict(
        path=f'models/ollama/manifests/registry.ollama.ai/library/{repo}/{tag}',
        sha256=digest, size=len(data), evidence='ollama-registry-manifest', source_hash='sha256:' + digest,
        content_base64=base64.b64encode(data).decode('ascii')))


def main():
    for args in (
        ('ollama-base', 'qwen2.5vl', '7b', '5ced39dfa4bac325dc183dd1e4febaa1c46b3ea28bce48896c8e69c1e79611cc'),
        ('ollama-compact', 'qwen3', '4b', '359d7dd4bcdab3d86b87d73ac27966f4dbb9f5efdfcc75d34a8764a09474fae7'),
        ('ollama-tools', 'qwen3', '0.6b', '7df6b6e09427a769808717c0a93cadc4ae99ed4eb8bf5ca557c90846becea435'),
        ('ollama-decision', 'tev1', '0.8b-q8_0', 'abc31fdb0bf52506cc47091145ac19c4cfb509b73a6841789324f9e32200c099'),
        ('ollama-speech', 'lfm3-audio', '2b-q4_K_M', '3327c1a067559929d03d9e6e811cc2bc50b292b295e896b10733990dc6187590'),
    ):
        ollama(*args)
    checkpoints = [('flux-klein',
      'models/transformers/flux-klein-4b',
      'black-forest-labs/FLUX.2-klein-4B',
      'e7b7dc27f91deacad38e78976d1f2b499d76a294',
      ['model_index.json',
       'scheduler/scheduler_config.json',
       'text_encoder/config.json',
       'text_encoder/generation_config.json',
       'text_encoder/model.safetensors.index.json',
       'tokenizer/added_tokens.json',
       'tokenizer/chat_template.jinja',
       'tokenizer/merges.txt',
       'tokenizer/special_tokens_map.json',
       'tokenizer/tokenizer_config.json',
       'tokenizer/vocab.json',
       'transformer/config.json',
       'vae/config.json',
       'transformer/diffusion_pytorch_model.safetensors',
       'text_encoder/model-00001-of-00002.safetensors',
       'text_encoder/model-00002-of-00002.safetensors',
       'vae/diffusion_pytorch_model.safetensors',
       'tokenizer/tokenizer.json']),
     ('vllm-video',
      'models/transformers/wan21-t2v-1.3b',
      'Wan-AI/Wan2.1-T2V-1.3B-Diffusers',
      '0fad780a534b6463e45facd96134c9f345acfa5b',
      ['model_index.json',
       'scheduler/scheduler_config.json',
       'text_encoder/config.json',
       'text_encoder/model.safetensors.index.json',
       'tokenizer/special_tokens_map.json',
       'tokenizer/tokenizer_config.json',
       'transformer/config.json',
       'transformer/diffusion_pytorch_model.safetensors.index.json',
       'vae/config.json',
       'text_encoder/model-00001-of-00005.safetensors',
       'text_encoder/model-00002-of-00005.safetensors',
       'text_encoder/model-00003-of-00005.safetensors',
       'text_encoder/model-00004-of-00005.safetensors',
       'text_encoder/model-00005-of-00005.safetensors',
       'transformer/diffusion_pytorch_model-00001-of-00002.safetensors',
       'transformer/diffusion_pytorch_model-00002-of-00002.safetensors',
       'vae/diffusion_pytorch_model.safetensors',
       'tokenizer/spiece.model',
       'tokenizer/tokenizer.json'])]
    for group, directory, repo, revision, names in checkpoints:
        add_hf(group, directory, repo, revision, names)

    groups = [
        ('base', 'models/LLM/GGUF/Text/Gemma-4/Base', 'unsloth/gemma-4-E4B-it-GGUF', 'ce152932ac27bc40bc9c727386760424d50bb456', ['gemma-4-E4B-it-Q4_K_M.gguf']),
        ('base', 'models/embeddings', 'nomic-ai/nomic-embed-text-v1.5-GGUF', '0188c9bf409793f810680a5a431e7b899c46104c', ['nomic-embed-text-v1.5.Q8_0.gguf']),
        ('base', 'models/checkpoints', 'stabilityai/stable-diffusion-xl-base-1.0', '462165984030d82259a11f4367a4eed129e94a7b', ['sd_xl_base_1.0.safetensors']),
        ('base', 'models/transformers/qwen2_5_0_5b_instruct', 'Qwen/Qwen2.5-0.5B-Instruct', '7ae557604adf67be50417f59c2c2f167def9a775', ['config.json','generation_config.json','LICENSE','merges.txt','model.safetensors','tokenizer_config.json','tokenizer.json','vocab.json']),
        ('kobold-vision', 'models/kobold-vision', 'HauhauCS/Gemma-4-E4B-Uncensored-HauhauCS-Aggressive', '45b6a334b4bcd1d7f37179df58b3b1d66a184e5d', ['Gemma-4-E4B-Uncensored-HauhauCS-Aggressive-Q8_K_P.gguf','mmproj-Gemma-4-E4B-Uncensored-HauhauCS-Aggressive-f16.gguf']),
        ('lm-studio-decision', 'models/transformers', 'turintech/d3-mini-Artemis-GGUF', 'cc963e9b74e3e3468ea93b9c6f1df3120b47666d', ['d3-mini-Artemis-Q5_K_S.gguf']),
        ('fim-model', 'models/transformers', 'Qwen/Qwen2.5-Coder-0.5B-Instruct-GGUF', 'ebb2015119c907b064c512bf053e945850b5875f', ['qwen2.5-coder-0.5b-instruct-q4_k_m.gguf']),
        ('llama-reranker', 'models/transformers', 'smarttasks/bge-reranker-v2-m3-GGUF', 'fc50d873dcd84a7be9760cfecd31f513d5ebc436', ['bge-reranker-v2-m3-Q4_K_M.gguf']),
        ('sd15', 'models/checkpoints', 'Comfy-Org/stable-diffusion-v1-5-archive', '9cfd069101959ca3828bf9c04a4419870832b74f', ['v1-5-pruned-emaonly-fp16.safetensors']),
        ('vllm-decisions', 'models/transformers/qwen3-0.6b', 'Qwen/Qwen3-0.6B', 'c1899de289a04d12100db370d81485cdf75e47ca', ['config.json','generation_config.json','merges.txt','tokenizer.json','tokenizer_config.json','vocab.json','model.safetensors']),
        ('vllm-realtime', 'models/transformers/qwen3-asr', 'Qwen/Qwen3-ASR-0.6B', '5eb144179a02acc5e5ba31e748d22b0cf3e303b0', ['chat_template.json','config.json','generation_config.json','merges.txt','preprocessor_config.json','tokenizer_config.json','vocab.json','model.safetensors']),
        ('vllm-whisper', 'models/transformers/whisper-tiny', 'openai/whisper-tiny', '169d4a4341b33bc18d8881c4b69c2e104e1cc0af', ['config.json','generation_config.json','preprocessor_config.json','tokenizer.json','tokenizer_config.json','special_tokens_map.json','vocab.json','merges.txt','normalizer.json','added_tokens.json','model.safetensors']),
        ('vllm-tts', 'models/transformers/qwen3-tts-customvoice', 'Qwen/Qwen3-TTS-12Hz-0.6B-CustomVoice', '85e237c12c027371202489a0ec509ded67b5e4b5', ['config.json','generation_config.json','merges.txt','preprocessor_config.json','tokenizer_config.json','vocab.json','speech_tokenizer/config.json','speech_tokenizer/configuration.json','speech_tokenizer/preprocessor_config.json','model.safetensors','speech_tokenizer/model.safetensors']),
        ('qwen-omni', 'models/transformers/qwen2_5_omni_3b', 'Qwen/Qwen2.5-Omni-3B', 'f75b40e3da2003cdd6e1829b1f420ca70797c34e', ['added_tokens.json','chat_template.json','config.json','generation_config.json','merges.txt','model.safetensors.index.json','preprocessor_config.json','special_tokens_map.json','spk_dict.pt','tokenizer.json','tokenizer_config.json','vocab.json', *[f'model-0000{i}-of-00003.safetensors' for i in range(1,4)]]),
        ('haru', 'models/transformers/haru-4b', 'higurashi-ai/Haru-4B', '8d6e83bcd3701a76fc27a764965665da1df7da78', ['config.json','tokenizer_config.json','tokenizer.json','model.safetensors']),
        ('da3', 'models/da3-small', 'depth-anything/DA3-SMALL', 'e08cab65ca0ec38e7826075418411ab90cab4da3', ['config.json','model.safetensors']),
        ('vllm-depth', 'models/video-depth-small', 'depth-anything/Video-Depth-Anything-Small', '256875362cff76724b920335dfb4b29dd611f66e', ['video_depth_anything_vits.pth']),
        ('llama-audio', 'models/llama-audio', 'ggml-org/Qwen3-ASR-0.6B-GGUF', 'b98bf4381df3b400b929dcaff0dc83b6dafe221b', ['Qwen3-ASR-0.6B-Q8_0.gguf','mmproj-Qwen3-ASR-0.6B-Q8_0.gguf']),
        ('llama-stream-audio', 'models/llama-stream-audio', 'LiquidAI/LFM3-Audio-2B-GGUF', '16545e15b5d3a32fb419bc7a35a5874eff7ff830', ['LFM3-Audio-2B-Q4_0.gguf','LFM3-Audio-2B-Q4_K_M.gguf','mmproj-LFM3-Audio-2B-Q4_0.gguf']),
        ('llama-stream-audio', 'models/llama-tts', 'ggml-org/Kokoro-82M-GGUF', 'ed4a98eab16351c7d803ff011e88267a5b036666', ['Kokoro-82M-F32.gguf','mmproj-Kokoro-82M-F16.gguf']),
        ('kobold-music', 'models/kobold-music', 'koboldcpp/music', 'c2fca6cf7bea16f9c91841678b509123039e5f97', ['Ace-Qwen3-Embedding-0.6B-Q8_0.gguf','acestep-5Hz-lm-0.6B-BF16.gguf','acestep-v15-sftturbo50-Q8_0.gguf','ace-vae-BF16.gguf','yue2/sheetsage2-orig.gguf']),
        ('kobold-audio', 'models/kobold-audio', 'koboldcpp/whisper', 'b1c7420e5e1d0789d29c4ce81bbf9fb56a7a2e98', ['whisper-tiny.en-q5_1.bin']),
        ('kobold-audio', 'models/kobold-audio', 'koboldcpp/tts', '1e11c4d9ae4df7c648287344e65c2b9e6f9e6ba1', ['Kokoro_no_espeak_Q4.gguf']),
        ('style-bert-voice', 'style-bert-vits2/model_assets/jvnv-F1-jp', 'litagin/style_bert_vits2_jvnv', '205830ca1d49e666ddfbf2a755f0108e9cade4dd', ['jvnv-F1-jp/config.json','jvnv-F1-jp/style_vectors.npy','jvnv-F1-jp/jvnv-F1-jp_e160_s14000.safetensors']),
        ('style-bert', 'style-bert-vits2/bert/deberta-v2-large-japanese-char-wwm', 'ku-nlp/deberta-v2-large-japanese-char-wwm', '547b0e8b044fba3f9b84d0ab9f990440bd130c8b', ['config.json','tokenizer_config.json','special_tokens_map.json','vocab.txt','pytorch_model.bin']),
        ('pi0-trained', 'models/transformers/pi0-base', 'lerobot/pi0_base', '6e245399ad403ccf02b8112b73cfdc2633068f38', ['model.safetensors','config.json','policy_preprocessor.json','policy_postprocessor.json']),
        ('sam3d-body', 'models/sam3d-body', 'jetjodh/sam-3d-body-dinov3', '1f026b2cc9076fd460243dae553cff9b0dcd199d', ['LICENSE','model_config.yaml','model.ckpt','assets/mhr_model.pt']),
    ]
    for group, directory, repo, revision, names in groups:
        if group == 'style-bert-voice':
            directory = 'style-bert-vits2/model_assets'
            group = 'style-bert'
        add_hf(group, directory, repo, revision, names)
    add_hf('kobold-vision', 'models/kobold-vision', 'Comfy-Org/Real-ESRGAN',
           'ea19b4cd14f85a5b914eee8aa7ff77bc371039a0', ['RealESRGAN_x4plus.safetensors'])
    for repo, revision, folder in (
        ('BAAI/bge-small-en-v1.5','5c38ec7c405ec4b44b94cc5a9bb96e735b38267a','bge-small-en-v1.5'),
        ('cross-encoder/ms-marco-MiniLM-L-6-v2','233902d25c440f23af6f7d6e94d2946bac0bee0a','ms-marco-MiniLM-L-6-v2'),
    ):
        add_hf('vllm-pooling', f'models/transformers/{folder}', repo, revision,
               ['config.json','tokenizer.json','tokenizer_config.json','special_tokens_map.json','vocab.txt','model.safetensors'])
    pinned('pi0-trained', 'models/transformers/pi0-base/tokenizer.model',
           'https://storage.googleapis.com/big_vision/paligemma_tokenizer.model',
           '8986bb4f423f07f8c7f70d0dbe3526fb2316056c17bae71b1ea975e77a168fc6', 'existing-distributor-pin')
    pinned('textgen-extra', 'textgen-cache/whisper/tiny.pt',
           'https://openaipublic.azureedge.net/main/whisper/models/65147644a518d12f04e32d6f3b26facc3f8dd46e5390956a9424a650c0ce22b9/tiny.pt',
           '65147644a518d12f04e32d6f3b26facc3f8dd46e5390956a9424a650c0ce22b9', 'distributor-url-sha256')
    pinned('sd-interrogate', 'sd-interrogate/CLIP/ViT-L-14.pt',
           'https://openaipublic.azureedge.net/clip/models/b8cca3fd41ae0c99ba7e8951adf17d267cdb84cd88be6f7c2e0eca1737a03836/ViT-L-14.pt',
           'b8cca3fd41ae0c99ba7e8951adf17d267cdb84cd88be6f7c2e0eca1737a03836', 'distributor-url-sha256')
    pinned('sd-interrogate', 'sd-interrogate/BLIP/model_base_caption_capfilt_large.pth',
           'https://storage.googleapis.com/sfr-vision-language-research/BLIP/models/model_base_caption_capfilt_large.pth',
           '96ac8749bd0a568c274ebe302b3a3748ab9be614c737f3d8c529697139174086', 'existing-distributor-pin')
    destination = SCRIPTS / 'live-model-manifest.json'
    destination.write_text(json.dumps({'version': 1, 'groups': CATALOG}, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
