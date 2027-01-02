"""Assemble Applebell Fair from the local Ciderwake OBJ groups, in metres.

Use Python 3.11+ with Pillow 12.3.0. The output is a fresh external Assets directory.
No scene capture, binary tools, font files, caches or network resources are needed.
"""

import argparse
import math
from pathlib import Path
from PIL import Image, ImageDraw


def write(path, text):
    path.write_text(text.rstrip() + "\n", encoding="utf8", newline="\n")


def cut(source, out, name, scale, sockets, origin=(0, 0, 0)):
    """Partition a complete actor, keeping original triangles, normals, UV seams and colours.

    Each socket lists its first Blender object and optional stopping object (exclusive).
    Matching in more than one socket is an error. Remaining objects form the body.
    """
    prefix = source / name
    lines = prefix.with_suffix(".obj").read_text(encoding="utf8").splitlines()
    palette = prefix.with_suffix(".mtl").read_text(encoding="utf8").split("newmtl ")[1:]
    colours = {row.splitlines()[0]: "newmtl " + row.rstrip() for row in palette}
    objects = [row[2:] for row in lines if row.startswith("o ")]
    if len(objects) != len(set(objects)):
        raise ValueError("Ambiguous Blender names")
    data = {"v": [], "vt": [], "vn": []}
    parts = {name: [[], (0, 0, 0)]}
    owners = {}
    for label, pivot, *spans in sockets:
        parts[label] = [[], pivot]
        for start, stop in spans:
            selected = objects[objects.index(start):objects.index(stop) if stop else None]
            if not selected:
                raise ValueError(start)
            for key in selected:
                if key in owners:
                    raise ValueError(key)
                owners[key] = label
    for row in lines:
        tag, _, tail = row.partition(" ")
        if tag in data:
            data[tag].append(tail)
        elif tag == "o":
            faces = parts[owners.get(tail, name)][0]
            faces.append(row)
        elif tag in ("usemtl", "s", "f"):
            faces.append(row)

    for label, (faces, pivot) in parts.items():
        table = {tag: {} for tag in data}
        values = []
        stream = []
        used = set()
        # Flatten the trouser legs along local Y so an ankle-to-hip stretch preserves both endpoints.
        angle = 0
        if label in ("left_leg", "right_leg"):
            angle = math.atan2(0.015 - pivot[2], 0.723 - 0.175)
        c, s = math.cos(angle), math.sin(angle)
        for row in faces:
            if not row.startswith("f "):
                if row.startswith("usemtl "):
                    used.add(row[7:])
                stream.append(row)
                continue
            triangle = []
            for group in row.split()[1:]:
                indexes = []
                for tag, value in zip(data, group.split("/"), strict=True):
                    i = int(value)
                    keys = table[tag]
                    if i not in keys:
                        keys[i] = len(keys) + 1
                        payload = data[tag][i-1]
                        if tag in ("v", "vn"):
                            x, y, z = map(float, payload.split())
                            if tag == "v":
                                x, y, z = [v * scale + a - b for v, a, b in zip((x, y, z), origin, pivot)]
                            payload = f"{x:.7f} {c*y+s*z:.7f} {c*z-s*y:.7f}"
                        values.append(f"{tag} {payload}")
                    indexes.append(str(keys[i]))
                triangle.append("/".join(indexes))
            if len(triangle) != 3:
                raise ValueError(row)
            stream.append("f " + " ".join(triangle))
        if not used or not values:
            raise ValueError(label)
        write(out / (label + ".obj"), "\n".join([f"mtllib {label}.mtl", *values, *stream]))
        write(out / (label + ".mtl"), "\n\n".join(colours[key] for key in sorted(used)))


def actors(src, out):
    cut(src, out, "pip", 1.55, [
        ("contact", (0, 0, 0), ("Boot_contact", "Sole")),
        ("left_boot", (-.146, 0, -.057), ("Sole", "Leg"), ("Boot_cuff", "Sole.001")),
        ("right_boot", (.146, 0, .057), ("Sole.001", "Leg.001"), ("Boot_cuff.001", "Cloak")),
        ("left_leg", (-.146, .175, -.057), ("Leg", "Boot_cuff")),
        ("right_leg", (.146, .175, .057), ("Leg.001", "Boot_cuff.001")),
        ("cape", (0, 1.19, -.12), ("Cloak", "Coat"), ("Harvest_petal", "Hair")),
        ("buckler", (-.319, 1.099, 0), ("Sleeve", "Sleeve.001"), ("Shield_grip", "Hilt")),
        ("blade", (.319, 1.099, 0), ("Sleeve.001", "Bandolier"), ("Hilt", None)),
        ("cap", (0, 1.292, 0), ("Hair", "Shield_grip")),
    ])
    cut(src, out, "elder", 1.45, [
        ("thorn", (0, 1.046, 0), ("Hair.001", "Staff")),
        ("greeting", (-.196, .941, 0), ("Long_sleeve", "Long_sleeve.001")),
    ])
    cut(src, out, "warden", 1.55, [
        ("gauntlet", (.323, 1.197, 0), ("Arm.001", "Gorget")),
        ("mallet", (.521, .788, .296), ("Pole", None)),
    ])
    cut(src, out, "factor", 1.25, [
        ("boater", (0, 1.046, 0), ("Hair.002", "Apron_belt")),
    ])
    cut(src, out, "cider_star", .9, [
        ("star", (0, .764, 0), ("Lost_star", None)),
    ], (0, .12, 0))


PALETTE = dict(ink="251936", copper="a44b26", gold="ffa329", honey="ffe276", pearl="fffcea",
               sun="fff8bf", aqua="22eedb", tide="125575", apple="dd243e", rosy="fc5848", leaf="51ad50")


class Model:
    """Tiny closed volumes. Wind the triangles outwards and let the loader compute flat normals."""
    def __init__(self):
        self.rows = []
        self.materials = set()
        self.count = 0

    def solid(self, rings, material):
        self.materials.add(material)
        self.rows.append("usemtl " + material)
        n = len(rings[0])
        base = self.count + 1
        for i, ring in enumerate(rings):
            for x, y, z in ring:
                self.rows.append(f"v {x:.6f} {y:.6f} {z:.6f}")
                self.count += 1
            if i:
                for j in range(n):
                    a = base + (i - 1) * n + j
                    b = base + (i - 1) * n + (j + 1) % n
                    self.rows.extend((f"f {a} {b} {b+n}", f"f {a} {b+n} {a+n}"))
        top = base + n * (len(rings) - 1)
        for j in range(1, n - 1):
            self.rows.extend((f"f {base} {base+j+1} {base+j}", f"f {top} {top+j} {top+j+1}"))

    def lathe(self, material, profile, x=0, z=0, n=10):
        self.solid([[(x+r*math.sin(i*math.tau/n), y, z+r*math.cos(i*math.tau/n))
                     for i in range(n)] for y, r in profile], material)

    def plate(self, material, corners, z, depth=.028):
        self.solid([[(x, y, z+t) for x, y in corners] for t in (0, depth)], material)

    def gem(self, material, x, y, w, h, z):
        self.plate(material, [(x, y+h), (x-w, y), (x, y-h), (x+w, y)], z)

    def save(self, out, name):
        colours = []
        for mat in sorted(self.materials):
            rgb = [int(PALETTE[mat][i:i+2], 16) / 255 for i in (0, 2, 4)]
            colours.extend(("newmtl " + mat, "Kd " + " ".join(f"{c:.6f}" for c in rgb), "illum 1"))
        write(out / (name + ".mtl"), "\n".join(colours))
        write(out / (name + ".obj"), "\n".join([f"mtllib {name}.mtl", "o " + name, *self.rows]))


def festival(out):
    bell = Model()
    bell.lathe("copper", [(-.46, .011), (.01, .011)], n=6)
    bell.lathe("aqua", [(-.39, .043), (-.35, .096), (-.19, .096), (-.14, .045)], n=8)
    for h in [-.37, -.176]:
        bell.lathe("gold", [(h-.022, .104), (h+.017, .109)], n=8)
    bell.lathe("honey", [(-.496, .008), (-.46, .038), (-.427, .01)], n=6)
    for sign in (-1, 1):
        bell.gem("sun", 0, -.27, .045, .077, sign*.093-.014)
    bell.save(out, "bell")

    fruit = Model()
    fruit.lathe("apple", [(-.102, .041), (-.054, .098), (.021, .115), (.081, .092), (.111, .052)])
    fruit.lathe("copper", [(.1, .018), (.173, .012)], n=5)
    fruit.plate("leaf", [(0, .118), (.078, .124), (.104, .182), (.041, .164)], -.015)
    fruit.gem("pearl", -.041, .036, .021, .03, -.121)
    fruit.save(out, "windfall")

    # Cloisonne pin with gilt wings and a suspended drop. Camera faces the negative-Z face.
    pin = Model()
    for material, width, height, z in [("ink", .254, .344, 0), ("gold", .221, .299, -.036),
                                       ("honey", .19, .258, -.072), ("tide", .151, .216, -.108),
                                       ("aqua", .104, .163, -.144), ("pearl", .055, .099, -.18)]:
        pin.gem(material, 0, 0, width, height, z)
    for sign in (-1, 1):
        for i in range(2):
            x, y = sign*(.288-.058*i), .115-.13*i
            pin.gem("copper", x, y, .09, .094, -.025)
            pin.gem("honey", x, y+.019, .075, .086, -.056)
    pin.gem("honey", 0, -.395, .047, .057, -.025)
    pin.save(out, "finial")

    hand = Model()
    for material, y, width in [("ink", .003, .26), ("gold", .016, .214), ("honey", .029, .143)]:
        for sign in (-1, 1):
            corners = [(0, .901+width*.33), (sign*width, .696), (sign*width*.77, .65), (0, .8)]
            if sign < 0:
                corners.reverse()
            hand.solid([[(x, y+t, z) for x, z in corners] for t in (0, .011)], material)
    hand.save(out, "needle")

    ripple = Model()
    for j in range(18):
        a = j*math.tau/18
        wave = [(r*math.sin(t+a), r*math.cos(t+a)) for t, r in
                [(-.129, .894), (-.129, 1), (.129, 1), (.129, .894)]]
        ripple.solid([[(x, y, z) for x, z in wave] for y in (0, .018)], "pearl" if j % 3 else "honey")
    ripple.save(out, "pulse")


# A hand-drawn five-column alphabet. Each column encodes a seven-pixel stroke from the top.
LETTER = {
    " ": (0,0,0), "A": (126,9,9,9,126), "B": (127,73,73,73,54), "C": (62,65,65,65,34),
    "D": (127,65,65,65,62), "E": (127,73,73,73,65), "F": (127,9,9,9,1), "G": (62,65,73,73,122),
    "H": (127,8,8,8,127), "I": (65,127,65), "J": (32,64,65,63,1), "K": (127,8,20,34,65),
    "L": (127,64,64,64,64), "M": (127,2,12,2,127), "N": (127,4,8,16,127), "O": (62,65,65,65,62),
    "P": (127,9,9,9,6), "Q": (62,65,81,33,94), "R": (127,9,25,41,70), "S": (38,73,73,73,50),
    "T": (1,1,127,1,1), "U": (63,64,64,64,63), "V": (31,32,64,32,31), "W": (63,64,56,64,63),
    "X": (99,20,8,20,99), "Y": (3,4,120,4,3), "Z": (97,81,73,69,67),
    "0": (62,81,73,69,62), "1": (66,127,64), "2": (98,81,73,73,70), "3": (34,65,73,73,54),
    "4": (24,20,18,127,16), "5": (39,69,69,69,57), "6": (62,73,73,73,50), "7": (1,113,9,5,3),
    "8": (54,73,73,73,54), "9": (38,73,73,73,62), "+": (8,8,62,8,8), "-": (8,8,8),
}


def atlas(path):
    image = Image.new("RGBA", (1024, 1024))
    d = ImageDraw.Draw(image)
    dark, bronze, gilt, cream = "#170f25", "#924420", "#ffbd52", "#fff5c9"
    blue, jade, aqua = "#102338", "#126166", "#70ffee"

    def rect(x, y, w, h, colour):
        d.rectangle((2*x, 2*y, 2*(x+w)-1, 2*(y+h)-1), colour)

    def line(points, colour, width=1):
        d.line([(2*x, 2*y) for x, y in points], colour, width=2*width)

    def plate(points, colour):
        d.polygon([(2*x, 2*y) for x, y in points], colour)

    def roundel(x, y, r, colour):
        d.ellipse((2*(x-r), 2*(y-r), 2*(x+r)-1, 2*(y+r)-1), colour)

    def cutout(x, y, w, h, c, colour):
        plate([(x+c,y), (x+w-c,y), (x+w,y+c), (x+w,y+h-c), (x+w-c,y+h), (x+c,y+h),
               (x,y+h-c), (x,y+c)], colour)

    def lettering(x, y, words, colour, pts=4, room=174):
        limit = 2*(x+room)
        x = 2*x
        for letter in words:
            for column in LETTER[letter]:
                for bit in range(7):
                    if column & (1 << bit):
                        top = 2*y + bit*pts
                        d.rectangle((x, top, x+pts-1, top+pts-1), colour)
                x += pts
            x += pts
        if x-pts > limit:
            raise ValueError(f"Caption exceeds copper frame: {words}")

    def jewel(x, y, r, colour):
        plate([(x,y-r), (x+r,y), (x,y+r), (x-r,y)], colour)

    def badge(x, width):
        cutout(x+14, 11, width-15, 70, 11, dark)
        cutout(x+15, 11, width-18, 67, 10, bronze)
        cutout(x+15, 11, width-18, 65, 10, gilt)
        cutout(x+16, 13, width-21, 62, 8, "#713720")
        cutout(x+17, 14, width-23, 60, 8, blue)
        cutout(x+18, 15, width-25, 28, 7, "#20364a")
        rect(x+53, 43, width-65, 1, "#284456")
        line([(x+49,12),(x+width-14,12),(x+width-4,22)], cream)
        line([(x+width-16,19),(x+width-11,24),(x+width-11,66),(x+width-16,71)], "#a7612d")
        for yy in (24, 65):
            jewel(x+width-11, yy, 4, bronze)
            jewel(x+width-11, yy, 2, cream)
        for radius, colour in ((38,dark), (36,bronze), (34,gilt), (33,cream), (31,bronze),
                               (29,dark), (28,jade), (25,blue)):
            roundel(x+39, 46, radius, colour)
        for dx, dy in ((-31,0),(31,0),(0,-32),(0,32)):
            jewel(x+39+dx, 46+dy, 6, bronze)
            jewel(x+39+dx, 46+dy, 4, gilt)
            jewel(x+39+dx, 45+dy, 2, cream)

    badge(6, 226)
    badge(242, 264)
    # Pip's little enamel portrait, with a hooked cap and a jay's feather.
    skin, shade, brown, ruby = "#ffc285", "#e67e5f", "#552636", "#dc3348"
    roundel(45, 46, 24, "#134355")
    plate([(24,56),(20,41),(25,26),(43,20),(61,32),(67,53),(59,65),(45,73),(35,66)], dark)
    plate([(24,39),(29,26),(39,22),(49,25),(59,36),(37,36),(29,43)], "#11a89c")
    plate([(21,39),(32,32),(44,32),(61,36),(63,40),(45,37),(28,43)], "#027771")
    plate([(27,44),(43,37),(61,40),(61,54),(54,61),(42,63),(33,57)], shade)
    plate([(29,46),(46,38),(59,42),(60,52),(54,58),(44,60),(37,55)], skin)
    plate([(26,41),(41,36),(55,37),(48,44),(44,39),(39,45),(37,42),(32,54),(28,53)], brown)
    plate([(33,57),(50,62),(60,58),(60,63),(46,70),(33,64)], ruby)
    line([(35,58),(46,63),(56,62)], "#ff7753", 2)
    for x in (41,54):
        rect(x,45,3,7,dark)
        rect(x,45,2,2,cream)
    rect(45,55,6,1,brown)
    plate([(49,37),(53,24),(63,17),(60,30)], gilt)
    line([(48,38),(61,20)], cream)
    jewel(51,36,4,bronze)
    jewel(51,36,2,gilt)

    lettering(87,18,"PIP", cream, 3)
    for x in (124, 158, 192):
        jewel(x,23,3, gilt)
        jewel(x,22,1, cream)
    for y,h in ((33,8),(46,6)):
        rect(85,y-2,128,h+4,"#653630")
        rect(86,y-1,126,h+2,dark)
    for x,w,h,lo,mid,hi,count in [(8,124,8,"#b5294c","#f9525b","#ff9a79",10),
                                  (148,124,6,"#047884","#25cfb5","#acffdd",10),
                                  (284,162,4,"#a02a34","#f05c37","#fcbe5a",3)]:
        rect(x,96,w,h,lo)
        rect(x,96,w,h-1,mid)
        rect(x,96,w,1,hi)
        for i in range(1,count):
            rect(x+int(i*w/count),96,1,h,dark)

    for row, (left,right) in enumerate([(cream, "#7794a4"), (cream,aqua), (cream,gilt)]):
        y = 122 + row*19
        lettering(8,y,"F5 SAVE",left,3,64)
        lettering(72,y,"F9 LOAD",right,3,64)
    # The order here is the CPU-side Heading and Caption enum order.
    titles = ["ELDER THORN","THE LOST STAR","CASK WARDEN","RETURN HOME","FAIR RESTORED","HERO DOWN",
              "BRING THE STAR","FACE THE FOE","WELL FOUGHT"]
    for i, text in enumerate(titles):
        lettering(8,190+i*24,text,cream)
    actions = [("", "FIND THORN"), ("E", "TALK"), ("", "FIND RELIC"), ("E", "TAKE STAR"),
               ("", "REACH YARD"), ("SPACE", "STRIKE"), ("E", "CLAIM"), ("", "EXPLORE"),
               ("E", "CLOSE"), ("R", "RESPAWN"),
               ("", "50G + 100XP")]
    for i, (key, text) in enumerate(actions):
        y = 121+i*25
        offset = 0
        if key:
            size = 56 if len(key) > 1 else 23
            cutout(242,y,size,19,3,gilt)
            lettering(249,y+4,key,dark,3,size-8)
            offset = size+10
        lettering(242+offset,y+3,text, aqua if not key else cream,4,174-offset)
    image.save(path, compress_level=9)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[1] / "Assets")
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists() or output.is_relative_to(args.source.resolve()):
        parser.error("Choose a fresh external destination")
    out = output / "Models/Ciderwake/Fair"
    out.mkdir(parents=True)
    actors(args.source / "Models/Ciderwake", out)
    festival(out)
    images = output / "Textures/Ciderwake"
    images.mkdir(parents=True)
    atlas(images / "applebell.png")


if __name__ == "__main__":
    main()
