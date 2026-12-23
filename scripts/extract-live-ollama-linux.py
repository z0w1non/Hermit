"""Extract only the CPU runtime from the verified official Linux archive."""
import pathlib
import shutil
import sys
import tarfile

import zstandard

archive, destination = map(pathlib.Path, sys.argv[1:3])
destination.mkdir(parents=True, exist_ok=True)
with archive.open('rb') as source, zstandard.ZstdDecompressor().stream_reader(source) as stream:
    with tarfile.open(fileobj=stream, mode='r|') as tar:
        for member in tar:
            name = pathlib.PurePosixPath(member.name)
            if name.is_absolute() or '..' in name.parts:
                raise ValueError('Unsafe archive member')
            # GPU libraries are unnecessary for HTTP profiling probes.
            if not (str(name) == 'bin/ollama' or str(name).startswith('lib/ollama/libggml-cpu')):
                continue
            if not member.isfile():
                continue
            output = destination.joinpath(*name.parts)
            output.parent.mkdir(parents=True, exist_ok=True)
            with tar.extractfile(member) as data, output.open('wb') as target:
                shutil.copyfileobj(data, target)
            output.chmod(member.mode)
print('Ollama CPU runtime extracted')
