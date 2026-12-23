"""Create a deterministic, untrained local LoRA fixture for the live server."""
import json
import os
import sys
from pathlib import Path

os.environ["HF_HUB_OFFLINE"] = "1"
os.environ["HF_HUB_DISABLE_TELEMETRY"] = "1"
import torch
from peft import LoraConfig, get_peft_model
from transformers import AutoModelForCausalLM

base, output = map(Path, sys.argv[1:3])
if (output / "adapter_config.json").exists():
    raise SystemExit("Adapter fixture already exists")
torch.manual_seed(42)
model = AutoModelForCausalLM.from_pretrained(str(base), torch_dtype=torch.float16, device_map="cpu")
adapter = get_peft_model(model, LoraConfig(r=8, lora_alpha=16, target_modules=["q_proj", "v_proj"], task_type="CAUSAL_LM"))
adapter.save_pretrained(str(output))
config_path = output / "adapter_config.json"
config = json.loads(config_path.read_text(encoding="utf-8"))
config["base_model_name_or_path"] = "Qwen/Qwen2.5-0.5B-Instruct"
config_path.write_text(json.dumps(config, indent=2) + "\n", encoding="utf-8")
