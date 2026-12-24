"""Download a public artifact using HTTP ranges and verify its SHA-256."""
import argparse
import concurrent.futures
import hashlib
import pathlib
import time
import urllib.error
import urllib.request
import urllib.parse


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("url")
    parser.add_argument("destination", type=pathlib.Path)
    parser.add_argument("sha256")
    parser.add_argument("--size", type=int)
    parser.add_argument("--sha512", action="store_true")
    args = parser.parse_args()
    headers = {"User-Agent": "Hermit-live-validation", "Accept": "application/octet-stream"}
    with urllib.request.urlopen(urllib.request.Request(args.url, headers={**headers, "Range": "bytes=0-0"}), timeout=60) as response:
        if response.status == 206:
            size = int(response.headers["Content-Range"].split("/")[1])
        elif response.status == 200 and args.size and response.headers.get("Content-Length") == "1":
            size = args.size
        else:
            raise RuntimeError("Server does not support ranges")
        download_url = response.geturl()
    args.destination.parent.mkdir(parents=True, exist_ok=True)
    chunk = 4 * 1024 * 1024

    def fetch(start):
        end = min(start + chunk, size) - 1
        part = args.destination.with_name(args.destination.name + f".part-{start}")
        if part.exists() and part.stat().st_size == end - start + 1:
            return part
        current_url = download_url
        for attempt in range(6):
            try:
                request = urllib.request.Request(current_url, headers={**headers, "Range": f"bytes={start}-{end}"})
                with urllib.request.urlopen(request, timeout=90) as response:
                    valid_range = response.status == 206 and response.headers.get("Content-Range") == f"bytes {start}-{end}/{size}"
                    valid_length = response.status == 200 and args.size and response.headers.get("Content-Length") == str(end - start + 1)
                    if not (valid_range or valid_length):
                        raise RuntimeError("Invalid range response")
                    with part.open("wb") as output:
                        while block := response.read(1024 * 1024):
                            output.write(block)
                if part.stat().st_size != end - start + 1:
                    raise OSError("Incomplete range")
                break
            except (OSError, urllib.error.URLError):
                if attempt == 5:
                    raise
                # Signed redirect URLs expire during large downloads. Resolve the
                # original public URL again and bypass cached redirects.
                separator = "&" if urllib.parse.urlsplit(args.url).query else "?"
                current_url = f"{args.url}{separator}hermit_refresh={time.time_ns()}"
                time.sleep(2 ** attempt)
        return part

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        parts = list(pool.map(fetch, range(0, size, chunk)))
    digest = hashlib.sha512() if args.sha512 else hashlib.sha256()
    with args.destination.open("wb") as output:
        for part in parts:
            with part.open("rb") as source:
                while block := source.read(1024 * 1024):
                    digest.update(block)
                    output.write(block)
    if digest.hexdigest().lower() != args.sha256.lower():
        raise RuntimeError("Artifact digest mismatch")
    for part in parts:
        part.unlink()
    print("Artifact verified")


if __name__ == "__main__":
    main()
