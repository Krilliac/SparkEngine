# Lantern Post artwork

Oriole is an amber owl in a postmaster's cap. Thistle is a long-eared purple hare.
Fen is the green fox with the compass crest. Each carries rolled charts and a wax-sealed
letter. The guild lights echo the lanterns already hanging in Lumenreach.

The meshes and heraldry are original SparkEngine artwork. The atlas uses the 5-by-7
letter forms from the repository's Switchyard Relay generator. The scripts contain
the complete source and use only the Python standard library.

## Rebuild the export

Run these commands from the template root using Python 3.12.10. Use an empty scratch
directory so the generated files can be compared before replacing any installed artwork.

```powershell
python ArtSource/lantern_post.py --out ../post-export
python ArtSource/post_atlas.py --out ../post-export
```

Compare the files and SHA-256 digests under `../post-export` with the corresponding rows
in `Assets/manifest.json`. The runtime uses the checked-in OBJ, MTL and PNG files.
Python is only needed for authoring.

The OBJ axes are +Y up and -Z forward, in metres. The wing pivots sit 0.39 metres to
either side of the body origin in its local horizontal plane. The paired wing meshes
are separate solids so neither needs a mirrored scale. Preserve model origins and file
names when editing a pose. The 1024 square sheet contains two texels per design pixel.
Panel backgrounds and moving gauges occupy separate sprite layers.
