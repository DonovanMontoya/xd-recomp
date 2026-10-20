#!/usr/bin/env python3
"""Read the C++ launcher version without requiring game inputs or a build."""
from pathlib import Path
import re


def settings_version(root=Path(__file__).resolve().parents[1]):
    text = (root / 'frontend/version.hpp').read_text()
    versions = re.findall(r'\bSettingsVersion\[\]\s*=\s*"(\d+\.\d+\.\d+)"\s*;', text)
    if len(versions) != 1:
        raise ValueError('Expected exactly one semantic SettingsVersion in frontend/version.hpp')
    return versions[0]


if __name__ == '__main__':
    print(settings_version())
