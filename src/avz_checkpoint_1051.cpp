#include "avz_branch.h"
#include "avz_foley_1051.h"
#include "avz_slots_1051.h"
#include <cstring>
#include <vector>

namespace {
using avz::en1051::LoopReferences;
using avz::en1051::PlayingSong;

namespace slots = avz::en1051::slots;

// Read only this instance's anchors. Neither the serialized dictionary nor a
// stale parent pointer is ever used as an address to read from.
bool LocalRoots(slots::Roots& roots) {
    auto* app = AGetPvzBase();
    auto* holder = app->AnimationMain()->MPtr(0);
    const auto* table = AMPtr<uint32_t>(0x6a9ec0 + 0x4c); // SyncParticleDef
    if (!table || !holder)
        return false;
    roots[slots::App] = reinterpret_cast<uintptr_t>(app);
    roots[slots::Board] = reinterpret_cast<uintptr_t>(AGetMainObject());
    roots[slots::Holder] = reinterpret_cast<uintptr_t>(holder);
    roots[slots::Systems] = holder->MRef<uint32_t>(0);
    roots[slots::Emitters] = holder->MRef<uint32_t>(0x1c);
    roots[slots::Definitions] = reinterpret_cast<uintptr_t>(table);
    for (size_t i = 0; i < std::size(slots::Counts); ++i) {
        if (table[2*i+1] != slots::Counts[i])
            return false;
        roots[slots::Arrays+i] = table[2*i];
    }
    return true;
}

// Check the native result, including every byte of the relocated free
// records. Occupied payloads are fixed by SyncBoard/FixBoardAfterLoad.
bool CheckSlots(const std::vector<uint8_t>& scratch) {
    auto* board = AGetMainObject();
    auto* holder = AGetPvzBase()->AnimationMain()->MPtr(0);
    const uint8_t* p = scratch.data()+4+0x564c; // preflighted by slots::Bind
    for (int k = 0; k < 9; ++k) {
        auto* pool = k < 6 ? board->MVal(0x90+k*0x1c) : holder->MVal((k-6)*0x1c);
        uint32_t n = slots::Read(p+4), size = slots::Read(p+12);
        if (pool->MRef<uint32_t>(4) != n || pool->MRef<uint32_t>(12) != slots::Read(p)
            || pool->MRef<uint32_t>(16) != slots::Read(p+8))
            return false;
        p += 16;
        auto* data = pool->MPtr<uint8_t>(0);
        uint32_t stride = n ? size/n : 0;
        for (uint32_t i = 0; i < n; ++i) {
            auto* row = p+i*stride;
            auto* local = data+i*stride;
            uint32_t off = stride-(k == 3 ? 8 : 4);
            uint32_t id = slots::Read(row+off);
            if (slots::Read(local+off) != id || (!(id >> 16) && std::memcmp(local, row, stride)))
                return false;
        }
        p += size;
    }
    return true;
}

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

// EffectSystem belongs to the App. A new Board reuses its holders and can
// allocate effects during load. A stale Plant particle ID can then resolve
// to an unrelated live system if the receiver supplies the next generation.
std::array<uint32_t*, 5> EffectKeys() {
    auto* effects = AGetPvzBase()->AnimationMain();
    auto* particles = effects->MPtr(0x0);
    // Three consecutive 0x1c-byte DataArrays in the particle holder.
    // Trail and attachment holders each start with their own DataArray.
    return {&particles->MRef<uint32_t>(0x14), &particles->MRef<uint32_t>(0x30),
        &particles->MRef<uint32_t>(0x4c), &effects->MRef<uint32_t>(0x4, 0x14),
        &effects->MRef<uint32_t>(0xc, 0x14)};
}

// The board stream and App's sound manager have different lifetimes.
// Jack and Digger use a per-zombie ownership bit. Dancers share a channel.
constexpr int Channels[] = {AAsm::JACK_MUSIC_IDX, AAsm::DIGGER_MUSIC_IDX, AAsm::MJ_MUSIC_IDX};

struct LoopOwner {
    uint32_t id;
    int type;
    bool playing;
    bool operator==(const LoopOwner&) const = default;
};

struct Audio {
    std::array<int, std::size(Channels)> refs {};
    std::vector<LoopOwner> owners;
    bool operator==(const Audio&) const = default;

    static Audio Read(AMainObject* board) {
        Audio value;
        for (std::size_t i = 0; i < value.refs.size(); ++i)
            value.refs[i] = LoopReferences(Channels[i]);
        for (int i = 0; i < board->ZombieCountMax(); ++i) {
            auto& z = board->ZombieArray()[i];
            if (!z.IsDisappeared() && (z.Type() == AXC_15 || z.Type() == AKG_17))
                value.owners.push_back({z.Id(), z.Type(), PlayingSong(z)});
        }
        return value;
    }

    bool Reconcile(AMainObject* board, ACheckpointAudit& audit) const {
        // Validate *all* identities before changing anything. DataArray slot
        // order is part of the EN 1051 checkpoint contract.
        const auto loaded = Read(board);
        audit.stage = "owners";
        if (owners.size() != loaded.owners.size())
            return false;
        for (std::size_t i = 0; i < owners.size(); ++i) {
            if (loaded.owners[i].id != owners[i].id || loaded.owners[i].type != owners[i].type)
                return false;
        }
        audit.stage = "channels";
        for (std::size_t i = 0; i < refs.size(); ++i) {
            const int sound = Channels[i];
            int count = loaded.refs[i];
            if (count == refs[i])
                continue;
            audit.channelMask |= 1u << i;
            // A mixer can refuse to start a sound. Do not spin or overwrite
            // manager memory when a native call fails to account for one owner.
            if (count < 0 || refs[i] < 0)
                return false;
            while (count != refs[i]) {
                if (count < refs[i]) {
                    AAsm::PlayFoleyPitch(sound);
                    ++count;
                } else {
                    AAsm::StopFoley(sound);
                    --count;
                }
                if (LoopReferences(sound) != count)
                    return false;
            }
        }
        audit.stage = "loop_flags";
        std::size_t index = 0;
        for (int i = 0; i < board->ZombieCountMax(); ++i) {
            auto& z = board->ZombieArray()[i];
            if (z.IsDisappeared() || (z.Type() != AXC_15 && z.Type() != AKG_17))
                continue;
            if (index >= owners.size() || z.Id() != owners[index].id || z.Type() != owners[index].type)
                return false;
            if (PlayingSong(z) != owners[index].playing) {
                ++audit.loopChanges;
                PlayingSong(z) = owners[index].playing;
            }
            ++index;
        }
        return Read(board) == *this;
    }
};

struct Boundary {
    int scene, tick, wave, sun, rounds;
    static Boundary Read(AMainObject* b) {
        return {b->Scene(), b->GameClock(), b->Wave(), b->Sun(), b->CompletedRounds()};
    }
    bool operator==(const Boundary&) const = default;
};
}

AFightSideState AFightSideState::Read() {
    auto* app = AGetPvzBase();
    AFightSideState s {AGetMTRand(), AGetEngineCrtRand(), app->MjClock(), app->AppUpdateCount(), 0, 0};
    asm volatile("fnstcw %0" : "=m"(s.x87Control));
    asm volatile("stmxcsr %0" : "=m"(s.mxcsr));
    auto keys = PoolKeys();
    for (std::size_t i = 0; i < keys.size(); ++i)
        s.poolKeys[i] = *keys[i];
    auto effects = EffectKeys();
    for (std::size_t i = 0; i < effects.size(); ++i)
        s.effectKeys[i] = *effects[i];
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
    auto effects = EffectKeys();
    for (std::size_t i = 0; i < effects.size(); ++i)
        *effects[i] = effectKeys[i];
    if (AWriteEngineCrtRand(crt) != crt || app->WriteMjClock(mj) != mj
        || app->WriteAppUpdateCount(appUpdates) != appUpdates)
        return false;
    asm volatile("fldcw %0" : : "m"(x87Control) : "memory");
    asm volatile("ldmxcsr %0" : : "m"(mxcsr) : "memory");
    return Read() == *this;
}

struct ALiveCheckpoint::Snapshot {
    Boundary boundary;
    AFightSideState side;
    Audio audio;
    slots::Roots roots {};
    std::array<uint32_t, 9> header {};
    std::vector<uint8_t> bytes;
};

ALiveCheckpoint::ALiveCheckpoint() = default;
ALiveCheckpoint::~ALiveCheckpoint() = default;

std::size_t ALiveCheckpoint::BoardBytes() const {
    return _snapshot ? _snapshot->bytes.size() : 0;
}

bool ALiveCheckpoint::CaptureState(AMainObject* board) {
    static_assert(sizeof(void*) == 4, "EN 1051 requires a 32-bit build");
    auto savedState = std::make_unique<Snapshot>();
    savedState->boundary = Boundary::Read(board);
    savedState->side = AFightSideState::Read();
    savedState->audio = Audio::Read(board);
    if (savedState->side.mt.cursor > AMTRand::WORD_COUNT)
        return false;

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
        std::memcpy(savedState->header.data(), saved.p, sizeof(savedState->header));
        const auto begin = savedState->header[2], end = savedState->header[3], capacity = savedState->header[4];
        if (!begin || end <= begin || end > capacity || end - begin > 16 * 1024 * 1024)
            return false;
        const auto* data = reinterpret_cast<const uint8_t*>(begin);
        savedState->bytes.assign(data, data + (end - begin));
        savedState->header[2] = savedState->header[3] = savedState->header[4] = 0;
    }
    // Capture itself must be observationally inert, including disposal of
    // the engine stream. Do not publish a partially verified checkpoint.
    if (AGetMainObject() != board || AGetPvzBase()->GameUi() != AAsm::PLAYING || board->GamePaused()
        || Boundary::Read(board) != savedState->boundary || Audio::Read(board) != savedState->audio
        || AFightSideState::Read() != savedState->side)
        return false;
    if (!LocalRoots(savedState->roots) || !slots::Bind(savedState->bytes, savedState->roots))
        return false;
    _snapshot = std::move(savedState);
    return true;
}

bool ALiveCheckpoint::RestoreState(bool afterLoss, ACheckpointAudit& audit) const {
    const auto& snapshot = *_snapshot;
    if (AGetMainObject()->Scene() != snapshot.boundary.scene)
        return false;

    // The reader mutates its cursor. Supply fresh storage on every load.
    auto stream = snapshot.header;
    auto scratch = snapshot.bytes;
    stream[2] = reinterpret_cast<uintptr_t>(scratch.data());
    stream[3] = stream[4] = stream[2] + scratch.size();
    if (afterLoss)
        _owner->GameUi() = AAsm::PLAYING;
    audit.stage = "board";
    AAsm::MakeNewBoard();
    audit.stage = "slot_bindings";
    slots::Roots local;
    if (!LocalRoots(local) || !slots::Bind(scratch, snapshot.roots, &local))
        return false;
    audit.stage = "board";
    AAsm::ReadBoardStream(stream.data());
    slots::Roots check;
    if (!LocalRoots(check) || check != local || !CheckSlots(scratch))
        return false;
    auto* board = AGetMainObject();
    if (!board || AGetPvzBase() != _owner || _owner->GameUi() != AAsm::PLAYING || board->GamePaused()
        || Boundary::Read(board) != snapshot.boundary)
        return false;
    const auto loaded = AFightSideState::Read();
    audit.rngChanged = loaded.mt != snapshot.side.mt || loaded.crt != snapshot.side.crt;
    audit.clocksChanged = loaded.mj != snapshot.side.mj || loaded.appUpdates != snapshot.side.appUpdates;
    audit.poolsChanged = loaded.poolKeys != snapshot.side.poolKeys
        || loaded.effectKeys != snapshot.side.effectKeys;
    audit.fpChanged = loaded.x87Control != snapshot.side.x87Control || loaded.mxcsr != snapshot.side.mxcsr;
    if (!snapshot.audio.Reconcile(board, audit))
        return false;
    // Always restore RNG, clocks, allocator generations and FP last. Both the
    // board reader and audio calls can have consumed draws.
    audit.stage = "side_state";
    if (!snapshot.side.Restore())
        return false;
    audit.stage = "readback";
    if (AGetMainObject() != board || Boundary::Read(board) != snapshot.boundary
        || Audio::Read(board) != snapshot.audio || AFightSideState::Read() != snapshot.side)
        return false;
    audit.stage = "verified";
    return true;
}

// Same-build little endian stream. RF01 carries private relocation bases,
// never loadable handles, C++ object layout, padding or vector storage.
namespace {
constexpr uint32_t SnapshotFormat = 0x315a5650; // PVZ1
template<class T>
bool Field(std::FILE* f, T& value, bool writing) {
    return writing ? std::fwrite(&value, sizeof(value), 1, f) == 1
                   : std::fread(&value, sizeof(value), 1, f) == 1;
}

bool Transfer(std::FILE* f, auto& s, bool writing) {
    auto io = [&](auto& field) { return Field(f, field, writing); };
    uint32_t magic = SnapshotFormat;
    uint32_t owners = s.audio.owners.size(), bytes = s.bytes.size();
    auto& a = s.side;
    auto& b = s.boundary;
    if (!io(magic) || magic != SnapshotFormat || !io(bytes) || !bytes || bytes > 16*1024*1024 ||
        !io(owners) || owners > bytes || !io(b.scene) || !io(b.tick) || !io(b.wave) ||
        !io(b.sun) || !io(b.rounds) || !io(a.mt.words) || !io(a.mt.cursor) ||
        !io(a.crt) || !io(a.mj) || !io(a.appUpdates) || !io(a.x87Control) ||
        !io(a.mxcsr) || !io(a.poolKeys) || !io(s.audio.refs) || !io(s.header) ||
        s.header[2] || s.header[3] || s.header[4] || a.mt.cursor > AMTRand::WORD_COUNT ||
        (a.mxcsr & 0xffff0000u) || (a.mxcsr & 0x1f80u) != 0x1f80u ||
        (a.x87Control & 0x3fu) != 0x3fu)
        return false;
    if (!writing) {
        s.audio.owners.resize(owners);
        s.bytes.resize(bytes);
    }
    for (auto& o : s.audio.owners) {
        uint8_t playing = o.playing;
        if (!io(o.id) || !io(o.type) || !io(playing) || playing > 1)
            return false;
        if (!writing) o.playing = playing != 0;
    }
    // Mandatory same-build extension after the variable-length owners.
    // Never infer generations from live IDs or fall back to receiver state.
    constexpr uint32_t EffectFormat = 0x31305846; // FX01
    uint32_t effects = EffectFormat;
    if (!io(effects) || effects != EffectFormat || !io(a.effectKeys))
        return false;
    for (auto key : a.effectKeys)
        if (!key || key > 0xffff)
            return false;
    // Required even for a root with no live particle systems. Source values
    // are opaque evidence, never the destination of a memory access.
    constexpr uint32_t ReferenceFormat = 0x31304652; // RF01
    uint32_t references = ReferenceFormat;
    if (!io(references) || references != ReferenceFormat || !io(s.roots))
        return false;
    if (writing)
        return std::fwrite(s.bytes.data(), 1, bytes, f) == bytes;
    return std::fread(s.bytes.data(), 1, bytes, f) == bytes &&
           std::fgetc(f) == EOF && std::feof(f) && !std::ferror(f);
}
}

bool ALiveCheckpoint::WriteSnapshot(std::FILE* out) const {
    return out && _snapshot && _thread == GetCurrentThreadId() && _owner == AGetPvzBase()
        && Transfer(out, *_snapshot, true);
}

bool ALiveCheckpoint::ReadSnapshot(std::FILE* in) {
    if (!in || _owner || _snapshot || !AIsRngLayoutValid() || !AGetMainObject())
        return false;
    auto snapshot = std::make_unique<Snapshot>();
    if (!Transfer(in, *snapshot, false) || !slots::Bind(snapshot->bytes, snapshot->roots)
        || snapshot->boundary.scene != AGetMainObject()->Scene())
        return false;
    _owner = AGetPvzBase();
    _thread = GetCurrentThreadId();
    _snapshot = std::move(snapshot);
    return true;
}
