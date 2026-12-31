/* What walk_ahead.inc hands to scene_walk.c, in the core's memory: the first one's node is the root when it starts. */
enum { WALK_MESH, WALK_TURN, WALK_WHOLE, WALK_END, WALK_SCALE = 0x100 /* a distance was scaled since the last one ($f3) */, WALK_NODES = 512 };
enum { WALK_START = 0x10001, WALK_MORE = 0x10002 };   /* host_vu0_run's addr: no program's */
typedef struct { float at[4]; uint32_t kind, node, matrix, extra; float fade; uint32_t counted /* of the walk so far */, none[2]; } __attribute__((aligned(16))) WalkNode;
