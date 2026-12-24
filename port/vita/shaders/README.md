# The Vita renderer's shaders

`scene_v.cg` and `scene_f.cg` are the sources, `scene_v.gxp` and `scene_f.gxp` what the package carries, so the
game needs no `libshacccg.suprx` on the console (finding 299). To make them again after a change: put the `.cg`
files in Vita3K's `ux0:data/downhill`, a `libshacccg.suprx` of your own in its `ur0:data`, run the game with
`DHD_VITA_COMPILE=1`, and copy the `.gxp` files it writes beside them back here.
