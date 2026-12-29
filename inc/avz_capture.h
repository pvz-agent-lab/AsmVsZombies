// Optional EN 1051 game-thread presentation. No hooks or work in headless runs.
#ifndef AVZ_CAPTURE_H
#define AVZ_CAPTURE_H

#include <cstring>
#include <vector>
#include "avz_branch.h"
#include "avz_asm.h"

// masked-clear-v1. Never repair a control change, even if the status is clear.
inline bool AFinishFightFp(AFightFpFlags& raw) {
    if (!AClearFightFpFlags(&raw)) return false;
    uint16_t control, status;
    uint32_t csr;
    asm volatile("fnstcw %0; fnstsw %1; stmxcsr %2"
        : "=m"(control), "=m"(status), "=m"(csr));
    return control == 0x027f && !(status & 63) && csr == 0x1f80;
}

struct AFightDrawOptions {
    bool hideFog = false;
    bool hideDrops = false;
    bool hideSun = false;

    constexpr bool HideItem(int type) const noexcept {
        // Silver, gold, diamond / normal, small, large sun.
        return (hideDrops && type >= 1 && type <= 3)
            || (hideSun && type >= 4 && type <= 6);
    }
};

class AControlledDraw {
    // Same EN 1051 DrawDirtyStuff slot as avz_painter.cpp. Let the original
    // caller present normally. Only acknowledge a successful draw after the
    // caller has returned to the next update boundary on this game thread.
    using Draw = bool (__attribute__((thiscall)) *)(void*);
    static inline AControlledDraw* owner = nullptr;
    static constexpr uintptr_t drawAddress = 0x54c650;
    static constexpr uintptr_t slotAddress = 0x667d0c;
    void* mainFiber = nullptr;
    void* fightFiber = nullptr;
    void (*run)() = nullptr;
    bool waiting = false;
    bool drawn = false;
    uint32_t initialCrt = 0;
    bool crtReady = false;
    int tick = -1;
    AMainObject* board = nullptr;
    AFightDrawOptions options;
    std::vector<AItem*> hidden;

    // Only valid on the game thread inside DrawDirtyStuff, never across a
    // fiber switch or an update. Save the actual opacity of each fog cell.
    class Layers {
        AControlledDraw& draw;
        int* fog = nullptr;
        int alpha[9 * 7];
    public:
        explicit Layers(AControlledDraw& self) : draw(self) {
            auto* b = draw.board;
            if (draw.options.hideFog && b->Scene() == 3) {
                fog = b->MVal<int*>(0x4c8);
                std::memcpy(alpha, fog, sizeof alpha);
                std::memset(fog, 0, sizeof alpha);
            }
            if (!draw.options.hideDrops && !draw.options.hideSun) return;
            for (int i = 0; i < b->ItemCountMax(); ++i) {
                auto& item = b->ItemArray()[i];
                if (item.IsDisappeared() || !draw.options.HideItem(item.Type())) continue;
                if (item.MRef<bool>(0x18)) {
                    draw.hidden.push_back(&item);
                    item.MRef<bool>(0x18) = false;
                }
            }
        }

        ~Layers() {
            for (auto* item : draw.hidden) item->MRef<bool>(0x18) = true;
            draw.hidden.clear();
            if (fog) std::memcpy(fog, alpha, sizeof alpha);
        }
    };

    static bool __fastcall Observe(void* app, void*) {
        auto* self = owner;
        auto draw = reinterpret_cast<Draw>(drawAddress);
        if (!self || !self->waiting || app != AGetPvzBase()
                || self->board != AGetMainObject() || self->board->GameClock() != self->tick)
            return draw(app);
        Layers scoped(*self);
        bool result = draw(app);
        if (result && self->board == AGetMainObject() && self->board->GameClock() == self->tick)
            self->drawn = true;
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

    static void WINAPI Fight(void* data) {
        auto* self = static_cast<AControlledDraw*>(data);
        // Wine can allocate a fresh CRT data block for the new fiber.
        self->crtReady = AWriteEngineCrtRand(self->initialCrt) == self->initialCrt;
        if (self->crtReady) self->run();
        self->run = nullptr;
        SwitchToFiber(self->mainFiber);
    }

public:
    AControlledDraw() = default;
    AControlledDraw(const AControlledDraw&) = delete;
    AControlledDraw& operator=(const AControlledDraw&) = delete;
    bool Active() const { return run != nullptr; }

    // Called instead of the ordinary update while replay owns this thread.
    bool Resume() {
        if (!run || owner != this || GetCurrentFiber() != mainFiber) return false;
        SwitchToFiber(fightFiber);
        if (run) return true;
        DeleteFiber(fightFiber);
        owner = nullptr;
        bool ok = ChangeSlot(reinterpret_cast<uintptr_t>(&Observe), drawAddress);
        return ConvertFiberToThread() && ok && crtReady;
    }

    bool Start(void (*entry)()) {
        if (owner || !entry || !AGetPvzBase() || !AIsRngLayoutValid()
                || *reinterpret_cast<uintptr_t*>(AGetPvzBase()) > slotAddress
                || slotAddress - *reinterpret_cast<uintptr_t*>(AGetPvzBase()) > 0x400)
            return false;
        initialCrt = AGetEngineCrtRand();
        mainFiber = ConvertThreadToFiber(nullptr);
        if (!mainFiber) return false;
        // No FLOAT_SWITCH: the fight must see flags raised by the game loop.
        fightFiber = CreateFiber(0, Fight, this);
        if (!fightFiber || !ChangeSlot(drawAddress, reinterpret_cast<uintptr_t>(&Observe))) {
            if (fightFiber) DeleteFiber(fightFiber);
            ConvertFiberToThread();
            return false;
        }
        owner = this;
        run = entry;
        return Resume();
    }

    // Each hand-off, including retries, is a separate FP boundary.
    bool Present(int target, void (*report)(int, AFightFpFlags), AFightDrawOptions layers = {}) {
        if (owner != this || GetCurrentFiber() != fightFiber) return false;
        board = AGetMainObject();
        tick = target;
        if (!board || board->GameClock() != tick) return false;
        options = layers;
        if (layers.hideDrops || layers.hideSun) {
            if (board->ItemCountMax() < 0 || board->ItemCountMax() > board->ItemLimit())
                return false;
            hidden.reserve(board->ItemCountMax());
        }
        waiting = true;
        drawn = false;
        DWORD start = GetTickCount();
        do {
            SwitchToFiber(mainFiber);
            AFightFpFlags raw{};
            bool ok = AFinishFightFp(raw);
            if (report) report(tick, raw);
            if (!ok || AGetMainObject() != board || board->GameClock() != tick) {
                waiting = false;
                return false;
            }
        } while (!drawn && GetTickCount() - start < 2000);
        waiting = false;
        return drawn;
    }
};

// Client coordinates only. Caller supplies an 800*600*4 byte BGRA buffer.
inline bool AReadFightPixels(int tick, unsigned char (&bgra)[800 * 600 * 4]) {
    if (!AGetMainObject() || AGetMainObject()->GameClock() != tick) return false;
    HWND window = AGetPvzBase()->Hwnd();
    RECT rect;
    if (!window || !GetClientRect(window, &rect) || rect.right != 800 || rect.bottom != 600)
        return false;
    HDC source = GetDC(window);
    if (!source) return false;
    HDC dest = CreateCompatibleDC(source);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), 800, -600, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(source, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = bitmap && dest ? SelectObject(dest, bitmap) : nullptr;
    bool ok = old && old != HGDI_ERROR && BitBlt(dest, 0, 0, 800, 600, source, 0, 0, SRCCOPY)
        && GdiFlush() && AGetMainObject()->GameClock() == tick;
    if (ok) std::memcpy(bgra, bits, sizeof bgra);
    if (old && old != HGDI_ERROR) SelectObject(dest, old);
    if (bitmap) DeleteObject(bitmap);
    if (dest) DeleteDC(dest);
    ReleaseDC(window, source);
    return ok;
}
#endif
