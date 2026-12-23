#ifndef AVZ_FOLEY_1051_H
#define AVZ_FOLEY_1051_H

#include "avz_asm.h"

// EN 1051: file saves and live checkpoints share field access only.
// Script policy for resuming a file is different from exact point-in-time restore.
namespace avz::en1051 {
inline bool& PlayingSong(AZombie& zombie) {
    return zombie.MRef<bool>(0x104);
}

inline int& LoopReferences(int sound) {
    return AMRef<int>(0x6a9ec0, 0x784, 0xa4 * sound + 0x4);
}
}
#endif
