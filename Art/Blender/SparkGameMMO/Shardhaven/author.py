"""Regenerate Shardhaven geometry in a new folder outside the source checkout."""

import sys
from pathlib import Path
import bpy

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from workshop import field, out
from courier import courier
from exchange import exchange, streets
from horizon import horizon
from cutter import cutter
from regatta import festival, costumes

field("plaza", 44, 0.035)
field("meadow", 200, 0.060)
exchange()
streets()
horizon()
cutter()
courier()
festival()
costumes()
bpy.context.preferences.filepaths.save_version = 0
bpy.context.scene.render.engine = "CYCLES"
bpy.context.scene.cycles.device = "CPU"
bpy.context.scene.render.threads_mode = "FIXED"
bpy.context.scene.render.threads = 2
bpy.ops.wm.save_as_mainfile(filepath=str(out / "shardhaven.blend"), compress=True, relative_remap=False)
