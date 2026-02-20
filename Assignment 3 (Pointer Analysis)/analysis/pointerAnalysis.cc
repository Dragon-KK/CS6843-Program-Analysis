#include <map>
#include <utility>
#include <vector>
#include "llvm/Pass.h"
#include "llvm/IR/Module.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Analysis/CFG.h"

using namespace llvm;

using ValueSet = SmallPtrSet<const Value *, 8>;


class PointerAnalysis
{
	using Term = std::pair<const Value*, int>;
	struct InterestingStatments{
		std::vector<std::pair<const Value*, const Value*>> address_of; // first = &second
		std::vector<std::pair<const Value*, const Value*>> copy; // first = second
		std::vector<std::pair<const Term, const Term>> load_store; // ***first = ***second
		std::vector<std::pair<const Term, const Value*>> store_ref; // ***first = &second
	};

	const Function &Fn;
	llvm::DenseMap<const Value *, SmallPtrSet<const Value *, 8>> pointsTo; /* You MUST use this Map*/

	std::map<const Value*, SmallPtrSet<const Value*, 8>> edges;

	void analyze(){
		// Use a graph based method to compute Andersons ptsto set :)

		const auto interesting_statements = get_interesting_statements();

		handle_address_of(interesting_statements.address_of);
		handle_copy(interesting_statements.copy);
		propogate_information();

		bool reached_fixed_point = false;

		while(!reached_fixed_point){
			reached_fixed_point = true;
			
			reached_fixed_point &= !handle_load_store(interesting_statements.load_store);
			reached_fixed_point &= !handle_store_ref(interesting_statements.store_ref);
			reached_fixed_point &= !propogate_information();
		}
	}

	// p = &q;
	// Append directly to the ptsto set, returns true if change was made
	bool handle_address_of(const std::vector<std::pair<const Value*, const Value*>> &statements){
		for (const auto &[p, q]: statements){
			pointsTo[p].insert(q);
		}
		return !statements.empty();
	}

	// p = q;
	// Add edges, returns true if change was made
	bool handle_copy(const std::vector<std::pair<const Value*, const Value*>> &statements){
		for (const auto &[p, q]: statements){
			edges[q].insert(p);
		}
		return !statements.empty();
	}

	// ***p = ***q;
	// Add edges based on the ptsto set, returns true if change was made
	bool handle_load_store(const std::vector<std::pair<const Term, const Term>> &statements){
		bool changed = false;
		
		for (const auto &[p, q]: statements){
			for (const auto &x: get_values_at_depth(p.first, p.second)){
				for (const auto &y: get_values_at_depth(q.first, q.second - 1)){
					changed |= edges[y].insert(x).second;
				}
			}
		}
		return changed;
	}

	// ***p = &q;
	// Propogate information in the store_ref statements, returns true if change was made
	bool handle_store_ref(const std::vector<std::pair<const Term, const Value*>> &statements){
		bool changed = false;
		
		for (const auto &[p, q]: statements){
			for (const auto &x: get_values_at_depth(p.first, p.second)){
				changed |= pointsTo[x].insert(q).second;
			}
		}
		return changed;
	}

	// Propogates ptsto information, returns true if change was made
	bool propogate_information(){
		// The topological ordering (in case of cycles, give a good enough ordering)
		std::vector<const Value*> ordering; {
			std::set<const Value*> visited;

			const auto dfs = [&](const auto dfs, const Value* node) -> void {
				visited.insert(node);
				for (const auto &adj: edges[node]){
					if (!visited.count(adj)) dfs(dfs, adj);
				}
				ordering.push_back(node);
			};

			for (const auto &[node, _]: edges){
				if (!visited.count(node)) dfs(dfs, node);
			}

			std::reverse(ordering.begin(), ordering.end());
		}

		bool changed = false;
		for (const auto &node: ordering){
			for (const auto &child: edges[node]){
				for (const auto &info: pointsTo[node]){
					changed |= pointsTo[child].insert(info).second;
				}
			}
		}

		return changed;
	}

	// Get the values at distance `depth` from `value` in the ptsto graph
	std::set<const Value*> get_values_at_depth(const Value* value, int depth){
		std::set<const Value*> frontier = {value};
		for (int _ = 0; _ < depth; ++_){
			std::set<const Value*> next;
			for (const auto &node: frontier){
				for (const auto &adj: pointsTo[node]){
					next.insert(adj);
				}
			}
			frontier = next;
		}

		return frontier;
	}

	// Get all the statements that effect anderson analysis
	InterestingStatments get_interesting_statements(){
		InterestingStatments statements;

		// Maps temporary variable to the Term
		std::map<const Value*, Term> variable_map;

		const auto get_term = [&](const Value* variable) -> Term {
			if (variable_map.count(variable)) return variable_map.at(variable);

			return {variable, 0};
		};

		// Handle statements inside the function
		for (const auto &block: Fn){
			for (const auto &instr: block){
				if (const auto *load = dyn_cast<LoadInst>(&instr)) {
					auto term = get_term(load->getPointerOperand());
					++term.second;

					variable_map[load] = term;
					continue;
				}
				
				if (const auto *store = dyn_cast<StoreInst>(&instr)) {
					// Ignore the a = 4; type of lines (I don't really need to, but why not)
					if (dyn_cast<ConstantInt>(store->getValueOperand())) continue;

					const auto lhs = get_term(store->getPointerOperand());
					const auto rhs = get_term(store->getValueOperand());

					// Allow all types of pointer statements
					if (lhs.second == 0 and rhs.second == 0){
						// p = &q
						statements.address_of.emplace_back(lhs.first, rhs.first);
					} else if (lhs.second == 0 and rhs.second == 1){
						// p = q
						statements.copy.emplace_back(lhs.first, rhs.first);
					} else if (rhs.second == 0){
						// ***p = &q;
						statements.store_ref.emplace_back(lhs, rhs.first);
					} else {
						// ***p = ***q
						statements.load_store.emplace_back(lhs, rhs);
					}
					continue;
				}
			}
		}

		// Handle global statements
		for (const auto &gv: Fn.getParent()->globals())
		{
			if (gv.getNumOperands() > 0)
			{
				const auto operand = gv.getOperand(0);
				if (pointsTo.count(operand)){
					// g = &h;
					statements.address_of.emplace_back(&gv, operand);
				}
			}
		}

		return statements;
	}

	// Not really required for the correctnes of the analysis.
	// (I lied, I use this when handling inline global variable definitions)
	// This is just to get rid of the "Did you forget" error when a and b are not used
	void initialize_points_to(){
		for (const GlobalVariable &gv : Fn.getParent()->globals())
		{
			if (gv.hasName())
			{
				pointsTo[&gv]; // Default construct
			}
		}
		
		for (const auto &block :Fn)
		{
			for (const auto &instr: block)
			{
				// Get all the memory obejects.
				for (DbgVariableRecord &DVR : filterDbgVars(instr.getDbgRecordRange())){
					pointsTo[DVR.getAddress()]; // Default construct
				}
			}
		}
	}

public:
	explicit PointerAnalysis(const Function &F) : Fn(F)
	{
		// I made the ptsto map into a member variable >_<
		initialize_points_to();
		analyze();

		// Do not modify the code below. ok
		std::map<StringRef, Value *> programVariables;
		const Module *m = Fn.getParent();

		for (const GlobalVariable &gv : m->globals())
		{
			if (gv.hasName())
			{
				programVariables[gv.getName()] = const_cast<llvm::GlobalVariable *>(&gv);
			}
		}

		for (auto &BB : Fn)
		{
			for (auto &I : BB)
			{
				// Get all the memory obejects.
				for (DbgVariableRecord &DVR : filterDbgVars(I.getDbgRecordRange()))
					programVariables[DVR.getVariable()->getName()] = DVR.getAddress();
			}
		}

		StringRef varA = "a";
		StringRef varB = "b";

		const Value *valA = programVariables[varA];
		const Value *valB = programVariables[varB];

		auto itA = pointsTo.find(valA);
		auto itB = pointsTo.find(valB);

		if (itA != pointsTo.end() && itB != pointsTo.end())
		{
			const ValueSet &setA = itA->second;
			const ValueSet &setB = itB->second;

			// Collect intersection
			std::vector<std::string> names;
			for (const Value *v : setA)
			{
				if (setB.count(v))
				{
					if (v->hasName())
					{
						names.push_back(v->getName().str());
					}
					else
					{
						for (const auto &entry : programVariables)
						{
							if (entry.second == v)
							{
								names.push_back(entry.first.str());
								break;
							}
						}
					}
				}
			}

			std::sort(names.begin(), names.end());

			// Print
			llvm::errs() << "{ ";
			if (names.empty())
			{
				llvm::errs() << "}";
			}
			else
			{
				for (size_t i = 0; i < names.size(); i++)
				{
					llvm::errs() << names[i];
					if (i + 1 < names.size())
						llvm::errs() << " ";
				}
				llvm::errs() << " }";
			}
			llvm::errs() << "\n";
		}
		else
		{
			llvm::errs() << "Did you forget to actually implement the pass?\n";
		}
	}
};

// Pointer Analysis
void analyseFunction(Module &M)
{

	std::map<StringRef, Value *> programVariables;
	for (Function &F : M)
	{
		PointerAnalysis andersen(F);
	}
}

// Registering the Function Pass (Don't change any code below)
class PointerAnalysisPass : public PassInfoMixin<PointerAnalysisPass>
{
public:
	static bool isRequired() { return true; }

	PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM)
	{
		analyseFunction(M);
		return PreservedAnalyses::all();
	};
};

extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo
llvmGetPassPluginInfo()
{
	return {
		.APIVersion = LLVM_PLUGIN_API_VERSION,
		.PluginName = "Pointer Analysis Pass",
		.PluginVersion = "v0.1",
		.RegisterPassBuilderCallbacks = [](PassBuilder &PB)
		{
			PB.registerPipelineParsingCallback(
				[](StringRef Name, ModulePassManager &MPM, ArrayRef<PassBuilder::PipelineElement>)
				{
					if (Name == "pointer-analysis")
					{
						MPM.addPass(PointerAnalysisPass());
						return true;
					}
					return false;
				});
		}};
}
