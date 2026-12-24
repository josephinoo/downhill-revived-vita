/* The game thread's stack on the Vita: the fibers' stacks (port/host64/fiber.c) and 2 MB of its own above them.
   shortcut: 24 fibers at once, raise it if host_fiber_create fails (the game ends with a trap). */
#ifndef DHD_VITA_FIBER_STACKS_H
#define DHD_VITA_FIBER_STACKS_H
enum { VITA_FIBERS = 24, VITA_FIBER_STACK = 512 << 10,
       VITA_GAME_STACK = VITA_FIBERS * (VITA_FIBER_STACK + 4096) + (2 << 20) };
#endif
