#pragma once

#include "ast.h"

// flagname, enumname, extension if object, can link, extension if exe, llvm target name
#define TARGETS(X)                                                             \
    X("x86_64-linux", X86_64_LINUX, ".o", true, "", "x86_64-pc-linux-gnu")                            \
    X("anvil-ir", ANVIL_IR, ".air", false, "", "")

#define ENUM(_, kind, __, ___, ____, _____) TARGET_##kind,
typedef enum { TARGETS(ENUM) } Targets;
#undef ENUM

typedef struct Codegen Codegen;

Codegen* create_codegen(Allocator* alloc, AST* ast, const char* modname,
                        Targets target);
bool compile_to_file(Codegen* cg, const char* output);
void free_codegen(Codegen* cg);
