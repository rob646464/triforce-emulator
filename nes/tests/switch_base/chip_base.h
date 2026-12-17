// FROZEN REFERENCE: verbatim copy of src/switch/chip.{h,cpp} as of 2026-12-09 (before
// the speed rewrite), namespace renamed to sw_base. Used by tests/switch_equiv.cpp.
// Do not edit.
// Switch-level (transistor) simulator for NMOS chips from Visual6502-family
// netlists. Semantics are a faithful port of the reference chipsim.js used by
// Visual2A03 / Visual2C02 (group resolution, recalculation order, area-based
// charge sharing for the 2C02), so results match the reference simulators.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace sw_base {

using NodeId = uint32_t;

class Chip {
public:
    bool load(const std::string& path, std::string* err);

    // Mirrors initChip(): all nodes low/floating, transistors on iff gated by pwr.
    void powerOn();

    NodeId node(const std::string& name) const;   // aborts on unknown name
    NodeId tryNode(const std::string& name) const; // UINT32_MAX if unknown
    bool hasNode(const std::string& name) const { return names_.count(name) != 0; }

    bool isHigh(NodeId n) const { return state_[n] != 0; }
    void setHigh(NodeId n);
    void setLow(NodeId n);
    void setFloat(NodeId n);
    // Change pull state without recalculating (batch with recalc()).
    void pullHigh(NodeId n) { pullup_[n] = 1; pulldown_[n] = 0; pending_.push_back(n); }
    void pullLow(NodeId n) { pullup_[n] = 0; pulldown_[n] = 1; pending_.push_back(n); }
    void pullFloat(NodeId n) { pullup_[n] = 0; pulldown_[n] = 0; pending_.push_back(n); }
    void recalc();          // recalc pending nodes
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
    uint64_t nodeCount() const { return state_.size(); }
    uint64_t recalcCount() const { return recalcs_; }

    // Savestates: dynamic state only (netlist must be the same).
    void saveState(std::vector<uint8_t>& out) const;
    bool loadState(const uint8_t*& p, const uint8_t* end);
    uint64_t stateHash() const;

    // Raw access for savestates / tracing.
    const std::vector<uint8_t>& stateVec() const { return state_; }

private:
    struct Edge { uint32_t trans; NodeId other; };

    void recalcNodeList();
    void recalcNode(NodeId n);
    void buildGroup(NodeId n);
    bool groupValue();
    void setTransistor(uint32_t t, bool on);
    void addRecalc(NodeId n);

    // netlist
    NodeId gnd_ = 0, pwr_ = 0;
    bool areaMode_ = false;
    std::vector<uint8_t> conflict_;       // per-node: member of spr_d conflict set
    bool anyConflict_ = false;
    std::vector<uint8_t> exists_;
    std::vector<uint64_t> area_;
    std::vector<NodeId> tGate_, tC1_, tC2_;
    std::vector<uint32_t> gatesStart_, gatesList_;   // CSR: transistors gated by node
    std::vector<uint32_t> edgeStart_;                // CSR: c1c2s of node
    std::vector<Edge> edges_;
    std::unordered_map<std::string, NodeId> names_;

    // dynamic state
    std::vector<uint8_t> state_, pullup_, pulldown_, basePullup_, tOn_;
    std::vector<NodeId> pending_;
    std::vector<NodeId> list_, next_;
    std::vector<uint32_t> nextMark_;  uint32_t nextStamp_ = 1;
    std::vector<uint32_t> groupMark_; uint32_t groupStamp_ = 1;
    std::vector<NodeId> group_;
    struct Frame { NodeId n; uint32_t i; };
    std::vector<Frame> stack_;
    bool groupHasGnd_ = false, groupHasPwr_ = false;
    uint64_t recalcs_ = 0;
};

} // namespace sw_base
