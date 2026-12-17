// FROZEN REFERENCE: verbatim copy of src/switch/chip.{h,cpp} as of 2026-12-09 (before
// the speed rewrite), namespace renamed to sw_base. Used by tests/switch_equiv.cpp.
// Do not edit.
#include "chip_base.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace sw_base {

namespace {
template <class T> bool rd(std::ifstream& f, T& v) { return bool(f.read(reinterpret_cast<char*>(&v), sizeof v)); }
}

bool Chip::load(const std::string& path, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (err) *err = "cannot open " + path; return false; }
    char magic[4];
    f.read(magic, 4);
    if (memcmp(magic, "NETL", 4) != 0) { if (err) *err = "bad magic in " + path; return false; }
    uint32_t ver, n, nt, gnd, pwr, nconf; uint8_t mode;
    rd(f, ver); rd(f, n); rd(f, nt); rd(f, gnd); rd(f, pwr); rd(f, mode); rd(f, nconf);
    gnd_ = gnd; pwr_ = pwr; areaMode_ = mode != 0;
    conflict_.assign(n, 0);
    for (uint32_t i = 0; i < nconf; i++) { uint32_t c; rd(f, c); if (c < n) conflict_[c] = 1; anyConflict_ = true; }
    exists_.resize(n); basePullup_.resize(n); area_.resize(n);
    for (uint32_t i = 0; i < n; i++) {
        uint8_t e, p; uint64_t a;
        rd(f, e); rd(f, p); rd(f, a);
        exists_[i] = e; basePullup_[i] = p; area_[i] = a;
    }
    tGate_.resize(nt); tC1_.resize(nt); tC2_.resize(nt);
    for (uint32_t i = 0; i < nt; i++) {
        uint32_t g, c1, c2; uint8_t w;
        rd(f, g); rd(f, c1); rd(f, c2); rd(f, w);
        tGate_[i] = g; tC1_[i] = c1; tC2_[i] = c2;
    }
    uint32_t nn; rd(f, nn);
    for (uint32_t i = 0; i < nn; i++) {
        uint16_t len; rd(f, len);
        std::string s(len, '\0'); f.read(s.data(), len);
        uint32_t node; rd(f, node);
        names_[s] = node;
    }
    if (!f) { if (err) *err = "truncated " + path; return false; }

    // CSR: gates. Order = transistor file order, as nodes[gate].gates.push.
    std::vector<uint32_t> cnt(n + 1, 0);
    for (uint32_t t = 0; t < nt; t++) cnt[tGate_[t]]++;
    gatesStart_.assign(n + 1, 0);
    for (uint32_t i = 0; i < n; i++) gatesStart_[i + 1] = gatesStart_[i] + cnt[i];
    gatesList_.resize(nt);
    std::vector<uint32_t> pos(gatesStart_.begin(), gatesStart_.end() - 1);
    for (uint32_t t = 0; t < nt; t++) gatesList_[pos[tGate_[t]]++] = t;

    // CSR: c1c2s. JS pushes to nodes[c1] then nodes[c2] per transistor.
    std::fill(cnt.begin(), cnt.end(), 0);
    for (uint32_t t = 0; t < nt; t++) { cnt[tC1_[t]]++; cnt[tC2_[t]]++; }
    edgeStart_.assign(n + 1, 0);
    for (uint32_t i = 0; i < n; i++) edgeStart_[i + 1] = edgeStart_[i] + cnt[i];
    edges_.resize(edgeStart_[n]);
    pos.assign(edgeStart_.begin(), edgeStart_.end() - 1);
    for (uint32_t t = 0; t < nt; t++) {
        NodeId c1 = tC1_[t], c2 = tC2_[t];
        // JS: if(t.c1==i) other=t.c2; if(t.c2==i) other=t.c1;
        edges_[pos[c1]++] = {t, (c2 == c1) ? c1 : c2};
        edges_[pos[c2]++] = {t, c1};
    }

    state_.assign(n, 0); pullup_ = basePullup_; pulldown_.assign(n, 0); tOn_.assign(nt, 0);
    nextMark_.assign(n, 0); groupMark_.assign(n, 0);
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

void Chip::powerOn() {
    std::fill(state_.begin(), state_.end(), 0);
    pullup_ = basePullup_;
    std::fill(pulldown_.begin(), pulldown_.end(), 0);
    state_[pwr_] = 1;
    for (size_t t = 0; t < tOn_.size(); t++) tOn_[t] = (tGate_[t] == pwr_);
}

void Chip::setHigh(NodeId n) { pullHigh(n); recalc(); }
void Chip::setLow(NodeId n) { pullLow(n); recalc(); }
void Chip::setFloat(NodeId n) { pullFloat(n); recalc(); }

void Chip::recalc() {
    if (pending_.empty()) return;
    list_.swap(pending_);
    pending_.clear();
    recalcNodeList();
}

void Chip::recalcAll() {
    list_.clear();
    for (NodeId i = 0; i < state_.size(); i++)
        if (exists_[i] && i != gnd_ && i != pwr_) list_.push_back(i);
    recalcNodeList();
}

void Chip::addRecalc(NodeId n) {
    if (n == gnd_ || n == pwr_) return;
    if (nextMark_[n] == nextStamp_) return;
    nextMark_[n] = nextStamp_;
    next_.push_back(n);
}

void Chip::recalcNodeList() {
    for (int j = 0; j < 100; j++) {
        if (list_.empty()) return;
        next_.clear();
        if (++nextStamp_ == 0) { std::fill(nextMark_.begin(), nextMark_.end(), 0); nextStamp_ = 1; }
        for (size_t k = 0; k < list_.size(); k++) recalcNode(list_[k]);
        list_.swap(next_);
    }
    static int warned = 0;
    if (warned++ < 10) {
        fprintf(stderr, "switch-sim: oscillation, %zu nodes still pending:", list_.size());
        for (size_t k = 0; k < list_.size() && k < 8; k++) fprintf(stderr, " %u", list_[k]);
        fprintf(stderr, "\n");
    }
    list_.clear();
}

void Chip::setTransistor(uint32_t t, bool on) {
    if (on) {
        if (tOn_[t]) return;
        tOn_[t] = 1;
        addRecalc(tC1_[t]);
    } else {
        if (!tOn_[t]) return;
        tOn_[t] = 0;
        addRecalc(tC1_[t]);
        addRecalc(tC2_[t]);
    }
}

void Chip::recalcNode(NodeId n) {
    if (n == gnd_ || n == pwr_) return;
    recalcs_++;
    // Fast path: no conducting transistor touches n, so its group is {n}.
    bool isolated = true;
    for (uint32_t k = edgeStart_[n], e = edgeStart_[n + 1]; k < e; k++)
        if (tOn_[edges_[k].trans]) { isolated = false; break; }
    if (isolated) {
        uint8_t v;
        if (pullup_[n]) v = 1;
        else if (pulldown_[n]) v = 0;
        else if (areaMode_) v = (state_[n] && area_[n] > 0) ? 1 : 0;
        else v = state_[n];
        if (state_[n] == v) return;
        state_[n] = v;
        for (uint32_t k = gatesStart_[n]; k < gatesStart_[n + 1]; k++) setTransistor(gatesList_[k], v);
        return;
    }
    buildGroup(n);
    uint8_t v = groupValue() ? 1 : 0;
    for (NodeId i : group_) {
        if (i == gnd_ || i == pwr_) continue;
        if (state_[i] == v) continue;
        state_[i] = v;
        for (uint32_t k = gatesStart_[i]; k < gatesStart_[i + 1]; k++) setTransistor(gatesList_[k], v);
    }
}

void Chip::buildGroup(NodeId start) {
    group_.clear();
    if (++groupStamp_ == 0) { std::fill(groupMark_.begin(), groupMark_.end(), 0); groupStamp_ = 1; }
    groupHasGnd_ = groupHasPwr_ = false;
    // Iterative DFS reproducing the recursive preorder of addNodeToGroup.
    auto visit = [&](NodeId i) {
        groupMark_[i] = groupStamp_;
        group_.push_back(i);
        if (i == gnd_) { groupHasGnd_ = true; return; }
        if (i == pwr_) { groupHasPwr_ = true; return; }
        stack_.push_back({i, edgeStart_[i]});
    };
    stack_.clear();
    visit(start);
    while (!stack_.empty()) {
        Frame& fr = stack_.back();
        if (fr.i == edgeStart_[fr.n + 1]) { stack_.pop_back(); continue; }
        const Edge& e = edges_[fr.i++];
        if (!tOn_[e.trans]) continue;
        if (groupMark_[e.other] == groupStamp_) continue;
        visit(e.other); // may reallocate stack_; fr not used after this
    }
}

bool Chip::groupValue() {
    bool gnd = groupHasGnd_, pwr = groupHasPwr_;
    if (gnd && pwr && anyConflict_) {
        for (NodeId i : group_) if (conflict_[i]) { gnd = pwr = false; break; }
    }
    if (gnd) return false;
    if (pwr) return true;
    uint64_t hi = 0, lo = 0;
    for (NodeId i : group_) {
        if (i == gnd_ || i == pwr_) continue;
        if (pullup_[i]) return true;
        if (pulldown_[i]) return false;
        if (areaMode_) { if (state_[i]) hi += area_[i]; else lo += area_[i]; }
        else if (state_[i]) return true;
    }
    return areaMode_ ? (hi > lo) : false;
}

int Chip::drivenValue(NodeId n) {
    buildGroup(n);
    if (groupHasGnd_ && !groupHasPwr_) return 0;
    if (groupHasPwr_ && !groupHasGnd_) return 1;
    if (groupHasGnd_ && groupHasPwr_) return 0; // contention: NMOS pull-down wins
    // Not rail-driven: check for an internal (netlist) depletion pullup.
    for (NodeId i : group_) if (basePullup_[i]) return 1;
    return -1;
}

namespace {
template <class V> void putVec(std::vector<uint8_t>& out, const V& v) {
    uint64_t n = v.size();
    out.insert(out.end(), reinterpret_cast<const uint8_t*>(&n), reinterpret_cast<const uint8_t*>(&n) + 8);
    out.insert(out.end(), reinterpret_cast<const uint8_t*>(v.data()), reinterpret_cast<const uint8_t*>(v.data()) + n * sizeof(v[0]));
}
template <class V> bool getVec(const uint8_t*& p, const uint8_t* end, V& v) {
    if (end - p < 8) return false;
    uint64_t n; memcpy(&n, p, 8); p += 8;
    if (n != v.size() || uint64_t(end - p) < n * sizeof(v[0])) return false;
    memcpy(v.data(), p, n * sizeof(v[0])); p += n * sizeof(v[0]);
    return true;
}
}

void Chip::saveState(std::vector<uint8_t>& out) const {
    putVec(out, state_); putVec(out, pullup_); putVec(out, pulldown_); putVec(out, tOn_);
}

bool Chip::loadState(const uint8_t*& p, const uint8_t* end) {
    return getVec(p, end, state_) && getVec(p, end, pullup_) && getVec(p, end, pulldown_) && getVec(p, end, tOn_);
}

uint64_t Chip::stateHash() const {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const std::vector<uint8_t>& v) { for (uint8_t b : v) { h ^= b; h *= 1099511628211ull; } };
    mix(state_); mix(pullup_); mix(pulldown_); mix(tOn_);
    return h;
}

uint32_t Chip::readBits(const std::string& prefix, int n) const {
    uint32_t r = 0;
    for (int i = 0; i < n; i++) if (isHigh(node(prefix + std::to_string(i)))) r |= 1u << i;
    return r;
}

} // namespace sw_base

namespace sw_base {

void Chip::forceState(NodeId n, bool high) {
    state_[n] = high ? 1 : 0;
    for (uint32_t k = gatesStart_[n]; k < gatesStart_[n + 1]; k++) tOn_[gatesList_[k]] = high ? 1 : 0;
}

NodeId Chip::firstPassGate(NodeId n) const {
    for (uint32_t e = edgeStart_[n]; e < edgeStart_[n + 1]; e++) {
        const Edge& ed = edges_[e];
        if (ed.other != gnd_ && ed.other != pwr_) return tGate_[ed.trans];
    }
    return UINT32_MAX;
}

} // namespace sw_base
