#include "avz_branch.h"
#include "avz_asm.h"
#include <limits>

namespace {
bool InFight() {
    auto* app = AGetPvzBase();
    return app && app->GameUi() == AAsm::PLAYING && app->MainObject()
        && !app->MainObject()->GamePaused();
}
}

bool AClearFightFpFlags(AFightFpFlags* before) {
    uint16_t control, status;
    uint32_t csr;
    asm volatile("fnstcw %0" : "=m"(control));
    asm volatile("fnstsw %0" : "=m"(status));
    asm volatile("stmxcsr %0" : "=m"(csr));
    if (before)
        *before = {uint16_t(status & 0x3f), csr & 0x3f};
    if ((control & 0x3f) != 0x3f || (csr & 0x1f80) != 0x1f80)
        return false;
    // Sticky exceptions can be left by user input/UI calls, even when
    // positions and RNG match. Do not change precision, rounding, DAZ or FTZ.
    csr &= ~0x3fu;
    asm volatile("fnclex; ldmxcsr %0" : : "m"(csr) : "memory");
    return true;
}

bool ALiveCheckpoint::Capture() {
    if (_owner || !AIsRngLayoutValid() || !InFight() || !CaptureState(AGetMainObject()))
        return false;
    _owner = AGetPvzBase();
    _thread = GetCurrentThreadId();
    return true;
}

bool ALiveCheckpoint::Restore(ACheckpointAudit* audit) const {
    return RestoreImpl(nullptr, audit);
}

bool ALiveCheckpoint::RestoreAfterLoss(AMainObject* terminalBoard, ACheckpointAudit* audit) const {
    return terminalBoard && RestoreImpl(terminalBoard, audit);
}

bool ALiveCheckpoint::RestoreImpl(AMainObject* terminalBoard, ACheckpointAudit* audit) const {
    ACheckpointAudit local;
    auto& result = audit ? *audit : local;
    result = {};
    if (!_owner || !_snapshot || GetCurrentThreadId() != _thread || AGetPvzBase() != _owner)
        return false;
    if (terminalBoard) {
        if (_owner->GameUi() != AAsm::ZOMBIES_WON || _owner->MainObject() != terminalBoard)
            return false;
    } else if (!InFight()) {
        return false;
    }
    return RestoreState(terminalBoard != nullptr, result);
}

int AAdvanceFight(int requested, AFightFpFlags* lastFlags) {
    if (requested <= 0 || !InFight() || !AClearFightFpFlags())
        return 0;
    auto* board = AGetMainObject();
    int completed = 0;
    while (completed < requested && InFight() && AGetMainObject() == board) {
        auto& clock = AGetPvzBase()->MjClock();
        if (clock == std::numeric_limits<int>::max())
            break;
        ++clock;
        AAsm::GameFightLoop();
        ++completed;
        AAsm::ClearObjectMemory();
        if (!AClearFightFpFlags(lastFlags))
            break;
    }
    return completed;
}
