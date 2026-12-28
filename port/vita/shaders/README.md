# The Vita renderer's shaders

The `.cg` files are the sources (`scene_*`: rectangles of a picture; `flat_*`: what is no mesh; `mesh_*`: the meshes', worked out by
the GPU, with `mesh_opaque_f` for opaque draws without `discard` and `mesh_hd_f` for those whose texture is seen from near; `skin_v`: the riders' and bikes', with their bones and light; `smooth_f`: a race's picture with softened edges and clearer surfaces), the `.gxp` files what the package carries, so the
game needs no `libshacccg.suprx` on the console (finding 299). To make them again after a change: put the `.cg`
files in Vita3K's `ux0:data/downhill`, a `libshacccg.suprx` of your own in its `ur0:data`, run the game with
`DHD_VITA_COMPILE=1`, and copy the `.gxp` files it writes beside them back here.
