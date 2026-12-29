// i686, no game needed. Exercise real FP registers under the worker's Wine.
#include "avz_draw.h"
#include <cstdio>

static void setFp(uint16_t control, uint32_t csr) {
    asm volatile("fnclex; fldcw %0; ldmxcsr %1" : : "m"(control), "m"(csr) : "memory");
}

int main() {
    uint16_t oldControl;
    uint32_t oldCsr;
    asm volatile("fnstcw %0; stmxcsr %1" : "=m"(oldControl), "=m"(oldCsr));
    AFightFpFlags raw{};
    setFp(0x027f, 0x1fa0);
    double value = 1.5;
    asm volatile("fldl %0; frndint; fstp %%st(0)" : : "m"(value) : "memory");
    bool ok = AFinishFightFp(raw) && raw.x87 == 32 && raw.mxcsr == 32;
    ok = ok && AFinishFightFp(raw) && !raw.x87 && !raw.mxcsr;
    struct Case { const char* name; uint16_t control; uint32_t csr; };
    Case cases[] = {
        {"x87 precision", 0x037f, 0x1f80}, {"x87 rounding", 0x067f, 0x1f80},
        {"x87 mask", 0x027e, 0x1f80}, {"SSE rounding", 0x027f, 0x3f80},
        {"SSE mask", 0x027f, 0x1f00}, {"FTZ", 0x027f, 0x9f80},
        {"DAZ", 0x027f, 0x1fc0},
    };
    for (auto c : cases) {
        setFp(c.control, c.csr);
        bool accepted = AFinishFightFp(raw);
        setFp(0x027f, 0x1f80);
        if (accepted) {
            std::printf("unexpected acceptance: %s\n", c.name);
            ok = false;
        }
    }
    setFp(oldControl, oldCsr);
    std::printf("masked-clear-v1: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
