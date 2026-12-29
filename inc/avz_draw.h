// Optional EN 1051 game-thread draw boundary.
#ifndef AVZ_DRAW_H
#define AVZ_DRAW_H

#include "avz_branch.h"

// masked-clear-v1. Never repair a control change, even if the status is clear.
inline bool AFinishFightFp(AFightFpFlags& raw) {
    if (!AClearFightFpFlags(&raw)) return false;
    uint16_t control, status;
    uint32_t csr;
    asm volatile("fnstcw %0; fnstsw %1; stmxcsr %2"
        : "=m"(control), "=m"(status), "=m"(csr));
    return control == 0x027f && !(status & 63) && csr == 0x1f80;
}

// Use on the owning game thread only. Scope surrounds just the original
// DrawDirtyStuff call. It must not yield, advance the board or throw.
struct AEmptyDrawScope {
    explicit AEmptyDrawScope(AMainObject*) noexcept {}
};

template <class Scope = AEmptyDrawScope>
class AFightDraw {
    using Draw = bool (__attribute__((thiscall)) *)(void*);
    static constexpr uintptr_t drawAddress = 0x54c650;
    static constexpr uintptr_t slotAddress = 0x667d0c;
    static inline AMainObject* board = nullptr;
    static inline int tick;
    static inline bool drawn;

    static bool Matches() {
        return board && AGetPvzBase() && board == AGetMainObject() && board->GameClock() == tick;
    }

    static bool __fastcall Observe(void* app, void*) {
        auto draw = reinterpret_cast<Draw>(drawAddress);
        if (app != AGetPvzBase() || !Matches()) return draw(app);
        Scope scope(board);
        bool result = draw(app);
        if (result && Matches()) drawn = true;
        return result;
    }

    static bool ChangeSlot(uintptr_t from, uintptr_t to) {
        auto* slot = reinterpret_cast<uintptr_t*>(slotAddress);
        DWORD old;
        if (*slot != from || !VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old))
            return false;
        *slot = to;
        return VirtualProtect(slot, sizeof(*slot), old, &old);
    }

public:
    enum class Result { Failed, Pending, Drawn };

    [[nodiscard]] static bool Install() {
        if (!AGetPvzBase() || !AIsRngLayoutValid()) return false;
        auto table = *reinterpret_cast<uintptr_t*>(AGetPvzBase());
        return table <= slotAddress && slotAddress - table <= 0x400
            && ChangeSlot(drawAddress, reinterpret_cast<uintptr_t>(&Observe));
    }

    [[nodiscard]] static bool Uninstall() {
        return !board && ChangeSlot(reinterpret_cast<uintptr_t>(&Observe), drawAddress);
    }

    // One hand-off. The caller returns here at the next update entry, before
    // advancing. An unchanged board alone is not evidence of a successful draw.
    [[nodiscard]] static Result Poll(int target, auto yield, AFightFpFlags& raw) {
        if (board || !AGetPvzBase() || !AGetMainObject() || AGetMainObject()->GameClock() != target
                || *reinterpret_cast<uintptr_t*>(slotAddress) != reinterpret_cast<uintptr_t>(&Observe))
            return Result::Failed;
        board = AGetMainObject();
        tick = target;
        drawn = false;
        yield();
        bool valid = AFinishFightFp(raw) && Matches();
        board = nullptr;
        if (!valid) return Result::Failed;
        return drawn ? Result::Drawn : Result::Pending;
    }
};
#endif
