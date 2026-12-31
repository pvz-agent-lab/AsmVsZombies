// EN 1051, trusted same-build checkpoints only. Never follow a serialized
// address. A source address is meaningful only in its typed source arena.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace avz::en1051::slots {
using Word = uint32_t;
constexpr Word Stride = 356;
// EN 1051 pack, in loader order (PVZ-101). Verify against the running table.
constexpr Word Counts[] = {
    1, 1, 1, 1, 3, 4, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 3, 1,
    1, 1, 1, 3, 1, 1, 1, 1, 2, 1, 11, 1, 2, 2, 2, 1, 1, 2, 1, 2,
    1, 2, 2, 2, 2, 2, 2, 13, 5, 1, 2, 1, 1, 2, 1, 1, 1, 2, 1, 2,
    8, 2, 2, 6, 6, 6, 2, 2, 1, 1, 3, 2, 1, 1, 1, 2, 1, 1, 1, 2,
    5, 1, 2, 1, 1, 2, 2, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 2, 1, 1,
    1, 11, 2, 3, 1, 1,
};
enum Anchor { App, Board, Holder, Systems, Emitters, Definitions, Arrays };
using Roots = std::array<Word, Arrays + std::size(Counts)>;

inline Word Read(const uint8_t* p) {
    Word v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

struct Pool {
    uint8_t* rows;
    Word width, n, used;
    uint8_t* At(Word i) const { return rows + i * width; }
    Word Id(Word i) const { return Read(At(i) + width - (width == 216 ? 8 : 4)); }
    bool Owns(Word id) const {
        Word i = id & 65535;
        return (id >> 16) && i < n && Id(i) == id;
    }
    bool Valid(Word head) const {
        if (n > 65535 || used > n)
            return false;
        Word live = 0;
        for (Word i = 0; i < n; ++i) {
            Word id = Id(i);
            if (id >> 16) {
                if ((id & 65535) != i)
                    return false;
                ++live;
            }
        }
        // A cycle cannot reach the terminal index in exactly n-used hops.
        for (Word i = used; i < n; ++i) {
            if (head >= n)
                return false;
            head = Id(head);
        }
        return head == n && live == used;
    }
};

inline bool ValidRoots(const Roots& r, Word systems, Word emitters) {
    using Range = std::pair<uint64_t, uint64_t>;
    std::array<Range, std::tuple_size_v<Roots>> spans;
    for (Word i = 0; i < r.size(); ++i) {
        Word size = i >= Arrays ? Counts[i-Arrays]*Stride :
            i == Definitions ? 8*std::size(Counts) : i == Holder ? 0x6c :
            i == Systems ? std::max(1u, systems)*44 :
            i == Emitters ? std::max(1u, emitters)*176 : 4;
        uint64_t end = uint64_t(r[i])+size;
        if (!r[i] || r[i]%4 || end > (uint64_t(1)<<32))
            return false;
        spans[i] = {r[i], end};
    }
    std::sort(spans.begin(), spans.end());
    for (Word i = 1; i < spans.size(); ++i)
        if (spans[i-1].second > spans[i].first)
            return false;
    return true;
}

// Native SyncParticleSystem/Emitter use the low half of IDs. Reject a bad
// edge *before* passing it to the game, including duplicate/orphan children.
inline bool Graph(const Roots& r, Pool sy, Pool em, Pool pt, const uint8_t* p, const uint8_t* end) {
    auto take = [&]() -> Word {
        if (end-p < 4)
            return ~0u;
        Word value = Read(p);
        p += 4;
        return value;
    };
    std::vector<bool> seenE(em.n), seenP(pt.n);
    Word emitters = 0, particles = 0;
    for (Word i = 0; i < sy.n; ++i) {
        if (!(sy.Id(i) >> 16))
            continue;
        Word type = take(), count = take();
        if (type >= std::size(Counts) || type != Read(sy.At(i)) ||
            count != Read(sy.At(i)+20) || count > em.used-emitters)
            return false;
        emitters += count;
        // SyncList writes ALL of the IDs before any emitter payload.
        const uint8_t* links = p;
        for (Word j = 0; j < count; ++j) {
            if (take() != 4)
                return false;
            Word id = take(), e = id & 65535;
            if (!em.Owns(id) || seenE[e] || Read(em.At(e)+4) != r[Systems]+44*i)
                return false;
            seenE[e] = true;
        }
        for (Word j = 0; j < count; ++j) {
            Word e = Read(links+8*j+4) & 65535;
            Word index = take(), image = take(), num = take();
            if (index >= Counts[type] || Read(em.At(e)) != r[Arrays+type]+index*Stride ||
                image > 626 || (image == 626) != (Read(em.At(e)+84) == 0) ||
                num != Read(em.At(e)+16) || num > pt.used-particles)
                return false;
            particles += num;
            for (Word k = 0; k < num; ++k) {
                if (take() != 4)
                    return false;
                Word pid = take(), slot = pid & 65535;
                if (!pt.Owns(pid) || seenP[slot] || Read(pt.At(slot)) != r[Emitters]+176*e)
                    return false;
                seenP[slot] = true;
            }
        }
    }
    return emitters == em.used && particles == pt.used;
}

// With dst == nullptr this is a read-only preflight. Otherwise modify only
// the disposable scratch buffer, before SyncBoard can traverse anything.
// Native fixups still own occupied slots (including dead-but-allocated IDs).
inline bool Bind(std::vector<uint8_t>& bytes, const Roots& src, const Roots* dst = nullptr) {
    if (bytes.size() < 4+0x564c || Read(bytes.data()) != 0x564c)
        return false;
    auto* p = bytes.data()+4+0x564c;
    auto* end = bytes.data()+bytes.size();
    // Fixed tail follows all variable-length effect lists and tracks.
    if (bytes.size() < 2056 || Read(end-2056) != 76 || Read(end-2052) != src[App] ||
        Read(end-2048) != src[Board] || Read(end-1128) != 848 ||
        Read(end-1124) != src[App] || Read(end-1120) != src[Board] || Read(end-4) != 0xfeeddead)
        return false;
    end -= 2056;
    if (p > end)
        return false;
    Pool pools[12] {};
    constexpr Word widths[] = {348,332,148,216,72,236,44,176,160,160,236,780};
    for (Word k = 0; k < 12; ++k) {
        if (end-p < 16)
            return false;
        Word head = Read(p), n = Read(p+4), used = Read(p+8), size = Read(p+12);
        p += 16;
        if (size > size_t(end-p) || n > 65535 || size != n*widths[k])
            return false;
        pools[k] = {p, widths[k], n, used};
        if (!pools[k].Valid(head))
            return false;
        p += size;
    }
    auto sy = pools[6], em = pools[7], pt = pools[8];
    if (!ValidRoots(src, sy.n, em.n) || (dst && !ValidRoots(*dst, sy.n, em.n))
        || !Graph(src, sy, em, pt, p, end))
        return false;
    for (Word k = 0; k <= 8; ++k) {
        auto& pool = pools[k];
        for (Word i = 0; i < pool.n; ++i) {
            auto* row = pool.At(i);
            const bool free = !(pool.Id(i) >> 16);
            auto bind = [&](Word off, Word anchor, Word delta = 0) {
                if (Read(row+off) != src[anchor]+delta)
                    return false;
                if (dst && free) {
                    Word local = (*dst)[anchor]+delta;
                    std::memcpy(row+off, &local, 4);
                }
                return true;
            };
            if (k < 6) {
                if (!bind(0, App) || !bind(4, Board))
                    return false;
            } else if (k == 6) {
                Word type = Read(row);
                if (type >= std::size(Counts) || !bind(4, Definitions, 8*type) ||
                    !bind(8, Holder) || !bind(24, Holder, 0x68))
                    return false;
            } else if (k == 7) {
                // A freed emitter's former parent slot may have been reused.
                // Resolve its definition independently, never via that slot.
                Word delta = Read(row)-src[Arrays], kind = 0;
                while (delta >= Counts[kind]*Stride) {
                    if (++kind == std::size(Counts))
                        return false;
                    delta = Read(row)-src[Arrays+kind];
                }
                if (delta%Stride || !bind(0, Arrays+kind, delta) || !bind(20, Holder, 0x54))
                    return false;
            }
            if (k == 7 || k == 8) {
                // Storage identity only. Do not resurrect or follow a weak edge.
                Word off = k == 7 ? 4 : 0;
                Word anchor = k == 7 ? Systems : Emitters;
                Word delta = Read(row+off)-src[anchor];
                auto& parent = pools[k-1];
                if (delta%parent.width || delta/parent.width >= parent.n || !bind(off, anchor, delta))
                    return false;
            }
            if (free && (k == 6 || k == 7)) {
                auto* list = row+(k == 6 ? 12 : 8);
                if (Read(list) || Read(list+4) || Read(list+8))
                    return false;
            }
        }
    }
    return true;
}
} // namespace avz::en1051::slots
