# Assignment 3: Andersen-Style Pointer Analysis

**Course:** CS6843 - Program Analysis  
**Deadline:** Thursday, October 02, 2025, 11:59 PM IST

---

## Overview

In this assignment, you will implement **Andersen’s pointer analysis** using LLVM.  
You will populate a `pointsTo` map for LLVM `Value*` objects representing variables in SSA form.  

**Key points:**

- All test cases will contain pointers named `a` and `b`.
- Your task is to compute their points-to sets and determine whether they alias.

---

## Files and Setup

- **Implementation file:** `analysis/pointerAnalysis.cc`
- **Build project:**  
```bash
./build.sh
```

- **Run a single testcase:**
```bash
./run testcases/testcase1.c
```

- **Run all testcases:**
```bash
./run_tests.sh
```
