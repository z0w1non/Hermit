"""Apply a narrowly scoped Haru sampling hook workaround to Omni 0.34.0.

The released MRv2 runner omits the legacy CPU sampling and output hooks
implemented by Haru. This patch affects only the isolated validation venv.
"""
import pathlib
import sys

runner = pathlib.Path(sys.prefix) / "lib" / f"python{sys.version_info.major}.{sys.version_info.minor}" / "site-packages/vllm_omni/worker_v2/omni_ar_model_runner.py"
text = runner.read_text()
marker = "        # Hermit live validation: Haru legacy sampling hooks\n"
if marker in text:
    raise SystemExit(0)
anchor = "        num_sampled, num_rejected = sampling_output.num_sampled, sampling_output.num_rejected\n"
if text.count(anchor) != 1:
    raise SystemExit("Unsupported Omni runner version")
addition = """
        # Hermit live validation: Haru legacy sampling hooks
        if type(self.model).__name__ == "HaruForConditionalGeneration":
            sampled = self.model.consume_sampled_token_ids_cpu_override(sampler_output.sampled_token_ids)
            if sampled is not None:
                multimodal_outputs = self.model.post_sample_multimodal_outputs(
                    req_ids=list(input_batch.req_ids), invalid_req_indices=[],
                    multimodal_outputs=multimodal_outputs)
"""
runner.write_text(text.replace(anchor, anchor + addition))
