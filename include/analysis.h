#pragma once
#include "aids.h"
#include "ast.h"

typedef enum {
    UD_STRUCT,
} UDTypeKind;

typedef struct UserDefined UserDefined;
struct UserDefined {
    UDTypeKind kind;
    String* mangled;
    union {
        struct {
            ParameterList* params; // unowned
        } struct_type;
    } data;
    void* compiler_data;
};

typedef HM(String, UserDefined) UDSymbols;

typedef struct Symbol Symbol;
struct Symbol {
    Type* type; // owned
    String* mangled;
    void* compiler_data;
};
typedef HM(String, Symbol) Symbols;

struct Scope {
    uintptr_t children, idx; //works because Im only pushing not poping
    Allocator* alloc;
    Scope* parent;
    Symbols symbols;
    UDSymbols types;
    Type* returnd_type; //nullable owned
};

void analyze(AST*, const char*, bool);
Symbol* get_symbol(Scope* scope, String name, Pos pos);
UserDefined* get_type(Scope* scope, String name, Pos pos);
