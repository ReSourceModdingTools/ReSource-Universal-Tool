"""Text encodings and token hashes of language files, shared by every localization reader and writer.
Format data: formats/profiles/formats/localization.json."""

from __future__ import annotations

import json
from pathlib import Path

FORMAT = json.loads((Path(__file__).resolve().parents[1] / 'profiles/formats/localization.json').read_text(encoding='utf-8'))
ENC = FORMAT['encodings']
BOMS = [(bytes.fromhex(b['bytes']), b['codec']) for b in ENC['boms']]


class LocError(ValueError):
    pass


# ---------------------------------------------------------------- encoding


def detect_encoding(data: bytes):
    """Return (codec, bom bytes). The pair re-encodes the decoded text to the same bytes or reports otherwise."""
    for bom, codec in BOMS:
        if data.startswith(bom):
            return codec, bom
    if len(data) >= 2 and len(data) % 2 == 0:
        even, odd = data[0::2].count(0), data[1::2].count(0)
        half = len(data) // 2
        # BOM-less UTF-16: the high byte of ASCII-range code units is zero for most of the text.
        if odd > half // 2 and odd > even:
            return ENC['bomless_utf16']['little'], b''
        if even > half // 2 and even > odd:
            return ENC['bomless_utf16']['big'], b''
    try:
        data.decode(ENC['unicode'])
        return ENC['unicode'], b''
    except UnicodeDecodeError:
        *tried, last = ENC['legacy_fallbacks']
        return next((c for c in tried if _roundtrips(data, c)), last), b''


def _roundtrips(data, codec):
    try:
        return data.decode(codec).encode(codec) == data
    except (UnicodeDecodeError, UnicodeEncodeError):
        return False


def decode_bytes(data: bytes):
    codec, bom = detect_encoding(data)
    body = data[len(bom):]
    try:
        text = body.decode(codec)
    except UnicodeDecodeError as exc:
        raise LocError(f'Text is not valid {codec}: {exc}') from exc
    return text, codec, bom, text.encode(codec) == body


def string_to_guid(text):
    """Python port of rsr::string_to_guid (formats/guid.cpp); LOCL key = guid of the token without '#'."""
    mask, data, acc, at = (1 << 64) - 1, text.encode('utf-8'), 0, 0
    while True:
        chunk, word = data[at : at + 4], 0
        for i, byte in enumerate(chunk):
            word |= ((0x2F if byte == 0x5C else byte) & 0xDF) << (8 * i)
        combined = (acc * 0x633D5F1 + (((word * 0xFB8C4D96501) & mask) >> 24)) & mask
        if len(chunk) < 4:
            return (combined - len(data) * 0xAE502812AA7333) & mask
        acc = combined ^ (combined >> 61)
        at += 4
