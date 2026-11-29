"""Hand-written replacements for single guest instructions, keyed by guest address (gen.py applies them while lifting).

Paper Mario: The Thousand-Year Door v1.0.1 (main at 0x7000000000, build id 0EFFE4AF1DEC3A79).

Each entry maps an address to a function (gen, address) -> C statement that runs in place of that instruction. Any
change here changes GAMELIB_ID (Makefile): every player's game code is rebuilt after updating.
"""

PATCHES = {}
