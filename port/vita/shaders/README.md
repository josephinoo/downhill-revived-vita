# The Vita renderer's shaders

`scene_f.gxp` and, but for two instructions, `scene_v.gxp` are vitaGL's own precompiled `texture2d_rgba` programs (texture times
colour, alpha test, texture matrix), taken byte for byte from `source/shaders/texture2d_rgba_{v,f}.h` at
the parent of commit `9f2bc9f` of <https://github.com/Rinnegatamante/vitaGL> (LGPL-3.0-or-later,
Rinnegatamante and contributors); their Cg source is `shaders/texture2d_rgba_{v,f}.cg` there.
With them the game needs no `libshacccg.suprx` on the console (finding 299).

`scene_v.gxp` differs from vitaGL's in 3 bytes: the original takes a position of three numbers and
puts 1 for its w, so nothing could be drawn in perspective. Here the unpack before the last matrix
product (`40800d9caf818002`, `i0.xyz`) takes w too (`40800dbcaf998002`, `i0.xyzw`), and the product
(`18903881c03da200`, `i0.xyz1`) uses it (`18903881c011a200`, `i0.xyzw`); checked with Vita3K's shader
disassembly. Its position is `float4` now; everything else is as it was.
