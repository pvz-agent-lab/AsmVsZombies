#ifndef AVZ_BRANCH_H
#define AVZ_BRANCH_H

#include "avz_rng.h"
#include <array>
#include <vector>

// At a controlled boundary only. Preserve control bits and clear masked
// exception flags. Returns the pre-clear status for separate diagnostics.
struct AFightFpFlags {
    uint16_t x87;
    uint32_t mxcsr;
};
[[nodiscard]] bool AClearFightFpFlags(AFightFpFlags* before = nullptr);

// Experimental EN 1051 fight-loop backend. Use only on the owning game
// thread, between updates. The caller must keep callbacks quiescent.
struct AFightSideState {
    AMTRand mt;
    uint32_t crt;
    int mj;
    int appUpdates;
    uint16_t x87Control;
    uint32_t mxcsr;
    // Board's six DataArray allocation keys, then the reanimation key.
    std::array<uint32_t, 7> poolKeys {};

    static AFightSideState Read();
    [[nodiscard]] bool Restore() const;
    bool operator==(const AFightSideState&) const = default;
};

class ALiveCheckpoint {
public:
    ALiveCheckpoint() = default;
    ALiveCheckpoint(const ALiveCheckpoint&) = delete;
    ALiveCheckpoint& operator=(const ALiveCheckpoint&) = delete;

    // Single capture, multiple restores. Owns no native stream or Board pointer.
    [[nodiscard]] bool Capture();
    [[nodiscard]] bool Restore() const;
    // Only the game-thread owner that just observed PLAYING -> ZOMBIES_WON
    // may use this path, before the terminal board is replaced or advanced.
    [[nodiscard]] bool RestoreAfterLoss(AMainObject* terminalBoard) const;
    [[nodiscard]] std::size_t BoardBytes() const { return _bytes.size(); }

private:
    [[nodiscard]] bool RestoreImpl(AMainObject* terminalBoard) const;
    APvzBase* _owner = nullptr;
    DWORD _thread = 0;
    int _scene = -1;
    int _tick = 0;
    int _wave = 0;
    int _sun = 0;
    AFightSideState _side {};
    std::array<uint32_t, 9> _header {};
    std::vector<uint8_t> _bytes;
};

// Returns the number of actual board updates. Stop on terminal UI, pause
// or board replacement. This runs no AvZ callbacks or automatic actions.
[[nodiscard]] int AAdvanceFight(int requested, AFightFpFlags* lastFlags = nullptr);
#endif
