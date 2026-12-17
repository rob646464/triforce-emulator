#include "chip.h"
#include <atomic>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

#define SW_INLINE __attribute__((always_inline)) inline
namespace sw {

namespace {
template <class T> bool rd(std::ifstream& f, T& v) { return bool(f.read(reinterpret_cast<char*>(&v), sizeof v)); }
constexpr uint32_t kOnBit = 0x80000000u;
#ifndef SW_PREFETCH
#define SW_PREFETCH 8
#endif
constexpr uint32_t kPrefetch = SW_PREFETCH;   // list entries to prefetch ahead
}

bool Chip::load(const std::string& path, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (err) *err = "cannot open " + path; return false; }
    char magic[4];
    f.read(magic, 4);
    if (memcmp(magic, "NETL", 4) != 0) { if (err) *err = "bad magic in " + path; return false; }
    uint32_t ver, n, nt, gnd, pwr, nconf; uint8_t mode;
    rd(f, ver); rd(f, n); rd(f, nt); rd(f, gnd); rd(f, pwr); rd(f, mode); rd(f, nconf);
    areaMode_ = mode != 0;
    std::vector<uint8_t> conflict(n, 0);
    anyConflict_ = false;
    for (uint32_t i = 0; i < nconf; i++) { uint32_t c; rd(f, c); if (c < n) conflict[c] = 1; anyConflict_ = true; }
    std::vector<uint8_t> pullE(n);       // external order
    std::vector<uint64_t> areaE(n);
    exists_.resize(n);
    for (uint32_t i = 0; i < n; i++) {
        uint8_t e, p; uint64_t a;
        rd(f, e); rd(f, p); rd(f, a);
        exists_[i] = e; pullE[i] = p; areaE[i] = a;
    }
    tGate_.resize(nt); tC1_.resize(nt); tC2_.resize(nt);
    for (uint32_t i = 0; i < nt; i++) {
        uint32_t g, c1, c2; uint8_t w;
        rd(f, g); rd(f, c1); rd(f, c2); rd(f, w);
        tGate_[i] = g; tC1_[i] = c1; tC2_[i] = c2;
    }
    uint32_t nn; rd(f, nn);
    names_.clear();
    for (uint32_t i = 0; i < nn; i++) {
        uint16_t len; rd(f, len);
        std::string s(len, '\0'); f.read(s.data(), len);
        uint32_t node; rd(f, node);
        names_[s] = node;
    }
    if (!f) { if (err) *err = "truncated " + path; return false; }
    // The fast paths treat the rails specially; they must not carry flags the
    // reference would read from them, and per-node tables have fixed widths.
    auto fail = [&](const char* why) { if (err) *err = std::string(why) + " in " + path; return false; };
    if (gnd >= n || pwr >= n || gnd == pwr) return fail("bad rails");
    if (conflict[gnd] || conflict[pwr] || pullE[gnd] || pullE[pwr]) return fail("flags on a rail");
    for (uint32_t i = 0; i < n; i++) if (pullE[i] > 1) return fail("pull-up byte not 0/1");
    for (uint32_t t = 0; t < nt; t++) if (tGate_[t] >= n || tC1_[t] >= n || tC2_[t] >= n) return fail("bad transistor");
    gndExt_ = gnd; pwrExt_ = pwr;
    auto isRailE = [&](NodeId x) { return x == gnd || x == pwr; };

    // CSR: c1c2s (external ids). JS pushes to nodes[c1] then nodes[c2] per transistor.
    std::vector<uint32_t> cnt(n + 1, 0);
    for (uint32_t t = 0; t < nt; t++) { cnt[tC1_[t]]++; cnt[tC2_[t]]++; }
    edgeStart_.assign(n + 1, 0);
    for (uint32_t i = 0; i < n; i++) edgeStart_[i + 1] = edgeStart_[i] + cnt[i];
    edges_.resize(edgeStart_[n]);
    std::vector<uint32_t> pos(edgeStart_.begin(), edgeStart_.end() - 1);
    std::vector<uint32_t> e1(nt), e2(nt);   // edge slot of each transistor in c1's / c2's list
    for (uint32_t t = 0; t < nt; t++) {
        NodeId c1 = tC1_[t], c2 = tC2_[t];
        // JS: if(t.c1==i) other=t.c2; if(t.c2==i) other=t.c1;
        e1[t] = pos[c1]; edges_[pos[c1]++] = {t, (c2 == c1) ? c1 : c2};
        e2[t] = pos[c2]; edges_[pos[c2]++] = {t, c1};
    }

    // Internal numbering (memory layout only; every order the algorithm
    // depends on -- edge order, gate order, recalcAll order, savestate/hash
    // order -- is defined on external ids and kept). Breadth-first over channel
    // links and gate fan-out, so a node's group mates and the nodes its gate
    // drives sit close together. Rails, then nodes without transistors, last.
    perm_.assign(n, UINT32_MAX); inv_.clear(); inv_.reserve(n);
    if (getenv("SW_NO_RENUMBER")) {
        for (uint32_t i = 0; i < n; i++) { perm_[i] = i; inv_.push_back(i); }
    } else {
        std::vector<uint32_t> adjStart(n + 1, 0), adj;
        {
            std::vector<std::vector<uint32_t>> a(n);
            for (uint32_t t = 0; t < nt; t++) {
                const NodeId g = tGate_[t], c1 = tC1_[t], c2 = tC2_[t];
                auto link = [&](NodeId x, NodeId y) { if (x != y && !isRailE(x) && !isRailE(y)) { a[x].push_back(y); a[y].push_back(x); } };
                link(c1, c2); link(g, c1); link(g, c2);
            }
            for (uint32_t i = 0; i < n; i++) { adjStart[i + 1] = adjStart[i] + uint32_t(a[i].size()); adj.insert(adj.end(), a[i].begin(), a[i].end()); }
        }
        std::vector<uint32_t> queue;
        for (uint32_t s = 0; s < n; s++) {
            if (perm_[s] != UINT32_MAX || isRailE(s) || adjStart[s] == adjStart[s + 1]) continue;
            perm_[s] = uint32_t(inv_.size()); inv_.push_back(s);
            queue.assign(1, s);
            for (size_t q = 0; q < queue.size(); q++)
                for (uint32_t k = adjStart[queue[q]]; k < adjStart[queue[q] + 1]; k++) {
                    const uint32_t o = adj[k];
                    if (perm_[o] != UINT32_MAX) continue;
                    perm_[o] = uint32_t(inv_.size()); inv_.push_back(o);
                    queue.push_back(o);
                }
        }
        for (NodeId r : {gnd, pwr}) { perm_[r] = uint32_t(inv_.size()); inv_.push_back(r); }
        for (uint32_t i = 0; i < n; i++) if (perm_[i] == UINT32_MAX) { perm_[i] = uint32_t(inv_.size()); inv_.push_back(i); }
    }
    gnd_ = perm_[gnd]; pwr_ = perm_[pwr];
    basePullup_.resize(n); area_.resize(n);
    for (uint32_t i = 0; i < n; i++) { basePullup_[i] = pullE[inv_[i]]; area_[i] = areaE[inv_[i]]; }

    nodes_.assign(n, Node{});
    // Links: the edges of each node that lead to a different non-rail node, in
    // edge (= reference DFS) order. Rails never expand in the DFS and a self
    // loop never adds a member, so a DFS over conducting links visits the same
    // non-rail nodes in the same preorder as the reference DFS over all edges.
    linkOther_.clear();
    linkStart_.assign(n + 1, 0);
    std::vector<uint32_t> linkIdx(edges_.size(), UINT32_MAX);
    for (uint32_t i = 0; i < n; i++) {
        const NodeId x = inv_[i];
        linkStart_[i] = uint32_t(linkOther_.size());
        uint32_t k = 0;
        if (!isRailE(x))
            for (uint32_t e = edgeStart_[x]; e < edgeStart_[x + 1]; e++) {
                NodeId o = edges_[e].other;
                if (o == x || isRailE(o)) continue;
                linkIdx[e] = k++;
                linkOther_.push_back(perm_[o]);
            }
        if (k > 64) return fail("node with more than 64 channel links");
    }
    linkStart_[n] = uint32_t(linkOther_.size());

    // Transistor records in gate order (as nodes[gate].gates.push), grouped by
    // internal gate node.
    std::fill(cnt.begin(), cnt.end(), 0);
    for (uint32_t t = 0; t < nt; t++) cnt[perm_[tGate_[t]]]++;
    gatesStart_.assign(n + 1, 0);
    for (uint32_t i = 0; i < n; i++) gatesStart_[i + 1] = gatesStart_[i] + cnt[i];
    trans_.assign(nt, Trans{});
    tPos_.assign(nt, 0);
    gateTid_.assign(nt, 0);
    pos.assign(gatesStart_.begin(), gatesStart_.end() - 1);
    std::vector<uint32_t> g(n, 0), p(n, 0);
    for (uint32_t t = 0; t < nt; t++) {
        uint32_t k = pos[perm_[tGate_[t]]]++;
        tPos_[t] = k; gateTid_[k] = t;
        Trans& r = trans_[k];
        const NodeId c1 = perm_[tC1_[t]], c2 = perm_[tC2_[t]];
        auto isRail = [&](NodeId x) { return x == gnd_ || x == pwr_; };
        r.c1 = c1; r.c2 = c2;
        if (c1 == c2 || (isRail(c1) && isRail(c2))) { r.a = 0u << 30; r.b = 0; }
        else if (!isRail(c1) && !isRail(c2)) { r.a = (1u << 30) | linkIdx[e1[t]]; r.b = linkIdx[e2[t]]; }
        else if (!isRail(c1)) { r.a = 2u << 30; r.b = c2 == pwr_; (c2 == gnd_ ? g : p)[c1]++; }
        else { r.a = 3u << 30; r.b = c1 == pwr_; (c1 == gnd_ ? g : p)[c2]++; }
    }
    for (uint32_t i = 0; i < n; i++) if (g[i] > 0xFF || p[i] > 0xFF) return fail("more than 255 transistors from a node to a rail");

    for (uint32_t i = 0; i < n; i++) nodes_[i].nf = uint8_t((basePullup_[i] ? kPullUp : 0) | (conflict[inv_[i]] ? kConflict : 0));
    group_.assign(n + 1, 0);
    stack_.assign(n + 1, Frame{});
    list_.assign(n + 1, 0); next_.assign(n + 1, 0); listN_ = nextN_ = 0;
    nextStamp_ = groupStamp_ = 1;
    pending_.clear();
    syncDerived();
    return true;
}

NodeId Chip::tryNode(const std::string& name) const {
    auto it = names_.find(name);
    return it == names_.end() ? UINT32_MAX : it->second;
}

NodeId Chip::node(const std::string& name) const {
    NodeId n = tryNode(name);
    if (n == UINT32_MAX) { fprintf(stderr, "unknown node name '%s'\n", name.c_str()); abort(); }
    return n;
}

SW_INLINE void Chip::setOnRaw(const Trans& r, bool on) {
    switch (r.a >> 30) {
    case 1: {
        const uint64_t m1 = 1ull << (r.a & 63), m2 = 1ull << (r.b & 63);
        Node& n1 = nodes_[r.c1]; Node& n2 = nodes_[r.c2];
        if (on) { n1.mask |= m1; n2.mask |= m2; }
        else { n1.mask &= ~m1; n2.mask &= ~m2; }
        valid_[n1.groupMark] = 0; valid_[n2.groupMark] = 0;
        break;
    }
    case 2: case 3: {
        const uint16_t inc = (r.b & 1) ? 0x100 : 0x001;
        Node& nd = nodes_[(r.a >> 30) == 2 ? r.c1 : r.c2];
        nd.rail = uint16_t(on ? nd.rail + inc : nd.rail - inc);
        valid_[nd.groupMark] = 0;
        break;
    }
    default: break;
    }
}

void Chip::syncDerived() {
    for (Node& nd : nodes_) { nd.mask = 0; nd.rail = 0; }
    std::fill(valid_.begin(), valid_.end(), 0);
    for (const Trans& r : trans_) if (r.b & kOnBit) setOnRaw(r, true);
}

void Chip::powerOn() {
    for (size_t i = 0; i < nodes_.size(); i++)
        nodes_[i].nf = uint8_t((nodes_[i].nf & kConflict) | (basePullup_[i] ? kPullUp : 0));
    nodes_[pwr_].nf |= kState;
    for (uint32_t t = 0; t < trans_.size(); t++) {
        Trans& r = trans_[tPos_[t]];
        r.b = (r.b & ~kOnBit) | (tGate_[t] == pwrExt_ ? kOnBit : 0);
    }
    syncDerived();
}

void Chip::setHigh(NodeId n) { pullHigh(n); recalc(); }
void Chip::setLow(NodeId n) { pullLow(n); recalc(); }
void Chip::setFloat(NodeId n) { pullFloat(n); recalc(); }

void Chip::recalc() {
    if (pending_.empty()) return;
    const size_t np = pending_.size();
    if (list_.size() < np) list_.resize(np);
    memcpy(list_.data(), pending_.data(), np * sizeof(NodeId));
    listN_ = uint32_t(np);
    pending_.clear();
    recalcNodeList();
}

void Chip::recalcAll() {
    listN_ = 0;
    for (NodeId i = 0; i < nodes_.size(); i++)   // external id order, as the reference
        if (exists_[i] && i != gndExt_ && i != pwrExt_) list_[listN_++] = perm_[i];
    recalcNodeList();
}

#ifdef SW_SHUFFLE
int swShuffle = 0; uint32_t swRng = 1;
#endif

SW_INLINE void Chip::addRecalc(NodeId n) {
    if (n == gnd_ || n == pwr_) return;
    uint16_t& m = nodes_[n].nextMark;
    if (m == nextStamp_) return;
    m = uint16_t(nextStamp_);
    next_[nextN_++] = n;   // deduplicated: at most one entry per node
}

void Chip::recalcNodeList() {
    for (int j = 0; j < 100; j++) {
        if (!listN_) return;
        nextN_ = 0;
        if (++nextStamp_ == kStampRing) { for (Node& nd : nodes_) nd.nextMark = 0; nextStamp_ = 1; }
        const uint32_t cnt = listN_;
#ifdef SW_SHUFFLE
        // (tests/sweep_ppu.cpp) other evaluation orders: a result that depends
        // on them is a zero-delay race, not something the circuit defines
        if (swShuffle == 1) std::reverse(list_.begin(), list_.begin() + cnt);
        else if (swShuffle > 1) for (uint32_t k = cnt; k > 1; k--) {
            swRng ^= swRng << 13; swRng ^= swRng >> 17; swRng ^= swRng << 5;
            std::swap(list_[k - 1], list_[swRng % k]);
        }
#endif
        const NodeId* lst = list_.data();   // not resized while the pass runs
        const Node* nodes = nodes_.data();
        for (uint32_t k = 0; k < cnt; k++) {
            if (k + kPrefetch < cnt) {
                const NodeId p = lst[k + kPrefetch];
                __builtin_prefetch(&nodes[p]);
                __builtin_prefetch(&gatesStart_[p]);
                __builtin_prefetch(&linkStart_[p]);
            }
            recalcNode(lst[k]);
        }
        list_.swap(next_);
        listN_ = nextN_;
    }
    static std::atomic<int> warned{0};   // shared by all chips (and threads)
    if (warned++ < 10) {
        fprintf(stderr, "switch-sim: oscillation, %u nodes still pending:", listN_);
        for (uint32_t k = 0; k < listN_ && k < 8; k++) fprintf(stderr, " %u", inv_[list_[k]]);
        fprintf(stderr, "\n");
    }
    listN_ = 0;
}

// setTransistor() for every transistor gated by n, in gate order.
SW_INLINE void Chip::setGates(NodeId n, bool on) {
    for (uint32_t k = gatesStart_[n], e = gatesStart_[n + 1]; k < e; k++) {
        Trans& r = trans_[k];
        if (bool(r.b & kOnBit) == on) [[unlikely]] continue;
        r.b ^= kOnBit;
        setOnRaw(r, on);
        addRecalc(r.c1);
        if (!on) addRecalc(r.c2);
    }
}

SW_INLINE void Chip::recalcNode(NodeId n) {
    if (n == gnd_ || n == pwr_) [[unlikely]] return;
    recalcs_++;
    Node& nd = nodes_[n];
    const uint8_t f = nd.nf;
    uint8_t v;
    if (!nd.mask) [[likely]] {
        // Isolated node. Its group stamp is never valid: the last DFS that
        // reached it saw a conducting link (links are symmetric), and turning
        // that link off invalidated the stamp; stale stamps are never
        // re-validated. So no skip test here, and no invalidation below.
#ifdef SW_VERIFY_SKIP
        if (valid_[nd.groupMark]) { fprintf(stderr, "skip verify: isolated node %u has a valid stamp\n", n); abort(); }
#endif
        // Group = {n} plus the rails it conducts to.
        bool gnd = (nd.rail & 0xFF) != 0, pwr = (nd.rail >> 8) != 0;
        if (gnd && pwr && anyConflict_ && (f & kConflict)) gnd = pwr = false;
        if (gnd) v = 0;
        else if (pwr) v = 1;
        else if (f & kPullUp) v = 1;
        else if (f & kPullDown) v = 0;
        else if (areaMode_) v = ((f & kState) && area_[n] > 0) ? 1 : 0;
        else v = f & kState;
        if ((f & kState) == v) [[likely]] return;
        nd.nf = uint8_t((f & ~kState) | v);
        setGates(n, v);
        return;
    }
#ifdef SW_VERIFY_SKIP
    // Debug: evaluate anyway and abort if a skipped recalc would have changed anything.
    const bool verifying = valid_[nd.groupMark] != 0;
    if (verifying) skips_++;
    auto changed = [&] { if (verifying) { fprintf(stderr, "skip verify: node %u would change\n", n); abort(); } };
#else
    if (valid_[nd.groupMark]) [[unlikely]] { skips_++; return; }
    auto changed = [] {};
#endif
    buildGroup(n);
    const NodeId* grp = group_.data();
    const uint32_t gn = groupN_;
    bool startFree;   // value independent of the DFS start node (see valid_)
    {
        bool gnd = groupHasGnd_, pwr = groupHasPwr_;
        if (gnd && pwr && anyConflict_ && (groupOr_ & kConflict)) gnd = pwr = false;
        const uint8_t pulls = groupOr_ & (kPullUp | kPullDown);
        if (gnd) v = 0;
        else if (pwr) v = 1;
        else if (pulls) {
            // First member (preorder) with a pull decides; in anyhigh mode a
            // high member before it decides too.
            v = 0;
            for (uint32_t k = 0; k < gn; k++) {
                const uint8_t g = nodes_[grp[k]].nf;
                if (g & kPullUp) { v = 1; break; }
                if (g & kPullDown) { v = 0; break; }
                if (!areaMode_ && (g & kState)) { v = 1; break; }
            }
        } else if (!areaMode_) {
            v = groupOr_ & kState;
        } else if (!(groupOr_ & kState)) {
            v = 0;   // no charge: hi = 0
        } else {
            uint64_t hi = 0, lo = 0;
            for (uint32_t k = 0; k < gn; k++) { const NodeId i = grp[k]; if (nodes_[i].nf & kState) hi += area_[i]; else lo += area_[i]; }
            v = hi > lo;
        }
        // Start-independent: an effective rail decides; or no pulls; or only
        // pull-ups; or only pull-downs with value 0. (Only pull-downs with
        // value 1 -- a high member ahead of the first pull-down in anyhigh
        // mode -- or mixed pulls depend on where the DFS starts.)
        startFree = gnd || pwr || pulls != (kPullUp | kPullDown);
        if (!(gnd || pwr) && pulls == kPullDown && v) startFree = false;
    }
    valid_[groupStamp_] = startFree;
    for (uint32_t k = 0; k < gn; k++) {
        const NodeId i = grp[k];
        Node& m = nodes_[i];
        const uint8_t g = m.nf;
        if ((g & kState) == v) [[likely]] continue;
        changed();
        m.nf = uint8_t((g & ~kState) | v);
        setGates(i, v);
    }
}

void Chip::newGroupStamp() {
    if (++groupStamp_ == kStampRing) {
        for (Node& nd : nodes_) nd.groupMark = 0;
        std::fill(valid_.begin(), valid_.end(), 0);
        groupStamp_ = 1;
    }
    valid_[groupStamp_] = 0;
}

// DFS over conducting links reproducing the recursive preorder of the
// reference addNodeToGroup. group_[0..groupN_) gets the non-rail members; rail
// contacts and the OR of member flags are accumulated on the way.
void Chip::buildGroup(NodeId start) {
    newGroupStamp();
    const uint16_t stamp = uint16_t(groupStamp_);
    if (start == gnd_ || start == pwr_) {
        groupN_ = 0;
        groupHasGnd_ = start == gnd_; groupHasPwr_ = start == pwr_;
        groupOr_ = 0;
        return;
    }
    Node* const nodes = nodes_.data();
    NodeId* const grp = group_.data();
    Frame* const stk = stack_.data();
    const NodeId* const lo = linkOther_.data();
    const uint32_t* const ls = linkStart_.data();
    uint32_t gn = 0, sp = 0;
    uint16_t rail = 0;
    uint8_t orf = 0;
    {
        Node& s = nodes[start];
        s.groupMark = stamp;
        grp[gn++] = start;
        rail |= s.rail; orf |= s.nf;
        // Fast path: start has one conducting link, to a node whose only
        // conducting link is the same transistor: the group is {start, o}.
        uint64_t sm = s.mask;
        if (sm && !(sm & (sm - 1))) {
            const NodeId o = lo[ls[start] + uint32_t(__builtin_ctzll(sm))];
            Node& m = nodes[o];
            const uint64_t om = m.mask;
            if (!(om & (om - 1))) {
                m.groupMark = stamp;
                grp[gn++] = o;
                rail |= m.rail; orf |= m.nf;
                sm = 0;
            }
        }
        if (sm) stk[sp++] = {start, 0, sm};
    }
    while (sp) {
        Frame& fr = stk[sp - 1];
        const uint32_t b = uint32_t(__builtin_ctzll(fr.bits));
        fr.bits &= fr.bits - 1;
        const NodeId o = lo[ls[fr.n] + b];
        if (!fr.bits) sp--;   // last link of this node: frame done before descending
        Node& m = nodes[o];
        if (m.groupMark == stamp) continue;
        m.groupMark = stamp;
        grp[gn++] = o;
        rail |= m.rail; orf |= m.nf;
        if (m.mask) stk[sp++] = {o, 0, m.mask};
    }
    groupN_ = gn;
    groupHasGnd_ = (rail & 0xFF) != 0;
    groupHasPwr_ = (rail >> 8) != 0;
    groupOr_ = orf;
}

int Chip::drivenValue(NodeId n) {
    buildGroup(perm_[n]);
    if (groupHasGnd_ && !groupHasPwr_) return 0;
    if (groupHasPwr_ && !groupHasGnd_) return 1;
    if (groupHasGnd_ && groupHasPwr_) return 0; // contention: NMOS pull-down wins
    // Not rail-driven: check for an internal (netlist) depletion pullup.
    for (uint32_t k = 0; k < groupN_; k++) if (basePullup_[group_[k]]) return 1;
    return -1;
}

namespace {
void putBytes(std::vector<uint8_t>& out, const std::vector<uint8_t>& v) {
    uint64_t n = v.size();
    out.insert(out.end(), reinterpret_cast<const uint8_t*>(&n), reinterpret_cast<const uint8_t*>(&n) + 8);
    out.insert(out.end(), v.begin(), v.end());
}
bool getBytes(const uint8_t*& p, const uint8_t* end, std::vector<uint8_t>& v, size_t want) {
    if (end - p < 8) return false;
    uint64_t n; memcpy(&n, p, 8); p += 8;
    if (n != want || uint64_t(end - p) < n) return false;
    v.assign(p, p + n); p += n;
    return true;
}
}

std::vector<uint8_t> Chip::stateVec() const {
    std::vector<uint8_t> v(nodes_.size());
    for (size_t i = 0; i < nodes_.size(); i++) v[i] = nodes_[perm_[i]].nf & kState;
    return v;
}

void Chip::saveState(std::vector<uint8_t>& out) const {
    // Reference format: state, pullup, pulldown (bytes per node), tOn (per transistor id).
    const size_t n = nodes_.size();
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; i++) v[i] = nodes_[perm_[i]].nf & kState;
    putBytes(out, v);
    for (size_t i = 0; i < n; i++) v[i] = (nodes_[perm_[i]].nf & kPullUp) ? 1 : 0;
    putBytes(out, v);
    for (size_t i = 0; i < n; i++) v[i] = (nodes_[perm_[i]].nf & kPullDown) ? 1 : 0;
    putBytes(out, v);
    v.resize(trans_.size());
    for (size_t t = 0; t < trans_.size(); t++) v[t] = (trans_[tPos_[t]].b & kOnBit) ? 1 : 0;
    putBytes(out, v);
}

bool Chip::loadState(const uint8_t*& p, const uint8_t* end) {
    const size_t n = nodes_.size();
    std::vector<uint8_t> st, pu, pd, ton;
    if (!getBytes(p, end, st, n) || !getBytes(p, end, pu, n) || !getBytes(p, end, pd, n) ||
        !getBytes(p, end, ton, trans_.size()))
        return false;
    // Savestates hold 0/1 bytes; reject anything else rather than lose it.
    for (auto* v : {&st, &pu, &pd, &ton}) for (uint8_t b : *v) if (b > 1) return false;
    for (size_t i = 0; i < n; i++) {
        Node& nd = nodes_[perm_[i]];
        nd.nf = uint8_t((nd.nf & kConflict) | (st[i] ? kState : 0) | (pu[i] ? kPullUp : 0) | (pd[i] ? kPullDown : 0));
    }
    for (size_t t = 0; t < trans_.size(); t++) {
        Trans& r = trans_[tPos_[t]];
        r.b = (r.b & ~kOnBit) | (ton[t] ? kOnBit : 0);
    }
    syncDerived();
    return true;
}

uint64_t Chip::stateHash() const {
    // Same value as the reference: FNV-1a over the state, pullup, pulldown and tOn byte vectors.
    uint64_t h = 1469598103934665603ull;
    auto step = [&](uint8_t b) { h ^= b; h *= 1099511628211ull; };
    for (NodeId x : perm_) step(nodes_[x].nf & kState);
    for (NodeId x : perm_) step((nodes_[x].nf & kPullUp) ? 1 : 0);
    for (NodeId x : perm_) step((nodes_[x].nf & kPullDown) ? 1 : 0);
    for (size_t t = 0; t < trans_.size(); t++) step((trans_[tPos_[t]].b & kOnBit) ? 1 : 0);
    return h;
}

uint32_t Chip::readBits(const std::string& prefix, int n) const {
    uint32_t r = 0;
    for (int i = 0; i < n; i++) if (isHigh(node(prefix + std::to_string(i)))) r |= 1u << i;
    return r;
}

void Chip::forceState(NodeId ext, bool high) {
    const NodeId n = perm_[ext];
    Node& nd = nodes_[n];
    nd.nf = uint8_t((nd.nf & ~kState) | (high ? kState : 0));
    valid_[nd.groupMark] = 0;
    for (uint32_t k = gatesStart_[n]; k < gatesStart_[n + 1]; k++) {
        Trans& r = trans_[k];
        if (bool(r.b & kOnBit) != high) { r.b ^= kOnBit; setOnRaw(r, high); }
    }
}

std::vector<uint32_t> Chip::gatedTransistors(NodeId n) const {
    const NodeId i = perm_[n];
    return std::vector<uint32_t>(gateTid_.begin() + gatesStart_[i], gateTid_.begin() + gatesStart_[i + 1]);
}

std::vector<std::pair<uint32_t, NodeId>> Chip::channelEdges(NodeId n) const {
    std::vector<std::pair<uint32_t, NodeId>> v;
    for (uint32_t e = edgeStart_[n]; e < edgeStart_[n + 1]; e++) v.push_back({edges_[e].trans, edges_[e].other});
    return v;
}

NodeId Chip::firstPassGate(NodeId n) const {
    for (uint32_t e = edgeStart_[n]; e < edgeStart_[n + 1]; e++) {
        const Edge& ed = edges_[e];
        if (ed.other != gndExt_ && ed.other != pwrExt_) return tGate_[ed.trans];
    }
    return UINT32_MAX;
}

} // namespace sw
