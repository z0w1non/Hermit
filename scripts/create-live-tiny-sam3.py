"""Create an untrained SAM3 detector for live segmentation contract checks."""
import pathlib
import sys
import json

import torch
from transformers import AutoTokenizer, Sam3Config, Sam3VideoConfig, Sam3VideoModel
from safetensors.torch import load_file, save_file

target, tokenizer_path = map(pathlib.Path, sys.argv[1:3])
legacy = len(sys.argv) > 3 and sys.argv[3] == "legacy"
torch.manual_seed(0)
torch.set_num_threads(4)
tokenizer = AutoTokenizer.from_pretrained(tokenizer_path, local_files_only=True)
tokenizer.model_max_length = 32
block = dict(hidden_size=32, num_layers=1, num_attention_heads=4,
             intermediate_size=64, num_queries=8, roi_size=3, num_upsampling_stages=2)
config = Sam3Config(
    vision_config={"backbone_config": {"model_type": "sam3_vit_model", "hidden_size": 32, "intermediate_size": 64,
        "num_hidden_layers": 1, "num_attention_heads": 4, "image_size": 112,
        "patch_size": 14, "window_size": 8, "global_attn_indexes": [0],
        "pretrain_image_size": 112}, "fpn_hidden_size": 32},
    text_config={"vocab_size": len(tokenizer), "hidden_size": 32, "intermediate_size": 64,
        "num_hidden_layers": 1, "num_attention_heads": 4, "max_position_embeddings": 32,
        "projection_dim": 32, "hidden_act": "gelu"},
    geometry_encoder_config=block, detr_encoder_config=block,
    detr_decoder_config=block, mask_decoder_config=block)
tracker_vision = config.vision_config.to_dict()
tracker_vision["backbone_feature_sizes"] = [[32, 32], [16, 16], [8, 8]]
tracker = dict(vision_config=tracker_vision,
    prompt_encoder_config={"hidden_size": 32, "image_size": 112, "patch_size": 14},
    mask_decoder_config={"hidden_size": 32, "mlp_dim": 64, "num_hidden_layers": 1, "num_attention_heads": 4},
    memory_attention_hidden_size=32, memory_attention_num_layers=1,
    memory_attention_feed_forward_hidden_size=64, memory_attention_rope_feat_sizes=[8, 8],
    memory_encoder_hidden_size=32, memory_encoder_output_channels=64, mask_downsampler_embed_dim=32,
    memory_fuser_num_layers=1, memory_fuser_embed_dim=32, memory_fuser_intermediate_dim=64)
if legacy:
    tracker = dict(tracker, memory_encoder_output_channels=64)
model = Sam3VideoModel(Sam3VideoConfig(detector_config=config, tracker_config=tracker))
model.save_pretrained(target, safe_serialization=True)
config_path = target / "config.json"
saved_config = json.loads(config_path.read_text())
# Transformers serializes its own tracker config and drops the Omni-specific
# feature sizes. Restore the sizes of this fixture's vision pyramid.
saved_config["tracker_config"]["vision_config"]["backbone_feature_sizes"] = [[32, 32], [16, 16], [8, 8]]
saved_config["tracker_config"]["image_size"] = 112
saved_config["tracker_config"]["memory_encoder_output_channels"] = 64 if legacy else 32
saved_config["tracker_config"]["memory_attention_rope_feat_sizes"] = [8, 8]
config_path.write_text(json.dumps(saved_config, indent=2) + "\n")
# Omni 0.34 expects the nested Transformers tracker prefix flattened.
weights_path = target / "model.safetensors"
weights = load_file(weights_path)
weights = {key.replace("tracker_model.tracker_model.", "tracker_model.", 1): value
           for key, value in weights.items()}
if not legacy:
    for key in ("tracker_model.memory_encoder.projection.weight", "tracker_model.memory_encoder.projection.bias"):
        weights[key] = weights[key][:32].contiguous()
    for key in ("tracker_model.memory_attention.layers.0.cross_attn_image.k_proj.weight",
                "tracker_model.memory_attention.layers.0.cross_attn_image.v_proj.weight"):
        weights[key] = weights[key][:, :32].contiguous()
    weights["tracker_model.memory_temporal_positional_encoding"] = weights[
        "tracker_model.memory_temporal_positional_encoding"][..., :32].contiguous()
    weights["tracker_model.occlusion_spatial_embedding_parameter"] = weights[
        "tracker_model.occlusion_spatial_embedding_parameter"][..., :32].contiguous()
    for key in ("tracker_model.temporal_positional_encoding_projection_layer.weight",
                "tracker_model.temporal_positional_encoding_projection_layer.bias"):
        weights[key] = weights[key][:32].contiguous()
# Make the synthetic detector emit candidates above the video pipeline's
# fixed detection threshold. This fixture exercises tracking and mask encoding.
for key, value in (() if legacy else weights.items()):
    if key.endswith("detr_decoder.presence_head.layer3.bias"):
        value.fill_(8)
    if key.endswith(("dot_product_scoring.query_proj.weight", "dot_product_scoring.text_proj.weight")):
        value.zero_()
    if key.endswith(("dot_product_scoring.query_proj.bias", "dot_product_scoring.text_proj.bias")):
        value.fill_(1)
save_file(weights, weights_path, metadata={"format": "pt"})
tokenizer.save_pretrained(target)
print("Untrained SAM3 fixture saved")
