"""Convert the official PaliGemma SentencePiece tokenizer in the vLLM venv."""
import pathlib
import sys

from transformers import GemmaTokenizer, GemmaTokenizerFast

model_dir = pathlib.Path(sys.argv[1])
tokenizer = GemmaTokenizer(vocab_file=str(model_dir / "tokenizer.model"))
tokenizer.save_pretrained(str(model_dir))
fast = GemmaTokenizerFast.from_pretrained(str(model_dir), local_files_only=True)
assert fast.encode("Move the gripper")
print("PaliGemma tokenizer converted")
