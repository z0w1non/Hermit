"""Create an untrained Qwen2.5-Omni thinker for video input contract checks."""
import json
import pathlib
import shutil
import sys

import torch
from safetensors.torch import save_file
from transformers import Qwen2_5OmniThinkerConfig, Qwen2_5OmniThinkerForConditionalGeneration

source, target = map(pathlib.Path, sys.argv[1:3])
config = json.loads((source / "config.json").read_text(encoding="utf-8"))
thinker = config["thinker_config"]
text = thinker["text_config"]
text.update(hidden_size=64, intermediate_size=128, num_attention_heads=4,
            num_key_value_heads=2, num_hidden_layers=2, head_dim=16,
            rope_scaling={"type": "default", "rope_type": "default", "mrope_section": [2, 3, 3]})
vision = thinker["vision_config"]
vision.update(depth=2, embed_dim=64, hidden_size=64, out_hidden_size=64,
              intermediate_size=128, num_heads=4, fullatt_block_indexes=[0, 1])
audio = thinker["audio_config"]
audio.update(d_model=64, encoder_layers=2, encoder_attention_heads=4,
             encoder_ffn_dim=128, output_dim=64)
torch.manual_seed(0)
torch.set_num_threads(4)
model = Qwen2_5OmniThinkerForConditionalGeneration(Qwen2_5OmniThinkerConfig(**thinker))
target.mkdir(parents=True, exist_ok=True)
for name in ("added_tokens.json", "chat_template.json", "merges.txt", "preprocessor_config.json",
             "special_tokens_map.json", "tokenizer.json", "tokenizer_config.json", "vocab.json"):
    shutil.copy2(source / name, target / name)
config.update(enable_audio_output=False, enable_talker=False)
# The stage loader can consult the outer config's vocabulary while allocating
# the thinker head. Keep the unused talker vocabulary aligned for this fixture.
config["talker_config"]["vocab_size"] = text["vocab_size"]
(target / "config.json").write_text(json.dumps(config), encoding="utf-8")
def checkpoint_name(name):
    # Transformers 5 nests components under model; Omni's loader expects the
    # original Qwen checkpoint prefixes.
    if name.startswith("model.language_model."):
        return "thinker.model." + name.removeprefix("model.language_model.")
    if name.startswith(("model.visual.", "model.audio_tower.")):
        return "thinker." + name.removeprefix("model.")
    return "thinker." + name

weights = {checkpoint_name(name): value.contiguous() for name, value in model.state_dict().items()}
save_file(weights, target / "model.safetensors")
print("Untrained Qwen2.5-Omni thinker fixture saved")
