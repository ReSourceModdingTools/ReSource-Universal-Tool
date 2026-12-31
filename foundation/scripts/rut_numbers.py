"""Numbers in the tables that ReSearch exports."""


def native_float(text):
    """JSON has no infinity, so ReSearch writes "nonfinite:" and the bits of the number. RePackage reads that back: it stays
    as it is."""
    return text if isinstance(text, str) and text.startswith('nonfinite:') else float(text)
