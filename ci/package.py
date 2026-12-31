#!/usr/bin/env python3
"""Packs a build into the release's files (ci/build.sh runs it):

    python3 -I ci/package.py --src <checkout> --build <cmake build dir> --out <out dir>

Writes into <out dir>:
- MECoopLoader.asi, MECoopMod.dll: the two files a player installs (the launcher downloads them one by one);
- me-coop-<version>.zip: the same two files in the game folder's layout (Game/ME1/Binaries/Win64/...), with README.txt,
  SHA256SUMS.txt (the installed files), LICENSE.md, THIRD-PARTY-NOTICES.txt and CONTRIBUTORS; entries sorted, one fixed time
  (1980-01-01, the earliest a zip holds), fixed permissions, so the zip is byte-identical in every rebuild;
- manifest.json: the release as the Mellow Fellows launcher reads it (schema 1: version, the supported game build, the ASI
  loader, every installed file with its path, size and SHA-256, the notes);
- SHA256SUMS: every file above;
- build-inputs.txt: what the build was made with (the image's pins and packages, the commit, the version);
- symbols/: the PDBs (not release files).

Only the binaries and the zip depend on nothing but the source tree and the version, so builds of the same tree compare equal
wherever they run. manifest.json also names the commit and the release date (the CHANGELOG.md section's), and build-inputs.txt
the commit.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
# The public repository: named in the zip's README and the manifest. A constant, so a build doesn't depend on where it runs.
REPOSITORY = 'Mellow-Fellows/me-coop'
GAME = 'Game/ME1/Binaries/Win64'
INSTALLED = {'MECoopLoader.asi': f'{GAME}/ASI/MECoopLoader.asi', 'MECoopMod.dll': f'{GAME}/MECoop/modules/MECoopMod.dll'}
LOGS = [f'{GAME}/MECoop', f'{GAME}/Logs/bink2w64_proxy.log']
ZIP_TIME = (1980, 1, 1, 0, 0, 0)
SEMVER = re.compile(r'(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(-[0-9A-Za-z-]+(\.[0-9A-Za-z-]+)*)?')


def die(message):
    sys.exit(f'ci/package.py: {message}')


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def pins():
    values = dict(re.findall(r'^([A-Z0-9_]+)=(\S+)$', open(os.path.join(HERE, 'pins.env')).read(), re.M))
    for name in ('STOCK_BINK_SHA256', 'PROXY_VERSION', 'PROXY_SHA256', 'PROXY_URL'):
        if name not in values:
            die(f'{name} missing in ci/pins.env')
    return values


def supported_builds(src):
    """asi/le1/mod/net.cpp's kSupportedBuilds: (exe SHA-256, version) per game build the mod runs on."""
    text = open(os.path.join(src, 'asi/le1/mod/net.cpp')).read()
    block = re.search(r'kSupportedBuilds\[\] = \{(.*?)\n\};', text, re.S)
    builds = re.findall(r'\{"([0-9a-f]{64})", game_build::Version\((\d+(?:, \d+){3})\), "', block.group(1)) if block else []
    entries = re.findall(r'\{"[0-9a-f]{64}"', block.group(1)) if block else []
    if len(builds) != len(entries):
        die(f'kSupportedBuilds: {len(entries)} entries, {len(builds)} read as {{"<exe sha256>", game_build::Version(<a, b, c, d>), "…"}}')
    if len(builds) != 1:
        die(f'kSupportedBuilds lists {len(builds)} game builds, ci/pins.env one stock bink2w64.dll: map each build to its own')
    return [(exe, version.replace(', ', '.')) for exe, version in builds]


def changelog(src, version):
    """The CHANGELOG.md section of this version: (date, text), or (None, None) when there is none (a dev build)."""
    path = os.path.join(src, 'CHANGELOG.md')
    if not os.path.exists(path):
        return None, None
    m = re.search(rf'^## {re.escape(version)}(?: \((\d{{4}}-\d{{2}}-\d{{2}})\))?[^\n]*\n(.*?)(?=^## |\Z)',
                  open(path).read(), re.M | re.S)
    return (m.group(1), m.group(2).strip()) if m else (None, None)


def zip_entry(z, name, data):
    info = zipfile.ZipInfo(name, ZIP_TIME)
    info.compress_type = zipfile.ZIP_DEFLATED
    info.create_system = 3
    info.external_attr = 0o100644 << 16
    z.writestr(info, data, compresslevel=9)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--src', required=True)
    ap.add_argument('--build', required=True)
    ap.add_argument('--out', required=True)
    a = ap.parse_args()

    version = open(os.path.join(a.build, 'version.txt')).read().strip()
    if not SEMVER.fullmatch(version):
        die(f'no usable version in {a.build}/version.txt: {version!r}')
    commit = subprocess.run(['git', '-C', a.src, 'rev-parse', 'HEAD'], check=True, capture_output=True,
                            text=True).stdout.strip()
    p = pins()
    os.makedirs(a.out)

    installed = {}
    for name, path in INSTALLED.items():
        data = open(os.path.join(a.build, 'asi', 'le1', name), 'rb').read()
        if data[:2] != b'MZ':
            die(f'{name} is not a Windows binary')
        installed[path] = data
        open(os.path.join(a.out, name), 'wb').write(data)

    readme = open(os.path.join(HERE, 'README-player.txt')).read()
    for key, value in {'VERSION': version, 'SOURCE': f'https://github.com/{REPOSITORY}',
                       'PROXY_VERSION': p['PROXY_VERSION'], 'PROXY_SHA256': p['PROXY_SHA256'],
                       'PROXY_URL': p['PROXY_URL']}.items():
        readme = readme.replace(f'@{key}@', value)
    if re.search(r'@[A-Z_]+@', readme):
        die('unfilled placeholder in ci/README-player.txt')
    sums = ''.join(f'{sha256(d)}  {path}\n' for path, d in sorted(installed.items()))
    entries = {'README.txt': readme.replace('\n', '\r\n').encode(), 'SHA256SUMS.txt': sums.encode()}
    for name in ('LICENSE.md', 'THIRD-PARTY-NOTICES.txt', 'CONTRIBUTORS'):
        entries[name] = open(os.path.join(a.src, name), 'rb').read()
    entries.update(installed)
    zip_name = f'me-coop-{version}.zip'
    with zipfile.ZipFile(os.path.join(a.out, zip_name), 'w') as z:
        for name in sorted(entries):
            zip_entry(z, name, entries[name])

    released, notes = changelog(a.src, version)
    if released is None:
        released = subprocess.run(['git', '-C', a.src, 'show', '-s', '--format=%cs', 'HEAD'], check=True,
                                  capture_output=True, text=True).stdout.strip()
        notes = f'Development build {version} of {commit}.'
    exe, game_version = supported_builds(a.src)[0]
    manifest = {
        'schema': 1, 'mod': 'me-coop', 'version': version,
        'channel': 'test' if '-' in version else 'stable', 'released': released,
        'commit': commit, 'source': f'https://github.com/{REPOSITORY}/tree/{commit}',
        'license': 'LicenseRef-MellowFellows-Noncommercial-1.0',
        'game': {'id': 'me-le', 'part': 'ME1'},
        'builds': [{'version': game_version, 'files': [
            {'path': f'{GAME}/MassEffect1.exe', 'sha256': exe},
            {'path': f'{GAME}/bink2w64.dll', 'sha256': p['STOCK_BINK_SHA256']}]}],
        'loader': {'name': 'LEBinkProxy', 'version': p['PROXY_VERSION'], 'path': f'{GAME}/bink2w64.dll',
                   'original': f'{GAME}/bink2w64_original.dll', 'sha256': p['PROXY_SHA256'], 'url': p['PROXY_URL']},
        'files': [{'path': path, 'sha256': sha256(d), 'size': len(d), 'url': os.path.basename(path)}
                  for path, d in sorted(installed.items())],
        'notes': notes + '\n',
        'logs': LOGS,
    }
    with open(os.path.join(a.out, 'manifest.json'), 'w') as f:
        json.dump(manifest, f, indent=2)
        f.write('\n')

    inputs = open('/opt/build/inputs.txt').read() if os.path.exists('/opt/build/inputs.txt') else 'image unknown\n'
    with open(os.path.join(a.out, 'build-inputs.txt'), 'w') as f:
        f.write(f'# What ME-Coop {version} was built with: ci/Dockerfile at the commit pins all of it.\n'
                f'commit {commit}\nversion {version}\n{inputs}')

    names = sorted(n for n in os.listdir(a.out) if os.path.isfile(os.path.join(a.out, n)))
    with open(os.path.join(a.out, 'SHA256SUMS'), 'w') as f:
        for n in names:
            f.write(f'{sha256(open(os.path.join(a.out, n), "rb").read())}  {n}\n')

    os.makedirs(os.path.join(a.out, 'symbols'))
    for pdb in ('MECoopLoader.pdb', 'MECoopMod.pdb'):
        shutil.copyfile(os.path.join(a.build, 'asi', 'le1', pdb), os.path.join(a.out, 'symbols', pdb))


if __name__ == '__main__':
    main()
