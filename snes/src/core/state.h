// Save states. An object is stored as the bytes of its plain members; pointers, references and fixed data stay as they
// are. A state therefore belongs to the build that wrote it: Snes::loadState() checks the layout and refuses others.
#pragma once
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>
namespace snes {
struct State {
    std::vector<uint8_t> d; size_t at = 0; bool saving = true, ok = true;
    void raw(void* p, size_t n) {
        if (saving) { const auto* b = static_cast<const uint8_t*>(p); d.insert(d.end(), b, b + n); return; }
        if (!ok || n > d.size() - at) { ok = false; return; } memcpy(p, &d[at], n); at += n;
    }
    template <class T> void vec(std::vector<T>& v, bool anySize = false) {
        uint64_t n = v.size(); raw(&n, 8); if (!ok) return; if (n != v.size()) { if (!anySize || n > 1 << 24) { ok = false; return; } v.resize(size_t(n)); } if (n) raw(v.data(), size_t(n) * sizeof(T));
    }
    template <class T> static constexpr bool isVec = false;
    template <class T> static constexpr bool isVec<std::vector<T>> = true;
    // Everything in o from the member first to its end. Of the members in skip, which must come in the order they are
    // declared in, vectors are stored by content and the rest not at all.
    template <class O, class F, class... K> void tail(O& o, F& first, K&... skip) {
        auto* p = reinterpret_cast<uint8_t*>(&first); auto* const e = reinterpret_cast<uint8_t*>(&o) + sizeof(O);
        auto one = [&](auto& k) { auto* q = reinterpret_cast<uint8_t*>(&k); if (q < p || q > e) { ok = false; return; } raw(p, size_t(q - p)); p = q + sizeof(k); };
        (one(skip), ...); raw(p, size_t(e - p));
        auto two = [&](auto& k) { if constexpr (isVec<std::remove_cvref_t<decltype(k)>>) vec(k, true); }; (two(skip), ...);
    }
};
}
