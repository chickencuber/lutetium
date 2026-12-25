#pragma once
#include <stdbool.h>

bool llvm_mc_assemble(const char* assembly, const char* triple, const char* output_path);
