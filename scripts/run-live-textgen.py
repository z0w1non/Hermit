"""Run portable TextGen with optional project-local API dependencies."""
import os
import io
import runpy
import sys
from pathlib import Path

runtime = Path(__file__).resolve().parent.parent / ".tools/live-backends"
extra = runtime / "textgen-extra"
image_extra = runtime / "textgen-image-extra"
if image_extra.is_dir():
    sys.path.insert(0, str(image_extra))
if extra.is_dir():
    sys.path.insert(0, str(extra))
server = Path.cwd() / "server.py"
sys.path.insert(0, str(server.parent))
sys.argv = [str(server), *sys.argv[1:]]
os.environ.setdefault("HF_HUB_OFFLINE", "1")
os.environ.setdefault("TRANSFORMERS_OFFLINE", "1")
os.environ.setdefault("XDG_CACHE_HOME", str(runtime / "textgen-cache"))
os.environ.setdefault("OPENEDAI_EMBEDDING_MODEL", str(runtime / "models/transformers/bge-small-en-v1.5"))
from pydub import AudioSegment

original_from_file = AudioSegment.from_file


def from_file_with_bytes(file, *args, **kwargs):
    # TextGen 4.9 passes uploaded bytes directly to pydub's file API.
    if isinstance(file, bytes):
        file = io.BytesIO(file)
    return original_from_file(file, *args, **kwargs)


AudioSegment.from_file = staticmethod(from_file_with_bytes)
from starlette.datastructures import FormData

# TextGen 4.9 uses getvalue on Starlette's form mapping.
if not hasattr(FormData, "getvalue"):
    FormData.getvalue = FormData.get
runpy.run_path(str(server), run_name="__main__")
