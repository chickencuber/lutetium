#define AIDS_IMPLEMENTATION
#define AIDS_SILENT_WARNINGS
#include "aids.h"
#define AIDS_CLI_IMPLEMENTATION
#include "aids_cli.h"
#include "analysis.h"
#include "ast.h"
#include "lexer.h"
#include "compile.h"
#include <stdio.h>

int main(int argc, char** argv) {
    auto parser = initArgParser(&DEFAULT_ALLOCATOR, "lutc",
                                "Compiler for lutetium\n\n"
                                "Happy coding!");
    argHelp(parser);
    Str* file = argString(parser, "file", "the input file");
    Str* out = argOption(parser, "output", "o", "the output file");
    // --target -t
    bool* dump_ast =
        argFlag(parser, "dump-ast", "a", .desc = "Dump the parsed AST");
    parseArgs(parser, argc, argv);

    char* f = str_to_cstr(*file, &DEFAULT_ALLOCATOR);
    auto fd = fopen(f, "rb");
    assert(fd != NULL, "could not open " STRING "\n", FMTSTRING(file));
    FREE(&DEFAULT_ALLOCATOR, f);

    Lexer lexer = createLexer(fd, &DEFAULT_ALLOCATOR);
    AST* ast = ast_parse_toplevel(&DEFAULT_ALLOCATOR, &lexer);

    freeLexer(&lexer);
    fclose(fd);

    analyze(ast, "main", true);

    if (*dump_ast)
        ast_display(ast);

    char* output = str_to_cstr(*out, &DEFAULT_ALLOCATOR);
    compile_to_file(ast, output);
    FREE(&DEFAULT_ALLOCATOR, output);
    ast_free(ast);
    freeArgParser(parser);

    return 0;
}
