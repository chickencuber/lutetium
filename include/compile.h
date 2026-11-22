#pragma once

#include "ast.h"

void compile_to_file(AST* ast, const char* path, bool generate_main);
