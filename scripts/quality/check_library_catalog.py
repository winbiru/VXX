#!/usr/bin/env python3
"""Validate the library catalog against the source or installed VPP_HOME."""
import argparse
from collections import Counter
import json
from pathlib import Path, PurePosixPath
import unicodedata


def relative_path(value):
    path = PurePosixPath(value)
    if (not value or path.is_absolute() or any(c in value for c in '\\:\t\r\n\0')
            or any(part in ('', '.', '..') for part in value.split('/'))
            or unicodedata.normalize('NFC', value) != value):
        raise ValueError(f'Invalid catalog path: {value!r}')
    return path


def check_catalog(home):
    home = Path(home).resolve(strict=True)
    catalog = json.loads((home / 'vpp-libraries.json').read_text(encoding='utf-8'))
    libraries = {}
    for item in catalog['libraries']:
        name = item['id']
        if name in libraries:
            raise ValueError(f'Duplicate library: {name}')
        libraries[name] = item
        if item['stability'] not in ('stable', 'experimental'):
            raise ValueError(f'Invalid library stability: {name}')
        root = home / relative_path(item['sourceRoot'])
        entry = root / relative_path(item['entry'])
        if not root.is_dir() or not entry.is_file() or home not in entry.resolve().parents:
            raise ValueError(f'Missing or external library entry: {name}: {entry}')
    for name, item in libraries.items():
        for dependency in item['requires']:
            if dependency not in libraries:
                raise ValueError(f'Unknown dependency: {name} -> {dependency}')
            if item['stability'] == 'stable' and libraries[dependency]['stability'] != 'stable':
                raise ValueError(f'Stable dependency on experimental library: {name} -> {dependency}')
    groups = set()
    for group in catalog['moduleGroups']:
        name = group['name']
        if name in groups:
            raise ValueError(f'Duplicate module group: {name}')
        groups.add(name)
        for library in group['libraries']:
            if library not in libraries:
                raise ValueError(f'Unknown group member: {name} -> {library}')
    counts = Counter(item['stability'] for item in libraries.values())
    print(f'LIBRARY_CATALOG=PASS libraries={len(libraries)} stable={counts["stable"]} '
          f'experimental={counts["experimental"]} groups={len(groups)}', flush=True)
    return counts


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('home', type=Path)
    check_catalog(parser.parse_args().home)
