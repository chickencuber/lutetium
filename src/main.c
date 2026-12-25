#define AIDS_IMPLEMENTATION
#define AIDS_SILENT_WARNINGS
#include "aids.h"
#define AIDS_CLI_IMPLEMENTATION
#include "aids_cli.h"
#include "analysis.h"
#include "ast.h"
#include "compile.h"
#include "lexer.h"
#include <stdio.h>

#define DEFAULT_TARGET "x86_64-linux"

typedef struct Target Target;
struct Target {
    Targets target;
    const char* ex;
    const char* exex;
    bool can_link;
};

Target target_from_str(Str str) {
#define ENUM(s, k, ex, cl, exex, _)                                            \
    if (str_equal_cstr(str, s))                                                \
        return (Target){TARGET_##k, ex, exex, cl};                             \
    else
    TARGETS(ENUM)
    panic("unknown target " STRING "\nuse --help or -h for help\n",
          FMTSTRING(&str));
#undef ENUM
}

int main(int argc, char** argv) {
#define ENUM(str, _, __, ___, ____, _____) "\n    " str
    auto parser = initArgParser(&DEFAULT_ALLOCATOR, "lutc",
                                "Compiler for lutetium\n\n"
                                "Targets:" TARGETS(ENUM),
                                "Happy coding!");
#undef ENUM
    argHelp(parser);
    Str* file = argString(parser, "file", "the input file");
    Str* out = argOption(parser, "output", "o", "the output file");
    Str* t = argOption(parser, "target", "t", .desc = "compile to a target",
                       .default_value = DEFAULT_TARGET);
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

    Target target = target_from_str(*t);
    char* output;
    Codegen* cg =
        create_codegen(&DEFAULT_ALLOCATOR, ast, "main", target.target);
    if (out->len > 0) {
        output = str_to_cstr(*out, &DEFAULT_ALLOCATOR);
    } else {
        String s = string_create(&DEFAULT_ALLOCATOR);
        string_appendf(&s, STRING "%s", FMTSTRING(file), target.ex);
        output = from_string(&s, &DEFAULT_ALLOCATOR);
        da_free(&s);
    }
    compile_to_file(cg, output);
    FREE(&DEFAULT_ALLOCATOR, output);
    free_codegen(cg);
    ast_free(ast);
    freeArgParser(parser);

    return 0;
}
