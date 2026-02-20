#include <map>
#include <tuple>
#include "llvm/Pass.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Analysis/CFG.h"

using namespace llvm;

#define DEBUG 0

namespace {

//
// Range : Represent a range of integer values
//
class Range {
private:
    int lower, upper;   // Lower and Upper bounds (both inclusive)

public:
    // Constructors
    explicit Range(int a) : lower(a), upper(a) {};
    Range(int lower, int upper) : lower(lower), upper(upper) {};
    Range();

    // Functions to perform arithmetic on Ranges
    static Range addRange(Range r1, Range r2);
    static Range subRange(Range r1, Range r2);
    static Range mulRange(Range r1, Range r2);
    static Range mergeRange(Range r1, Range r2);
    static Range intersectRange(Range r1, Range r2);

    static Range less_than(int k){
        return {
            INT_MIN, std::max(INT_MIN + 1, k) - 1
        };
    };
    static Range greater_than(int k){
        return {
            std::min(k, INT_MAX - 1) + 1, INT_MAX
        };
    };
    static Range less_than_or_equal_to(int k){
        return {
            INT_MIN, k
        };
    };
    static Range greater_than_or_equal_to(int k){
        return {
            k, INT_MAX
        };
    };

    void print(raw_ostream &os) const;
    
    friend bool operator< (const Range& lhs, const Range& rhs);
    friend bool operator==(const Range& lhs, const Range& rhs);
    friend bool operator!=(const Range& lhs, const Range& rhs);
};

// Special Ranges to represent Top and Bottom of the Lattice
Range FULL_RANGE(INT_MIN, INT_MAX);
Range EMPTY_RANGE(INT_MAX, INT_MIN);

// Clamps between INT_MIN and INT_MAX
int clamped(long x){
    return static_cast<int>(
        std::min(
            std::max(
                static_cast<long>(INT_MIN), 
                x
            ), static_cast<long>(INT_MAX))
        );
}

Range::Range() {
    lower = EMPTY_RANGE.lower;
    upper = EMPTY_RANGE.upper;
}

void Range::print(raw_ostream &os) const { 
    if (*this == EMPTY_RANGE) os << "[EMPTY]";
    else os << "[" << lower << "," << upper << "]";
}

// a + b
Range Range::addRange(Range r1, Range r2) {
    if (r1 == EMPTY_RANGE || r2 == EMPTY_RANGE) return EMPTY_RANGE;
    return {
        clamped(static_cast<long>(r1.lower) + static_cast<long>(r2.lower)), 
        clamped(static_cast<long>(r1.upper) + static_cast<long>(r2.upper))
    };
}

// a - b
Range Range::subRange(Range r1, Range r2) {
    if (r1 == EMPTY_RANGE || r2 == EMPTY_RANGE) return EMPTY_RANGE;
    return {
        clamped(static_cast<long>(r1.lower) - static_cast<long>(r2.upper)), 
        clamped(static_cast<long>(r1.upper) - static_cast<long>(r2.lower))
    };
}

// a * b
Range Range::mulRange(Range r1, Range r2) {
    if (r1 == EMPTY_RANGE || r2 == EMPTY_RANGE) return EMPTY_RANGE;
    const auto possibilities = {
        clamped(static_cast<long>(r1.lower) * static_cast<long>(r2.lower)), 
        clamped(static_cast<long>(r1.lower) * static_cast<long>(r2.upper)),
        clamped(static_cast<long>(r1.upper) * static_cast<long>(r2.lower)),
        clamped(static_cast<long>(r1.upper) * static_cast<long>(r2.upper))
    };
    return {std::min(possibilities), std::max(possibilities)};
}

Range Range::mergeRange(Range r1, Range r2) {
    return {std::min(r1.lower, r2.lower), std::max(r1.upper, r2.upper)};
}

Range Range::intersectRange(Range r1, Range r2) {
    Range r(std::max(r1.lower, r2.lower), std::min(r1.upper, r2.upper));
    if (r.lower > r.upper) return EMPTY_RANGE;
    return r;
}

/// Helper function to print Range
raw_ostream& operator<<(raw_ostream& os, Range r) { r.print(os); return os; }

// Comparison operators for Ranges
bool operator< (const Range& lhs, const Range& rhs) {
    if (lhs == EMPTY_RANGE) return true;
    if (rhs == EMPTY_RANGE) return false;
    return std::tie(lhs.lower, lhs.upper) < std::tie(rhs.lower, rhs.upper);
}
bool operator==(const Range& lhs, const Range& rhs) {
    return std::tie(lhs.lower, lhs.upper) == std::tie(rhs.lower, rhs.upper);
}
bool operator!=(const Range& lhs, const Range& rhs) {
    return std::tie(lhs.lower, lhs.upper) != std::tie(rhs.lower, rhs.upper);
}

//
// BasicBlockState : Represent the data flow facts of a Basic Block
//
class BasicBlockState {
public:
    std::map<const Value*, Range> variables;
    std::map<const Value*, const Value*> aliases;

    Range get(const Value *name) const {
        const Value* key = unalias(name);
        if (variables.count(key)){
            return variables.at(key);
        }
        if (auto *val = dyn_cast<ConstantInt>(key)) {
            return Range(static_cast<int>(val->getSExtValue()));
        }
        return FULL_RANGE;
    }

    void update(const Value *key, Range range){
        const Value* name = unalias(key);
        variables[name] = range;
    }

    void update_alias(const Value* name, const Value* val){
        if (name == val) return;
        aliases[name] = unalias(val);
    }

    const Value* unalias(const Value* name) const {
        while (aliases.count(name)){
            name = aliases.at(name);
        }
        return name;
    }

    void fill_with(const BasicBlockState &other){
        for (const auto &[key, value] : other.variables) {
            if (!variables.count(key)) {
                variables[key] = value;
            }
        }

        update_aliases(other);
    }

    bool is_variable(const Value* v) const {
        return variables.count(v);
    }

    void update_aliases(const BasicBlockState &other){
        for (const auto &[key, value] : other.aliases) {
            aliases[key] = value;
        }
    }

    void merge_with(const BasicBlockState &other) {
        for (const auto &[key, value] : other.variables) {
            if (variables.count(key)) {
                variables[key] = Range::mergeRange(variables[key], value);
            } else {
                variables[key] = value;
            }
        }
        
        update_aliases(other);
    }

    void clear(){
        variables.clear();
        aliases.clear();
    }

    bool operator!=(const BasicBlockState& other) const {
        return variables != other.variables;
    }
};

raw_ostream& operator<<(raw_ostream& os, const BasicBlockState &bbs) { 
    for (const auto &[key, value] : bbs.variables) {
        key->print(os);
        os << "|||=> " << value << '\n';
    }

    return os;
}

struct FunctionAnalyzer{
public:
    explicit FunctionAnalyzer(Function &function): function(function){
        compute_back_edges();
        analyze();
    }

    Range get_value(const BasicBlock* block, const Value* variable){
        return out[block].get(variable);
    }

private:
    // Analyzes the function
    void analyze(){
        bool reached_fixed_point = false;

        while (!reached_fixed_point){
            reached_fixed_point = true;

            for (const auto &block: function){
                block_ctx = &block;

                compute_in_set();
                
                for (const auto &instr: block){
                    if (handle_store(instr)) continue;
                    if (handle_load(instr)) continue;
                    if (handle_binop(instr)) continue;
                    if (handle_call(instr)) continue;
                    if (handle_branch(instr)) continue;
                    if (handle_cmp(instr)) continue;
                    if (handle_switch(instr)) continue;
                    if (handle_select(instr)) continue;
                    if (handle_phi(instr)) continue;

                    if (dyn_cast<ReturnInst>(&instr) || dyn_cast<AllocaInst>(&instr) || dyn_cast<ZExtInst>(&instr)){
                        // Ignore
                        continue;
                    }

                    // assert(false)
                }

                // NOTE: If we only keep track of blocks that change
                // and only update their successors we can improve speed
                if (state != out[block_ctx]){
                    reached_fixed_point = false;
                    out[block_ctx] = state;
                }
                
                block_ctx = nullptr;
                conditions.clear();
                state.clear();
            }
        }
    }

    bool handle_store(const Instruction &instr){
        if (const auto *store = dyn_cast<StoreInst>(&instr)) {
            if (const auto *ptr = dyn_cast<AllocaInst>(store->getPointerOperand())) {
                state.update(ptr, state.get(store->getValueOperand()));
            }   
            return true;
        }
        return false;
    }

    bool handle_load(const Instruction &instr){
        if (const auto *load = dyn_cast<LoadInst>(&instr)) {
            state.update_alias(load, load->getPointerOperand());
            return true;
        }
        return false;
    }

    bool handle_binop(const Instruction &instr){
        const auto *binop = dyn_cast<BinaryOperator>(&instr);
        if (!binop) return false;

        Range r1 = state.get(binop->getOperand(0));
        Range r2 = state.get(binop->getOperand(1));
        Range result;
        switch (binop->getOpcode()) {
            case Instruction::Add: result = Range::addRange(r1, r2); break;
            case Instruction::Sub: result = Range::subRange(r1, r2); break;
            case Instruction::Mul: result = Range::mulRange(r1, r2); break;
            default: result = EMPTY_RANGE; break;
        }

        state.update(binop, result);
        return true;;
    }

    bool handle_call(const Instruction &instr){
        const auto *call = dyn_cast<CallInst>(&instr);
        if (!call) return false;
        
        state.update(call, FULL_RANGE);
        for (auto &arg: call->args()){
            if (!state.is_variable(arg)) continue;
            state.update(arg, FULL_RANGE);       
        }
        return true;
    }

    bool handle_branch(const Instruction &instr){
        const auto* br = dyn_cast<BranchInst>(&instr);
        if (!br) return false;
        if (!br->isConditional()) return true;
        
        // Conditional branch
        auto cond = br->getCondition();
        
        if (conditions.count(cond)){
            const auto* true_block = br->getSuccessor(0);
            const auto* false_block = br->getSuccessor(1);

            conditional_in[{block_ctx, true_block}].update_aliases(state);
            conditional_in[{block_ctx, false_block}].update_aliases(state);
            conditional_in[{block_ctx, true_block}].update(std::get<0>(conditions[cond]), std::get<1>(conditions[cond]));
            conditional_in[{block_ctx, false_block}].update(std::get<0>(conditions[cond]), std::get<2>(conditions[cond]));
        
        }
        return true;
    }

    bool handle_cmp(const Instruction &instr){
        const auto* cmp = dyn_cast<ICmpInst>(&instr);
        if(!cmp) return false;

        auto lop = state.unalias(cmp->getOperand(0));
        auto rop = cmp->getOperand(1);

        // We only handle when rop is a const
        if (!dyn_cast<ConstantInt>(rop)) return true;
        
        int k = static_cast<int>(dyn_cast<ConstantInt>(rop)->getSExtValue());
        
        const auto cmp_val = dyn_cast<Value>(cmp);
        
        switch (cmp->getSignedPredicate()) {
        case ICmpInst::Predicate::ICMP_EQ:
            conditions[cmp_val] = {
                lop,
                Range::intersectRange(Range(k), state.get(lop)),
                Range::mergeRange(
                    Range::intersectRange(Range::less_than(k), state.get(lop)),
                    Range::intersectRange(Range::greater_than(k), state.get(lop))
                )
            };
            break;

        case ICmpInst::Predicate::ICMP_NE:
            conditions[cmp_val] = {
                lop,
                Range::mergeRange(
                    Range::intersectRange(Range::less_than(k), state.get(lop)),
                    Range::intersectRange(Range::greater_than(k), state.get(lop))
                ),
                Range::intersectRange(Range(k), state.get(lop))
            };
            break;
        
        case ICmpInst::Predicate::ICMP_SGE:
            conditions[cmp_val] = {
                lop,
                Range::intersectRange(Range::greater_than_or_equal_to(k), state.get(lop)),
                Range::intersectRange(Range::less_than(k), state.get(lop))
            };
            break;
                    
        case ICmpInst::Predicate::ICMP_SGT:
            conditions[cmp_val] = {
                lop,
                Range::intersectRange(Range::greater_than(k), state.get(lop)),
                Range::intersectRange(Range::less_than_or_equal_to(k), state.get(lop))
            };
            break;
              
        case ICmpInst::Predicate::ICMP_SLE:
            conditions[cmp_val] = {
                lop,
                Range::intersectRange(Range::less_than_or_equal_to(k), state.get(lop)),
                Range::intersectRange(Range::greater_than(k), state.get(lop))
            };
            break;

        case ICmpInst::Predicate::ICMP_SLT:
            conditions[cmp_val] = {
                lop,
                Range::intersectRange(Range::less_than(k), state.get(lop)),
                Range::intersectRange(Range::greater_than_or_equal_to(k), state.get(lop))
            };                        
            break;

        default: break;
        }
        return true;
    }

    bool handle_switch(const Instruction& instr){
        const auto* sw = dyn_cast<SwitchInst>(&instr);
        if (!sw) return false;
        
        const Value *cond = sw->getCondition();
        Range condRange = state.get(cond);
        
        for (auto &cs : sw->cases()) {
            int val = static_cast<int>(cs.getCaseValue()->getSExtValue());
            conditional_in[{block_ctx, cs.getCaseSuccessor()}].update_aliases(state);
            conditional_in[{block_ctx, cs.getCaseSuccessor()}].update(cond, Range::intersectRange(state.get(cond), Range(val)));
        }
        
        // NOTE: It is possible to be more precise here
        conditional_in[{block_ctx, sw->getDefaultDest()}].update_aliases(state);
        conditional_in[{block_ctx, sw->getDefaultDest()}].update(cond, condRange);
        return true;
    }

    bool handle_select(const Instruction &instr){
        const auto *select = dyn_cast<SelectInst>(&instr);
        if (!select) return false;

        state.update(select, 
            Range::mergeRange(
                state.get(select->getTrueValue()),
                state.get(select->getFalseValue())
            )
        );

        return true;
    }

    bool handle_phi(const Instruction &instr){
        const auto *phi = dyn_cast<PHINode>(&instr);
        if (!phi) return false;

        Range r = EMPTY_RANGE;
        
        for (const auto &value: phi->incoming_values()){
            r = Range::mergeRange(r, state.get(value));
        }

        state.update(phi, r);

        return true;
    }

    // Computes the inset for the current block being analyzed
    void compute_in_set(){
        for (auto *parent : predecessors(block_ctx)) {
            BasicBlockState in = conditional_in[{parent, block_ctx}];
            in.fill_with(out[parent]);

            conditional_in[{parent, block_ctx}].clear();

            if (back_edges.count({parent, block_ctx})){
                for (const auto &[k, v]: out[block_ctx].variables){
                    if (in.variables.count(k) && (in.variables.at(k) != v)){
                        in.update(k, FULL_RANGE);
                    }
                }
            }        
            state.merge_with(in);
        }
    }

    void compute_back_edges(){
        std::set<const BasicBlock *> visited;
        std::set<const BasicBlock *> active;
        const auto dfs = [&](const auto dfs, const BasicBlock *block) -> void {
            visited.insert(block);
            active.insert(block);
            for (auto *adj : successors(block)) {
                if (active.count(adj)) {
                    back_edges.insert({block, adj});
                }
                
                if (!visited.count(adj)) {
                    dfs(dfs, adj);
                }
            }
            active.erase(block);
        };

        dfs(dfs,&function.getEntryBlock());
    }

    const Function &function;
    
    std::set<std::pair<const BasicBlock*, const BasicBlock*>> back_edges;
    
    std::map<std::pair<const BasicBlock*, const BasicBlock*>, BasicBlockState> conditional_in;

    std::map<const BasicBlock*, BasicBlockState> out;

    const BasicBlock* block_ctx = nullptr;
    BasicBlockState state;

    // Condition: (target, true range, false range)
    std::map<const Value*, std::tuple<const Value*, Range, Range>> conditions;
};

//
// Intra-procedural Data flow Analysis
//
void analyseFunction(Function &F) {
    FunctionAnalyzer analyzer(F);
    
    //
    // Print the results
    //
    errs() << "Function " << F.getName() << "\n";
    // The below code snippet iterates over the Debug Info records to find out the names
    // of local variables, and adds then to programVariables map
    std::map<StringRef, Value*> programVariables;
    for (BasicBlock &bb : F)
        for (Instruction &inst: bb)
            for (DbgVariableRecord &DVR : filterDbgVars(inst.getDbgRecordRange()))
                programVariables[DVR.getVariable()->getName()] = DVR.getAddress();
    for (BasicBlock &bb : F) {
        if (succ_size(&bb) == 0) {
            for (auto entry: programVariables) {
                StringRef variableName = entry.first;
                Value *variableValue = entry.second;
                
                errs() << variableName << " : " << analyzer.get_value(&bb, variableValue);
                errs() << "\n";
            }
        }
    }
    errs() << "\n";
}

//
// Registering the Function Pass (Don't change any code below)
//
class RangeAnalysisPass : public PassInfoMixin<RangeAnalysisPass> {
public:
    static bool isRequired() { return true; }

    PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM) {
        analyseFunction(F);
        return PreservedAnalyses::all();
    };
};

}

extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo
llvmGetPassPluginInfo() {
    return {
        .APIVersion = LLVM_PLUGIN_API_VERSION,
        .PluginName = "Range Analysis Pass",
        .PluginVersion = "v0.1",
        .RegisterPassBuilderCallbacks = [](PassBuilder &PB) {
            PB.registerPipelineParsingCallback(
                [](StringRef Name, FunctionPassManager &FPM, ArrayRef<PassBuilder::PipelineElement>) {
                    if (Name == "range-analysis") {
                        FPM.addPass(RangeAnalysisPass());
                        return true;
                    }
                    return false;
                });
        }
    };
}
