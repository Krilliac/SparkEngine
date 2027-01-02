"""Author Oakhollow and its four travel destinations in a fresh external directory."""

import sys
from pathlib import Path
import bpy

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from workshop import field, out
from town import treehouse, chapel, lanes
from skies import skies
from frontier import forest, crypt, castle, bog
from companions import company, monsters, health

field("square", 78, 0.005, (1.5, -0.045, 2.7))
field("meadow", 144, 0, (0, 0, 0))
skies()
chapel()
lanes()
treehouse()
forest()
crypt()
castle()
bog()
company()
monsters()
health()

bpy.context.preferences.filepaths.save_version = 0
bpy.context.scene.render.engine = "CYCLES"
bpy.context.scene.cycles.device = "CPU"
bpy.context.scene.render.threads_mode = "FIXED"
bpy.context.scene.render.threads = 2
bpy.ops.wm.save_as_mainfile(filepath=str(out / "oakhollow.blend"), compress=True, relative_remap=False)
