"""Select one exact offline ABI profile. Reject mismatches before using native bytes."""
import hashlib
from pathlib import Path
import re


def verified_profile(data, version):
    if not __debug__:
        raise RuntimeError("ABI fixtures require Python assertions")
    text = (Path(__file__).resolve().parents[1] / 'native/src/offsets.h').read_text('utf-8')
    if version not in ('1.15.1', '1.15.3'):
        raise ValueError('unsupported ABI profile')
    index = 1 if version == '1.15.1' else 2
    text = re.sub(r'#ifndef FREIGHT_PROFILE_1153\n(.*?)#else\n(.*?)#endif',
                  lambda m: m[index], text, flags=re.S)
    text = re.sub(r'ProfileValue\((0x[0-9A-Fa-f]+|0), (0x[0-9A-Fa-f]+|0)\)',
                  lambda m: m[index], text)
    expected = re.search(r'kExpectedExeSha256\s*=\s*"([0-9a-f]{64})"', text)[1]
    if f'kGameVersion = "{version}"' not in text or hashlib.sha256(data).hexdigest() != expected:
        raise ValueError(f'unsupported executable for {version}; no native bytes executed')
    return expected, text
