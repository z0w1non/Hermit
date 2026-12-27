import pathlib
import subprocess
import sys

if __name__ == '__main__':
    script = pathlib.Path(__file__).resolve().parent / 'prepare-live-models.py'
    subprocess.run([sys.executable, str(script), '--group', 'ollama-compact'], check=True)
