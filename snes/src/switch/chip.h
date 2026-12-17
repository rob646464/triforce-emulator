// (SNES copy: also handles CMOS chips; the netlist's per-transistor flag byte
// is 1 for a P-channel transistor, which conducts while its gate is low.)
// Switch-level (transistor) simulator for NMOS chips from Visual6502-family
// netlists. Semantics are a faithful port of the reference chipsim.js used by
// Visual2A03 / Visual2C02 (group resolution, recalculation order, area-based
// charge sharing for the 2C02), so results match the reference simulators.
//
// Engine (2026-12-09 rewrite; bit-identical to the previous engine: same node
// states after every recalc, same stateHash(), same savestate bytes -- see
// tests/switch_equiv.cpp and the frozen copy in tests/switch_base/):
//  * Connectivity is maintained incrementally. Each node has a 64-bit mask over
//    its channel links to other non-rail nodes (reference edge order), a bit
//    being set while that transistor conducts, and counts of conducting
//    transistors to gnd and to pwr. Group building walks only conducting links
//    (ctz over the mask keeps the reference DFS preorder) and never scans the
//    rails or non-conducting transistors; a node with an empty mask is its own
//    group (plus rails) and needs no DFS at all.
//  * A group evaluation whose value cannot depend on the DFS start node stays
//    "valid" until a transistor touching a member toggles or a member's pull /
//    forced state changes; recalculating a member of a valid group is a
//    provable no-op and is skipped (see valid_).
//  * Hot per-node data is a 16-byte record; transistor records (16 bytes, on
//    bit inline) are stored in gate order. The reference byte vectors (state,
//    pullup, pulldown, tOn) are produced on demand for savestates/stateHash().
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sw {

using NodeId = uint32_t;
using MaskT = unsigned __int128;   // the 5C78 palette-RAM bit lines have 66 channel links

class Chip {
public:
    bool load(const std::string& path, std::string* err);

    // Mirrors initChip(): all nodes low/floating, transistors on iff gated by pwr.
    void powerOn();

    NodeId node(const std::string& name) const;   // aborts on unknown name
    NodeId tryNode(const std::string& name) const; // UINT32_MAX if unknown
    bool hasNode(const std::string& name) const { return names_.count(name) != 0; }

    bool isHigh(NodeId n) const { return (nodes_[perm_[n]].nf & kState) != 0; }
    void setHigh(NodeId n);
    void setLow(NodeId n);
    void setFloat(NodeId n);
    // Change pull state without recalculating (batch with recalc()).
    void pullHigh(NodeId n) { setPull(n, kPullUp); }
    void pullLow(NodeId n) { setPull(n, kPullDown); }
    void pullFloat(NodeId n) { setPull(n, 0); }
    void recalc();          // recalc pending nodes
    bool hasPending() const { return !pending_.empty(); }
    void recalcAll();

    // Is node n currently driven to a rail by the chip itself (ignoring any
    // externally applied pull on the node)? Returns -1 if not driven, else 0/1.
    int drivenValue(NodeId n);

    uint32_t readBits(const std::string& prefix, int n) const;

    // Board-harness helpers for the switch-level artifact work-arounds
    // (see tl::Board): set a node's stored state and the transistors it gates
    // without recalculating anything (as the reference setBit() helpers do),
    // and find the gate of the first transistor linking n to a non-rail node.
    void forceState(NodeId n, bool high);
    NodeId firstPassGate(NodeId n) const;
    uint64_t nodeCount() const { return nodes_.size(); }
    uint64_t cellCount() const { return cells_; }   // RAM cells recognised
    uint64_t recalcCount() const { return recalcs_; }
    uint64_t skipCount() const { return skips_; }   // recalcs proven no-op without evaluation

    // Savestates: dynamic state only (netlist must be the same). Format is
    // the reference one: state, pullup, pulldown (per node), tOn (per transistor).
    void saveState(std::vector<uint8_t>& out) const;
    bool loadState(const uint8_t*& p, const uint8_t* end);
    uint64_t stateHash() const;

    // Raw access for tracing: per-node state bytes (0/1), built on demand.
    std::vector<uint8_t> stateVec() const;
    bool pullsUp(NodeId n) const { return (nodes_[perm_[n]].nf & kPullUp) != 0; }
    bool pullsDown(NodeId n) const { return (nodes_[perm_[n]].nf & kPullDown) != 0; }
    bool transistorOn(uint32_t t) const { return (trans_[tPos_[t]].b >> 31) != 0; }
    uint64_t transistorCount() const { return trans_.size(); }

    // Static netlist queries (for probes / harnesses).
    NodeId gndNode() const { return gndExt_; }
    NodeId pwrNode() const { return pwrExt_; }
    uint32_t transistorGate(uint32_t t) const { return tGate_[t]; }
    uint32_t transistorC1(uint32_t t) const { return tC1_[t]; }
    uint32_t transistorC2(uint32_t t) const { return tC2_[t]; }
    const std::unordered_map<std::string, NodeId>& names() const { return names_; }
    // Transistors gated by n (reference order) and n's channel edges
    // (transistor, other terminal) in reference order.
    std::vector<uint32_t> gatedTransistors(NodeId n) const;
    std::vector<std::pair<uint32_t, NodeId>> channelEdges(NodeId n) const;

    // Harness helpers (tests/ppu_net.h): queue n for the next recalc() without
    // touching its pull (the reference "push to recalc list"), drop the queue.
    void markForRecalc(NodeId n) { pending_.push_back(perm_[n]); }
    void clearPending() { pending_.clear(); }

private:
    enum : uint8_t { kState = 1, kPullUp = 2, kPullDown = 4, kConflict = 8 };
    struct Edge { uint32_t trans; NodeId other; };
    // Hot per-node record (16 bytes).
    struct Node {
        MaskT mask;            // bit k set while link k (linkOther_[linkStart_[n] + k]) conducts
        uint16_t groupMark;    // stamp of the last group built that contained this node
        uint16_t nextMark;     // stamp of the pass whose next list holds this node
        uint16_t rail;         // conducting transistors to gnd (low byte) and pwr (high byte)
        uint8_t nf;            // kState | kPullUp | kPullDown | kConflict
        uint8_t pad;
    };
    static_assert(sizeof(Node) == 32, "Node record should stay 32 bytes");
    // Transistor record in gate order (16 bytes).
    //   a: kind << 30 | link index of c1 (kind 1)
    //   b: on << 31 | link index of c2 (kind 1) or rail is pwr (kinds 2/3)
    // kind 0 = no effect on connectivity (self loop / rail-rail), 1 = link
    // between two non-rail nodes, 2 = c1 to a rail, 3 = c2 to a rail.
    struct Trans { uint32_t c1, c2, a, b; };

    void setPull(NodeId ext, uint8_t pull) {
        const NodeId n = perm_[ext];
        Node& d = nodes_[n];
        d.nf = uint8_t((d.nf & ~(kPullUp | kPullDown)) | pull);
        valid_[d.groupMark] = 0;
        pending_.push_back(n);
    }
    void recalcNodeList();
    void recalcNode(NodeId n);
    void buildGroup(NodeId n);
    void setGates(NodeId n, bool on);          // setTransistor() on every transistor gated by n
    void setOnRaw(const Trans& r, bool on);    // update derived connectivity only
    void addRecalc(NodeId n);
    void syncDerived();                        // rebuild masks / counts from the on bits
    void newGroupStamp();
    void resolveShort();                       // group_ touches both rails: per-node value by drive strength

    // netlist. Public NodeIds are the netlist's ("external") ids; everything
    // hot is indexed by an internal id (perm_[external]) chosen for locality.
    NodeId gnd_ = 0, pwr_ = 0;                        // internal
    NodeId gndExt_ = 0, pwrExt_ = 0;                  // external
    std::vector<uint32_t> perm_, inv_;                // external -> internal, internal -> external
    bool areaMode_ = false;
    bool anyConflict_ = false;
    std::vector<uint8_t> exists_;                     // external
    std::vector<uint8_t> basePullup_;                 // internal
    std::vector<uint64_t> area_;                      // internal
    std::vector<NodeId> tGate_, tC1_, tC2_;
    std::vector<uint8_t> tP_;                         // 1 = P-channel
    std::vector<uint32_t> tPos_;                      // tid -> index in trans_
    std::vector<uint32_t> gateTid_;                   // index in trans_ -> tid
    std::vector<uint32_t> edgeStart_;                 // CSR: c1c2s of node (reference order, external ids)
    std::vector<Edge> edges_;
    std::vector<uint32_t> linkStart_;                 // per node: first entry in linkOther_
    std::vector<NodeId> linkOther_;                   // links: edges to other non-rail nodes, reference order
    std::vector<uint32_t> gatesStart_;                // CSR over trans_ (gate order)
    std::unordered_map<std::string, NodeId> names_;

    // dynamic state
    std::vector<Node> nodes_;
    std::vector<Trans> trans_;
    std::vector<NodeId> pending_;                     // internal ids
    std::vector<NodeId> list_, next_;                 // current / next pass (next_ holds >= nodes entries)
    uint32_t listN_ = 0, nextN_ = 0;
    // Stamps are 16-bit; marks are reset when a stamp counter wraps.
    static constexpr uint32_t kStampRing = 1u << 16;
    uint32_t nextStamp_ = 1, groupStamp_ = 1;
    // valid_[stamp]: the group built with this stamp was evaluated, all its
    // members hold the group value, its value does not depend on the DFS start
    // node, and nothing that could change membership or value (a transistor
    // touching a member, a member's pull or forced state) has happened since.
    // Recalculating any member is then a no-op and is skipped. valid_[0] = 0.
    std::vector<uint8_t> valid_ = std::vector<uint8_t>(kStampRing, 0);
    uint64_t skips_ = 0;
    std::vector<NodeId> group_;                       // non-rail members, DFS preorder (capacity = nodes)
    uint32_t groupN_ = 0;
    struct Frame { NodeId n; uint32_t pad; MaskT bits; };
    std::vector<Frame> stack_;                        // capacity = nodes
    bool groupHasGnd_ = false, groupHasPwr_ = false;
    uint8_t groupOr_ = 0;
    uint64_t recalcs_ = 0;

    // Contention. The NMOS engine lets GND win, which is right for ratioed
    // logic; in CMOS pass-transistor gates a weak path can then hold a wrong
    // value for ever. With geometry in the netlist, every node of a shorted
    // group takes the rail it has the lower-resistance path to.
    std::vector<float> tR_;                           // L / W per transistor; empty = GND wins
    std::vector<float> rg_, rp_;                      // per internal node, scratch
    // Six-transistor RAM cells, by external id. With one bitline low and the
    // other not high a cell keeps its value (read disturb, bitline discharge);
    // it flips only when the other bitline is high (a write).
    std::vector<NodeId> cellMate_;                    // per node: the cell's other node, 0 = not a cell
    std::vector<NodeId> cellBit_;                     // per transistor: for a cell's P load, the other node's bitline
    void findCells();
    std::vector<NodeId> pairMate_;                    // per node (internal): its local inverted clock copy, 0 = none (stored +1)
    uint32_t pairs_ = 0;
    void findPairs();
    uint64_t cells_ = 0;
    std::vector<uint8_t> val_;                        // value per group_ entry after resolveShort()
public:
    uint64_t shorts_ = 0;
};

} // namespace sw
