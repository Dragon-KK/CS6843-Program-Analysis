#include <map>
#include <vector>
#include "llvm/Pass.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Analysis/CFG.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"

using namespace llvm;

namespace {
namespace RangeAnalysis{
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

        // NOTE: This is upper exclusive
        [[nodiscard]] bool is_contained_fully(long l, long u) const {
            return (l <= lower) and (upper < u);
        }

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
        std::map<const GetElementPtrInst*, Range> gep_index;
        bool feasible = true;

        void check_infeasibility(){
            for (const auto &[_, range]: variables){
                if (range == EMPTY_RANGE){
                    feasible = false;
                    return;
                }
            }
        }

        Range get_index(const GetElementPtrInst* gep) const {
            return gep_index.at(gep);
        }

        Range get(const Value *name) const {
            const Value* key = unalias(name);
            if (auto *val = dyn_cast<GetElementPtrInst>(key)) {
                return get_ptr(val);
            }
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

            if (auto *gep = dyn_cast<GetElementPtrInst>(key)) {
                return update_ptr(gep, range);
            }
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
            gep_index.clear();

            feasible = true;
        }

        bool operator!=(const BasicBlockState& other) const {
            return (feasible != other.feasible) or (variables != other.variables) or (gep_index != gep_index);
        }

    private:
        Range get_ptr(const GetElementPtrInst* gep) const {
            const auto ptr = gep->getOperand(0);
            if (variables.count(ptr)){
                return variables.at(ptr);
            }

            return Range(0);
        }
        void update_ptr(const GetElementPtrInst* gep, Range range){
            const auto ptr = gep->getOperand(0);
            variables[ptr] = Range::mergeRange(get_ptr(gep), range);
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

        void debug_analysis(const Function &function){
            std::map<StringRef, Value*> programVariables;
            for (const auto &block: function)
                for (const auto &inst: block)
                    for (DbgVariableRecord &DVR : filterDbgVars(inst.getDbgRecordRange()))
                        programVariables[DVR.getVariable()->getName()] = DVR.getAddress();
            for (const auto &block: function) {
                if (succ_size(&block) == 0) {
                    for (auto entry: programVariables) {
                        StringRef variableName = entry.first;
                        Value *variableValue = entry.second;
                        
                        errs() << variableName << " : " << get_value(&block, variableValue) << '\n';
                    }
                }
            }
        }

        bool is_feasible(const BasicBlock* block){
            return out[block].feasible;
        }

        Range get_gep_index(const BasicBlock* block, const GetElementPtrInst* gep){
            return out[block].get_index(gep);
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
                        state.check_infeasibility();
                        if (!state.feasible) break;

                        if (handle_store(instr)) continue;
                        if (handle_load(instr)) continue;
                        if (handle_ext(instr)) continue;
                        if (handle_gep(instr)) continue;
                        if (handle_binop(instr)) continue;
                        if (handle_call(instr)) continue;
                        if (handle_branch(instr)) continue;
                        if (handle_cmp(instr)) continue;
                        if (handle_switch(instr)) continue;
                        if (handle_select(instr)) continue;
                        if (handle_phi(instr)) continue;

                        if (dyn_cast<ReturnInst>(&instr) || dyn_cast<AllocaInst>(&instr)){
                            // Ignore
                            continue;
                        }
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
                } else if (const auto *gep = dyn_cast<GetElementPtrInst>(store->getPointerOperand())){
                    state.update(gep, state.get(store->getValueOperand()));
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

        bool handle_ext(const Instruction &instr){
            if (const auto *zext = dyn_cast<ZExtInst>(&instr)) {
                state.update_alias(zext, zext->getOperand(0));
                return true;
            }
            if (const auto *sext = dyn_cast<SExtInst>(&instr)) {
                state.update_alias(sext, sext->getOperand(0));
                return true;
            }
            return false;
        }

        bool handle_gep(const Instruction &instr){
            const auto *gep = dyn_cast<GetElementPtrInst>(&instr);
            if (!gep) return false;

            state.gep_index[gep] = state.get(gep->getOperand(2));

            return true;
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
            state.feasible = block_ctx == &(function.getEntryBlock());

            for (auto *parent : predecessors(block_ctx)) {
                if (!out[parent].feasible) continue; // Ignore infeasible parents

                state.feasible = true;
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
}


PreservedAnalyses instrumentFunction(Function &function) {
    if (function.getName() != "test") return PreservedAnalyses::all();

    RangeAnalysis::FunctionAnalyzer range_analyzer(function);
    // range_analyzer.debug_analysis(function);

    std::vector<std::pair<GetElementPtrInst*, long>> geps_to_instrument;
    for (auto &block: function){
        for (auto &instr: block){
            auto *gep = dyn_cast<GetElementPtrInst>(&instr);
            if (!gep) continue;

            if (!range_analyzer.is_feasible(&block)){
                errs() << "Skipped instrumentation for " << *gep << "\n";
                continue;
            }
            
            const auto range = range_analyzer.get_gep_index(&block, gep);
            long arr_size = 0; {
                if (const auto alloc = dyn_cast<AllocaInst>(gep->getOperand(0))){
                    if (const ArrayType* arrt = dyn_cast<ArrayType>(alloc->getAllocatedType())) {
                        arr_size = static_cast<long>(arrt->getNumElements());
                    }
                }
            }

            if (range.is_contained_fully(0, arr_size)){
                errs() << "Skipped instrumentation for " << *gep << "\n";
                continue;
            }

            geps_to_instrument.emplace_back(gep, arr_size);
        }
    }
    
    if (geps_to_instrument.empty()){
        return PreservedAnalyses::all();
    }

    const auto make_i64 = [&](long x) -> Value* {
        return ConstantInt::get(Type::getInt64Ty(function.getContext()), x);
    };

    // Add the sink block
    BasicBlock *sink = BasicBlock::Create(function.getContext(), "sink", &function); {
        IRBuilder<> builder(sink);
        builder.CreateRet(ConstantInt::get(Type::getInt32Ty(function.getContext()), -1));
    }

    for (const auto &[gep, array_size]: geps_to_instrument){
        errs() << "Instrumenting " << *gep << "\n";
        
        Value* cmp_or = nullptr; {
            IRBuilder<> builder(gep);
            const auto index = gep->getOperand(2);
            auto cmp1 = builder.CreateICmpSLT(index, make_i64(0));
            auto cmp2 = builder.CreateICmpSGE(index, make_i64(array_size));
    
            cmp_or = builder.CreateOr(cmp1, cmp2);
        }
        
        BasicBlock* gep_block = gep->getParent();
        BasicBlock* split = gep_block->splitBasicBlock(gep, "split"); {
            IRBuilder<> builder(gep_block->getTerminator());
            builder.CreateCondBr(cmp_or, sink, split);
            gep_block->getTerminator()->removeFromParent();
        }
    }

    return PreservedAnalyses::all();
}

//
// Registering the Function Pass (Don't change any code below)
//
class ArrayInstrumentationPass : public PassInfoMixin<ArrayInstrumentationPass> {
public:
    static bool isRequired() { return true; }

    PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM) {
        return instrumentFunction(F);
    };
};

}

extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo
llvmGetPassPluginInfo() {
    return {
        .APIVersion = LLVM_PLUGIN_API_VERSION,
        .PluginName = "Array InstrumentationPass",
        .PluginVersion = "v0.1",
        .RegisterPassBuilderCallbacks = [](PassBuilder &PB) {
            PB.registerPipelineParsingCallback(
                [](StringRef Name, FunctionPassManager &FPM, ArrayRef<PassBuilder::PipelineElement>) {
                    if (Name == "instrument-array-accesses") {
                        FPM.addPass(ArrayInstrumentationPass());
                        return true;
                    }
                    return false;
                });
        }
    };
}
