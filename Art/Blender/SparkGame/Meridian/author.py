"""Author Meridian's Sun Court and clockwork keepers in a fresh external directory."""

import sys
from pathlib import Path
import bpy

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from workshop import out
from actors import actors
from court import floor, palace
from skyline import twilight

actors()
floor()
palace()
twilight()

bpy.context.preferences.filepaths.save_version = 0
bpy.context.scene.render.engine = "CYCLES"
bpy.context.scene.cycles.device = "CPU"
bpy.context.scene.render.threads_mode = "FIXED"
bpy.context.scene.render.threads = 2
bpy.ops.wm.save_as_mainfile(filepath=str(out / "meridian.blend"), compress=True, relative_remap=False)
