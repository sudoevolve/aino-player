"""Cache a verified build input, using the configured HTTPS proxy."""
from hashlib import sha256
from pathlib import Path
import sys
import time
from urllib.request import urlopen

commit, expected, dest = sys.argv[1:]
url = f"https://raw.githubusercontent.com/hebijunge/musicfree-plugins/{commit}/plugins/lx.plugin.js"
for attempt in range(3):
    try:
        with urlopen(url, timeout=30) as response:
            body = response.read(8 * 1024 * 1024 + 1)
        break
    except OSError:
        if attempt == 2:
            raise
        time.sleep(2 ** attempt)
if sha256(body).hexdigest() != expected:
    sys.exit("Unexpected checksum for lx.plugin.js")
tmp = Path(dest + ".part")
tmp.write_bytes(body)
tmp.replace(dest)
