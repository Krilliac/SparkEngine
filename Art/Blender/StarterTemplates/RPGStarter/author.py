"""Author Ciderwake geometry, props, characters and the editable master scene."""

from pathlib import Path
import sys
from importlib import import_module

sys.dont_write_bytecode = True
here = Path(__file__).resolve().parent
sys.path[:0] = [str(here), str(here.parent)]

import canvas

for component in ("characters", "highstreet", "countryside", "layout"):
    import_module(component)

canvas.bpy.context.preferences.filepaths.save_version = 0
canvas.bpy.ops.wm.save_as_mainfile(filepath=str(canvas.out / "ciderwake.blend"), compress=True)
