#!/usr/bin/env python3
# Builds weewx-uwn-<version>.zip next to this script for `weectl extension install` (MIT, see LICENSE).
# The ZIP is committed; run this after every change to the files below (a test compares them).
import re
import sys
import zipfile
from pathlib import Path

here = Path(__file__).resolve().parent
FILES = ['install.py', 'bin/user/uwn.py', 'README.md', 'LICENSE']


def version():
    return re.search(r"DRIVER_VERSION = '([^']+)'", (here / 'bin/user/uwn.py').read_text()).group(1)


def build(out_dir=None):
    out_dir = Path(out_dir) if out_dir else here
    out_dir.mkdir(parents=True, exist_ok=True)
    out = out_dir / ('weewx-uwn-%s.zip' % version())
    with zipfile.ZipFile(str(out), 'w', zipfile.ZIP_DEFLATED) as z:
        for name in FILES:
            info = zipfile.ZipInfo('uwn/' + name, (1980, 1, 1, 0, 0, 0))   # same bytes every time
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            z.writestr(info, (here / name).read_bytes())
    return out


if __name__ == '__main__':
    print(build(sys.argv[1] if len(sys.argv) > 1 else None))
