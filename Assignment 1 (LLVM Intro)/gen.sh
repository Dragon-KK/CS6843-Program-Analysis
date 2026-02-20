# opt --print-passes | grep loop
# dot-cfg
# dot-callgraph,print-callgraph
# print<loops>,print<loopnest>

# simplifycfg :(
# print-cfg-sccs, print-callgraph-sccs

clang -cc1 $1 -emit-llvm