"""Rebuild the Lumenreach mesh collections in authored order with Blender."""

from pathlib import Path
import sys

sys.dont_write_bytecode = True
source = Path(__file__).resolve().parent
sys.path[:0] = [str(source), str(source.parent)]
# Import order fixes the Blender collection, material and object numbering.
from importlib import import_module

for collection_module in ("shapes", "champions", "market_production"):
    import_module(collection_module)
