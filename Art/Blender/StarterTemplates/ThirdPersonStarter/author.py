"""Build and export the Mistral Crossing master and the runtime models."""

from importlib import import_module
from pathlib import Path
import sys

sys.dont_write_bytecode = True
here = Path(__file__).resolve().parent
sys.path[:0] = [str(here), str(here.parent)]
import canvas

for component in ("aviators", "observatory", "skyline", "layout"):
    import_module(component)
canvas.bpy.context.preferences.filepaths.save_version = 0
canvas.bpy.ops.wm.save_as_mainfile(
    filepath=str(canvas.out / "mistral.blend"), compress=True, relative_remap=False
)
