#ifndef AVZ_BRANCH_H
#define AVZ_BRANCH_H

#include "avz_rng.h"
#include <array>
#include <memory>
#include <cstdio>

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
    // Particle systems, emitters, particles, trails and attachments.
    std::array<uint32_t, 5> effectKeys {};

    static AFightSideState Read();
    [[nodiscard]] bool Restore() const;
    bool operator==(const AFightSideState&) const = default;
};

// Private diagnostic data for a single load. Never an input to game logic.
struct ACheckpointAudit {
    const char* stage = "precondition";
    bool rngChanged = false;
    bool clocksChanged = false;
    bool poolsChanged = false;
    bool fpChanged = false;
    unsigned loopChanges = 0;
    unsigned channelMask = 0;
};

class ALiveCheckpoint {
public:
    ALiveCheckpoint();
    ~ALiveCheckpoint();
    ALiveCheckpoint(const ALiveCheckpoint&) = delete;
    ALiveCheckpoint& operator=(const ALiveCheckpoint&) = delete;

    // Single capture, multiple restores. Owns no native stream or Board pointer.
    [[nodiscard]] bool Capture();
    // Private EN 1051 streams only. The owner verifies provenance, build
    // and digest before import. No execution until Restore[AfterLoss].
    [[nodiscard]] bool WriteSnapshot(std::FILE* out) const;
    [[nodiscard]] bool ReadSnapshot(std::FILE* in);
    [[nodiscard]] bool Restore(ACheckpointAudit* audit = nullptr) const;
    // Only the game-thread owner that just observed PLAYING -> ZOMBIES_WON
    // may use this path, before the terminal board is replaced or advanced.
    [[nodiscard]] bool RestoreAfterLoss(AMainObject* terminalBoard, ACheckpointAudit* audit = nullptr) const;
    [[nodiscard]] std::size_t BoardBytes() const;

private:
    struct Snapshot;
    [[nodiscard]] bool CaptureState(AMainObject* board);
    [[nodiscard]] bool RestoreState(bool afterLoss, ACheckpointAudit& audit) const;
    [[nodiscard]] bool RestoreImpl(AMainObject* terminalBoard, ACheckpointAudit* audit) const;
    APvzBase* _owner = nullptr;
    DWORD _thread = 0;
    std::unique_ptr<Snapshot> _snapshot;
};

// Returns the number of actual board updates. Stop on terminal UI, pause
// or board replacement. This runs no AvZ callbacks or automatic actions.
[[nodiscard]] int AAdvanceFight(int requested, AFightFpFlags* lastFlags = nullptr);
#endif
