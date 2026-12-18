#include "avz_branch.h"
#include "avz_asm.h"
#include <cstring>
#include <limits>

namespace {
// EN 1051 serializes occupied records and free-list indices but omits
// the next generation for newly allocated IDs. Preserve it independently.
std::array<uint32_t*, 7> PoolKeys() {
    auto* b = AGetMainObject();
    auto* anim = AGetPvzBase()->AnimationMain()->AnimationOffset();
    // Zombie, plant, projectile, item, mower, grid item, reanimation.
    return {&b->MRef<uint32_t>(0xa4), &b->MRef<uint32_t>(0xc0),
        &b->MRef<uint32_t>(0xdc), &b->MRef<uint32_t>(0xf8),
        &b->MRef<uint32_t>(0x114), &b->MRef<uint32_t>(0x130),
        &anim->MRef<uint32_t>(0x14)};
}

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

AFightSideState AFightSideState::Read() {
    auto* app = AGetPvzBase();
    AFightSideState s {AGetMTRand(), AGetEngineCrtRand(), app->MjClock(), app->AppUpdateCount(), 0, 0};
    asm volatile("fnstcw %0" : "=m"(s.x87Control));
    asm volatile("stmxcsr %0" : "=m"(s.mxcsr));
    auto keys = PoolKeys();
    for (std::size_t i = 0; i < keys.size(); ++i)
        s.poolKeys[i] = *keys[i];
    return s;
}

bool AFightSideState::Restore() const {
    if (mt.cursor > AMTRand::WORD_COUNT || (mxcsr & 0xffff0000u))
        return false;
    auto* app = AGetPvzBase();
    AWriteMTRand(mt);
    auto keys = PoolKeys();
    for (std::size_t i = 0; i < keys.size(); ++i)
        *keys[i] = poolKeys[i];
    if (AWriteEngineCrtRand(crt) != crt || app->WriteMjClock(mj) != mj
        || app->WriteAppUpdateCount(appUpdates) != appUpdates)
        return false;
    asm volatile("fldcw %0" : : "m"(x87Control) : "memory");
    asm volatile("ldmxcsr %0" : : "m"(mxcsr) : "memory");
    return Read() == *this;
}

bool ALiveCheckpoint::Capture() {
    static_assert(sizeof(void*) == 4, "EN 1051 requires a 32-bit build");
    if (_owner || !AIsRngLayoutValid() || !InFight())
        return false;
    auto* board = AGetMainObject();
    _side = AFightSideState::Read();
    if (_side.mt.cursor > AMTRand::WORD_COUNT)
        return false;
    _scene = board->Scene();
    _tick = board->GameClock();
    _wave = board->Wave();
    _sun = board->Sun();

    // The engine stream owns an engine-allocated vector. Copy it and dispose
    // of it once, on its own heap. Never pass a C++ vector to FreeMemory.
    struct Stream {
        void* p;
        ~Stream() { AAsm::FreeMemory(p); }
    };
    {
        Stream saved {AAsm::SaveToMemory()};
        if (!saved.p)
            return false;
        std::memcpy(_header.data(), saved.p, sizeof(_header));
        const auto begin = _header[2], end = _header[3], capacity = _header[4];
        if (!begin || end <= begin || end > capacity || end - begin > 16 * 1024 * 1024)
            return false;
        const auto* data = reinterpret_cast<const uint8_t*>(begin);
        _bytes.assign(data, data + (end - begin));
        _header[2] = _header[3] = _header[4] = 0;
    }
    if (!InFight() || AGetMainObject() != board || board->GameClock() != _tick
        || AFightSideState::Read() != _side)
        return false;
    _owner = AGetPvzBase();
    _thread = GetCurrentThreadId();
    return true;
}

bool ALiveCheckpoint::Restore() const {
    return RestoreImpl(nullptr);
}

bool ALiveCheckpoint::RestoreAfterLoss(AMainObject* terminalBoard) const {
    return terminalBoard && RestoreImpl(terminalBoard);
}

bool ALiveCheckpoint::RestoreImpl(AMainObject* terminalBoard) const {
    if (!_owner || GetCurrentThreadId() != _thread || AGetPvzBase() != _owner)
        return false;
    if (terminalBoard) {
        if (_owner->GameUi() != AAsm::ZOMBIES_WON || _owner->MainObject() != terminalBoard)
            return false;
    } else if (!InFight()) {
        return false;
    }
    if (AGetMainObject()->Scene() != _scene)
        return false;
    // The reader mutates its cursor. Supply fresh storage on every load.
    auto stream = _header;
    auto scratch = _bytes;
    stream[2] = reinterpret_cast<uintptr_t>(scratch.data());
    stream[3] = stream[4] = stream[2] + scratch.size();
    // The parent was captured in PLAYING. App UI is outside the board stream.
    // Do not resume the old board or run the end-of-level UI loop.
    if (terminalBoard)
        _owner->GameUi() = AAsm::PLAYING;
    AAsm::MakeNewBoard();
    AAsm::ReadBoardStream(stream.data());
    // MakeNewBoard and deserialization may consume RNG values.
    if (!InFight() || !_side.Restore())
        return false;
    auto* board = AGetMainObject();
    return board->Scene() == _scene && board->GameClock() == _tick
        && board->Wave() == _wave && board->Sun() == _sun;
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
