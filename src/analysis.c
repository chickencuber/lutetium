#include "analysis.h"
#include "aids.h"
#include "ast.h"
#include "lexer.h"

#include <stdint.h>

typedef enum {
    SIGN_ANY,
    SIGN_SIGNED,
    SIGN_UNSIGNED,
} SignConstraint;

// exists because Im lazy
String* new_string(Allocator* alloc) {
    String* str = ALLOC(alloc, sizeof(String));
    *str = string_create(alloc);
    return str;
}
Type* new_type(Allocator* alloc, TypeKind kind) {
    Type* type = ALLOC(alloc, sizeof(Type));

    *type = (Type){
        .alloc = alloc,
        .kind = kind,
    };

    return type;
}

// b is NULL safe
bool type_eq(const Type* a, const Type* b) {
    TypeKind ak = a->kind;
    TypeKind bk;
    if (b == NULL) {
        bk = TYPE_VOID;
    } else {
        bk = b->kind;
    }

    if (ak != bk)
        return false;

    switch (ak) {
    case TYPE_USER_DEFINED:
        return string_compare(*a->data.user_defined.mangled,
                              *b->data.user_defined.mangled);

    case TYPE_POINTER:
        return type_eq(a->data.pointer.child, b->data.pointer.child);

    case TYPE_FUNCTION: {
        if (a->data.function.conv != b->data.function.conv ||
            a->data.function.va_args != b->data.function.va_args ||
            !type_eq(a->data.function.return_type,
                     b->data.function.return_type) ||
            a->data.function.params.len != b->data.function.params.len)
            return false;

        for (size_t i = 0; i < a->data.function.params.len; i++) {
            if (!type_eq(a->data.function.params.data[i].type,
                         b->data.function.params.data[i].type))
                return false;
        }
    }
        return true;

    default:
        return true;
    }
}

bool is_lvalue(AST* ast) {
    switch (ast->kind) {
    case AST_IDENT:
        return true;
    case AST_UNOP:
        return ast->data.unop.op == UP_DEREF;
    default:
        return false;
    }
}

void free_scope(Scope* scope) {
    if (scope == NULL)
        return;
    type_free(scope->returnd_type);

    hm_free_call(&scope->symbols, d, {
        da_free(&d->key);
        if (d->value.mangled != NULL) {
            da_free(d->value.mangled);
            FREE(scope->alloc, d->value.mangled);
        }

        type_free(d->value.type);
    });

    hm_free_call(&scope->types, d, {
        da_free(&d->key);
        if (d->value.mangled != NULL) {
            da_free(d->value.mangled);
            FREE(scope->alloc, d->value.mangled);
        }
    });

    FREE(scope->alloc, scope);
}

Type* return_type(Scope* scope, Pos pos) {
    assert(scope != NULL, "not in a function at " POS "\n", FMTPOS(&pos));
    if (scope->returnd_type)
        return scope->returnd_type;
    return return_type(scope->parent, pos);
}

Type* type_clone(Allocator* alloc, const Type* type) {
    if (type == NULL)
        return NULL;

    Type* clone = ALLOC(alloc, sizeof(Type));
    *clone = *type;
    clone->alloc = alloc;

    switch (type->kind) {
    case TYPE_POINTER:
        clone->data.pointer.child = type_clone(alloc, type->data.pointer.child);
        break;

    case TYPE_FUNCTION: {
        clone->data.function.return_type =
            type_clone(alloc, type->data.function.return_type);

        ParameterList params = {0};
        da_init(&params, alloc);

        da_foreach(param, &type->data.function.params) {
            Parameter cloned = {
                .name = string_clone(&param->name, alloc),
                .type = type_clone(alloc, param->type),
            };

            da_append(&params, cloned);
        }

        clone->data.function.params = params;
    } break;

    case TYPE_USER_DEFINED:
        String other = type->data.user_defined.name;
        String* mangled = type->data.user_defined.mangled;
        if (mangled != NULL) {
            String* new = new_string(alloc);
            append_string(new, mangled);
            clone->data.user_defined.mangled = new;
        }
        clone->data.user_defined.name = string_clone(&other, alloc);
        break;

    default:
        break;
    }

    return clone;
}

bool type_is_integer(TypeKind kind) {
    switch (kind) {
    case TYPE_I8:
    case TYPE_I16:
    case TYPE_I32:
    case TYPE_I64:
    case TYPE_U8:
    case TYPE_U16:
    case TYPE_U32:
    case TYPE_U64:
    case TYPE_I128:
    case TYPE_U128:
        return true;

    default:
        return false;
    }
}

unsigned integer_width(TypeKind kind) {
    switch (kind) {
    case TYPE_I8:
    case TYPE_U8:
        return 8;

    case TYPE_I16:
    case TYPE_U16:
        return 16;

    case TYPE_I32:
    case TYPE_U32:
        return 32;

    case TYPE_I64:
    case TYPE_U64:
        return 64;

    case TYPE_I128:
    case TYPE_U128:
        return 128;

    default:
        return 0;
    }
}

unsigned float_width(TypeKind kind) {
    switch (kind) {
    case TYPE_F16:
        return 16;
    case TYPE_F32:
        return 32;
    case TYPE_F64:
        return 64;
    case TYPE_F128:
        return 128;

    default:
        return 0;
    }
}

bool is_float(TypeKind kind) {
    switch (kind) {
    case TYPE_F16:
    case TYPE_F32:
    case TYPE_F64:
    case TYPE_F128:
        return true;
    default:
        return false;
    }
}

bool is_signed(TypeKind kind) {
    switch (kind) {
    case TYPE_I8:
    case TYPE_I16:
    case TYPE_I32:
    case TYPE_I64:
    case TYPE_I128:
    case TYPE_F16:
    case TYPE_F32:
    case TYPE_F64:
    case TYPE_F128:
        return true;

    default:
        return false;
    }
}

bool integer_fits(u128 value, TypeKind kind) {
    switch (kind) {
    case TYPE_I8:
        return value <= INT8_MAX;
    case TYPE_I16:
        return value <= INT16_MAX;
    case TYPE_I32:
        return value <= INT32_MAX;
    case TYPE_I64:
        return value <= INT64_MAX;
    case TYPE_I128:
        return value <= INT128_MAX;

    case TYPE_U8:
        return value <= UINT8_MAX;
    case TYPE_U16:
        return value <= UINT16_MAX;
    case TYPE_U32:
        return value <= UINT32_MAX;
    case TYPE_U64:
        return value <= UINT64_MAX;
    case TYPE_U128:
        return true;

    default:
        return false;
    }
}

static TypeKind integer_type(unsigned width, bool is_signed) {
    switch (width) {
    case 8:
        return is_signed ? TYPE_I8 : TYPE_U8;
    case 16:
        return is_signed ? TYPE_I16 : TYPE_U16;
    case 32:
        return is_signed ? TYPE_I32 : TYPE_U32;
    case 128:
        return is_signed ? TYPE_I128 : TYPE_U128;
    default:
        return is_signed ? TYPE_I64 : TYPE_U64;
    }
}

TypeKind infer_integer_type(u128 value) {
    if (value <= INT32_MAX)
        return TYPE_I32;
    if (value <= INT64_MAX)
        return TYPE_I64;
    if (value <= INT128_MAX)
        return TYPE_I128;
    return TYPE_U128;
}

TypeKind infer_unsigned_integer_type(u128 value) {
    if (value <= UINT32_MAX)
        return TYPE_U32;
    if (value <= UINT32_MAX)
        return TYPE_U64;
    return TYPE_U128;
}

TypeKind infer_signed_integer_type(u128 value, Pos pos) {
    if (value <= INT32_MAX)
        return TYPE_I32;
    if (value <= INT64_MAX)
        return TYPE_I64;
    if (value <= INT128_MAX)
        return TYPE_I128;
    panic("integer doesn't fit at " POS "\n", FMTPOS(&pos));
}

TypeKind common_integer_type(TypeKind a, TypeKind b) {
    unsigned aw = integer_width(a);
    unsigned bw = integer_width(b);

    bool as = is_signed(a);
    bool bs = is_signed(b);

    if (as == bs)
        return integer_type(aw > bw ? aw : bw, as);

    if (as && aw > bw)
        return a;

    if (bs && bw > aw)
        return b;

    unsigned width = aw > bw ? aw : bw;
    return integer_type(width, false);
}
TypeKind common_float_type(TypeKind a, TypeKind b) {
    unsigned aw = float_width(a);
    unsigned bw = float_width(b);
    return aw > bw ? a : b;
}

/**
 * name will be cloned
 * mangled is null safe and ownership is transfered
 */
Symbol* add_symbol(Scope* scope, String name, String* mangled, Pos pos) {
    if (hm_has(&scope->symbols, name)) {
        panic("symbol '" STRING "' already exists at " POS "\n",
              FMTSTRING(&name), FMTPOS(&pos));
    }
    Symbol s = {
        .mangled = mangled,
    };
    hm_set(&scope->symbols, string_clone(&name, scope->alloc), s);
    return hm_get(&scope->symbols, name);
}

/**
 * name will be cloned
 * mangled is null safe and ownership is transfered
 */
UserDefined* add_type(Scope* scope, String name, String* mangled, Pos pos) {
    if (hm_has(&scope->types, name)) {
        panic("type '" STRING "' already exists at " POS "\n", FMTSTRING(&name),
              FMTPOS(&pos));
    }
    UserDefined s = {
        .mangled = mangled,
    };
    hm_set(&scope->types, string_clone(&name, scope->alloc), s);
    return hm_get(&scope->types, name);
}

Symbol* get_symbol(Scope* scope, String name, Pos pos) {
    assert(scope != NULL, "symbol '" STRING "' doesn't exist at: " POS "\n",
           FMTSTRING(&name), FMTPOS(&pos));

    Symbol* symbol = hm_get(&scope->symbols, name);

    if (symbol != NULL)
        return symbol;
    return get_symbol(scope->parent, name, pos);
}
UserDefined* get_type(Scope* scope, String name, Pos pos) {
    assert(scope != NULL, "type'" STRING "' doesn't exist at: " POS "\n",
           FMTSTRING(&name), FMTPOS(&pos));

    UserDefined* type = hm_get(&scope->types, name);

    if (type != NULL)
        return type;
    return get_type(scope->parent, name, pos);
}

// parent or modname is nullable, not both
Scope* create_scope(Allocator* alloc, Scope* parent, const char* modname) {
    Scope* scope = ALLOC(alloc, sizeof(Scope));
    uintptr_t idx;
    if (parent == NULL) {
        idx = (uintptr_t)modname;
    } else {
        idx = parent->children++;
    }

    *scope = (Scope){
        .alloc = alloc,
        .children = 0,
        .idx = idx,
        .parent = parent,
        .symbols = {0},
        .types = {0},
    };

    hm_init(&scope->symbols, alloc);
    hm_init(&scope->types, alloc);
    return scope;
}
Scope* append_scope(Scope* scope) {
    return create_scope(scope->alloc, scope, NULL);
}

/**
 * gives lut.[mod].[$(idx).*].
 * its up to the caller to add the name
 */
void mangle_name(Scope* scope, String* str) {
    if (scope == NULL) {
        append_cstr(str, "lut.");
        return;
    }
    mangle_name(scope->parent, str);
    if (scope->parent == NULL)
        string_appendf(str, "%s.", (const char*)(void*)scope->idx);
    else
        string_appendf(str, "%zu.", scope->idx);
}

void type_valid(Scope* scope, Type* type) {
    // TASK(20261122-015827-589-n6-c460e071): once I add alias types I need
    // this to actually do stuff
    if (type->kind == TYPE_USER_DEFINED) {
        //  do nothing with the value because I just want to check if it
        //  exists
        UserDefined* ty =
            get_type(scope, type->data.user_defined.name, ASPOS(type));
        if (ty->mangled != NULL) {
            String* s = new_string(type->alloc);
            append_string(s, ty->mangled);
            type->data.user_defined.mangled = s;
        }
    }
}

void sa_stmt(Allocator* alloc, AST* ast, Scope* scope);

void sa_block(Allocator* alloc, AST* ast, Scope* scope) {
    da_foreach(stmt, &ast->data.block.statements) {
        sa_stmt(alloc, *stmt, scope);
        if ((*stmt)->type != NULL) {
            if (ast->type != NULL) {
                type_free(ast->type);
            }
            ast->type = type_clone(alloc, (*stmt)->type);
            ast->type->col = (*stmt)->col;
            ast->type->line = (*stmt)->line;
        }
    }
}

void sa_struct_def(Allocator* alloc, AST* ast, Scope* scope) {
    auto st = &ast->data.struct_def;
    String* mangled = new_string(alloc);
    mangle_name(scope, mangled);
    append_string(mangled, &st->name);
    UserDefined* ud = add_type(scope, st->name, mangled, ASPOS(ast));
    ud->kind = UD_STRUCT;
    ud->data.struct_type.params = &st->fields;
    da_foreach(field, &st->fields) { type_valid(scope, field->type); }
}

void sa_fn_decl(Allocator* alloc, AST* ast, Scope* scope) {
    auto fn = &ast->data.function_decl;
    String* mangled = new_string(alloc);
    if (fn->conv == CONV_C || fn->symbol.len > 0) {
        if (fn->symbol.len > 0) {
            append_string(mangled, &fn->symbol);
        } else {
            da_free(mangled);
            FREE(alloc, mangled);
            mangled = NULL;
        }
    } else {
        mangle_name(scope, mangled);
        append_string(mangled, &fn->name);
    }
    Symbol* sym = add_symbol(scope, fn->name, mangled, ASPOS(ast));
    Type* ty = new_type(alloc, TYPE_FUNCTION);
    sym->type = ty;
    ty->data.function.conv = fn->conv;
    ty->data.function.va_args = fn->va_args;
    type_valid(scope, fn->return_type);
    ty->data.function.return_type = type_clone(alloc, fn->return_type);
    ParameterList params = {};
    da_init(&params, alloc);
    Scope* child = fn->scope = append_scope(scope);
    child->returnd_type = type_clone(alloc, fn->return_type);
    size_t idx = 0;
    da_foreach(param, &fn->params) {
        type_valid(scope, param->type);
        String name;
        if (param->name.len > 0) {
            name = string_clone(&param->name, alloc);
        } else {
            name = string_create(alloc);
            string_appendf(&name, "%zu", idx++);
            param->name = string_clone(&name, alloc);
        }
        Parameter p = {
            .type = type_clone(alloc, param->type),
            .name = name,
            SETPOS(param),
        };
        mangled = new_string(alloc);
        mangle_name(child, mangled);
        append_string(mangled, &name);
        Symbol* s = add_symbol(child, name, mangled, ASPOS(&p));
        s->type = type_clone(alloc, param->type);
        da_append(&params, p);
    }
    ty->data.function.params = params;
}

void sa_fn(Allocator* alloc, AST* ast, Scope* scope) {
    auto fn = &ast->data.function;
    String* mangled = new_string(alloc);
    mangle_name(scope, mangled);
    append_string(mangled, &fn->name);
    Symbol* sym = add_symbol(scope, fn->name, mangled, ASPOS(ast));
    Type* ty = new_type(alloc, TYPE_FUNCTION);
    sym->type = ty;
    ty->data.function.conv = CONV_LUT;
    ty->data.function.va_args = false;
    type_valid(scope, fn->return_type);
    ty->data.function.return_type = type_clone(alloc, fn->return_type);
    ParameterList params = {};
    da_init(&params, alloc);
    Scope* child = fn->scope = append_scope(scope);
    child->returnd_type = type_clone(alloc, fn->return_type);
    da_foreach(param, &fn->params) {
        type_valid(scope, param->type);
        Parameter p = {
            .type = type_clone(alloc, param->type),
            .name = string_clone(&param->name, alloc),
            SETPOS(param),
        };
        mangled = new_string(alloc);
        mangle_name(child, mangled);
        append_string(mangled, &param->name);
        Symbol* s = add_symbol(child, param->name, mangled, ASPOS(&p));
        s->type = type_clone(alloc, param->type);
        da_append(&params, p);
    }
    ty->data.function.params = params;
    sa_stmt(alloc, fn->body, child);
    assert(type_eq(ty->data.function.return_type, fn->body->type),
           "body's return type doesn't match function return type at " POS "\n",
           FMTPOS(fn->body->type));
}

void sa_int_lit(Allocator* alloc, AST* ast, Type* expected,
                SignConstraint signedness) {
    u128 v = ast->data.int_literal.value;
    if (expected == NULL) {
        TypeKind t;
        switch (signedness) {
        case SIGN_UNSIGNED:
            t = infer_unsigned_integer_type(v);
            break;
        case SIGN_SIGNED:
            t = infer_signed_integer_type(v, ASPOS(ast));
            break;
        case SIGN_ANY:
            t = infer_integer_type(v);
            break;
        }
        auto ty = new_type(alloc, t);
        ast->type = ty;
    } else {
        assert(integer_fits(v, expected->kind), "int doesnt fit at " POS "\n",
               FMTPOS(ast));
        ast->type = type_clone(alloc, expected);
    }
}

void sa_expr(Allocator* alloc, AST* ast, Scope* scope, Type* expected,
             SignConstraint signedness);

void sa_unop(Allocator* alloc, AST* ast, Scope* scope) {
    auto v = &ast->data.unop;

    switch (v->op) {
    case UP_NULL:
        unreachable();
    case UP_LNOT: {
        Type* boolt = new_type(alloc, TYPE_BOOL);
        sa_expr(alloc, v->operand, scope, boolt, SIGN_ANY);
        ast->type = boolt;
    } break;

    case UP_NEG:
        sa_expr(alloc, v->operand, scope, NULL, SIGN_SIGNED);
        ast->type = type_clone(alloc, v->operand->type);
        break;
    case UP_POS:
        sa_expr(alloc, v->operand, scope, NULL, SIGN_UNSIGNED);
        ast->type = type_clone(alloc, v->operand->type);
        break;
    case UP_DEREF:
        sa_expr(alloc, v->operand, scope, NULL, SIGN_ANY);
        assert(v->operand->type->kind == TYPE_POINTER,
               "cannot dereference non-pointer at " POS "\n", FMTPOS(ast));
        ast->type = type_clone(alloc, v->operand->type->data.pointer.child);
        break;

    case UP_REF: {
        sa_expr(alloc, v->operand, scope, NULL, SIGN_ANY);
        Type* ty = new_type(alloc, TYPE_POINTER);
        ty->data.pointer.child = type_clone(alloc, v->operand->type);
        ast->type = ty;
    } break;
    }
}

void sa_binop(Allocator* alloc, AST* ast, Scope* scope) {
    auto v = &ast->data.binop;

    switch (v->op) {
    case OP_NULL:
        unreachable();

    case OP_ADD:
    case OP_SUB:
    case OP_MUL:
    case OP_DIV: {
        sa_expr(alloc, v->lhs, scope, NULL, SIGN_ANY);
        sa_expr(alloc, v->rhs, scope, NULL, SIGN_ANY);

        TypeKind lhs = v->lhs->type->kind;
        TypeKind rhs = v->rhs->type->kind;

        assert((type_is_integer(lhs) || is_float(lhs)) &&
                   (type_is_integer(rhs) || is_float(rhs)),
               "operands must be numeric at " POS "\n", FMTPOS(ast));

        TypeKind common;
        if (type_is_integer(lhs) && type_is_integer(rhs)) {
            common = common_integer_type(lhs, rhs);
        } else if (is_float(lhs) && is_float(rhs)) {
            common = common_float_type(lhs, rhs);
        } else {
            // Mixed integer/float: the float type wins for now.
            common = is_float(lhs) ? lhs : rhs;
        }

        ast->type = new_type(alloc, common);
    } break;

    case OP_MOD:
    case OP_BAND:
    case OP_BOR:
    case OP_XOR: {
        sa_expr(alloc, v->lhs, scope, NULL, SIGN_ANY);
        sa_expr(alloc, v->rhs, scope, NULL, SIGN_ANY);

        TypeKind lhs = v->lhs->type->kind;
        TypeKind rhs = v->rhs->type->kind;

        assert(type_is_integer(lhs) && type_is_integer(rhs),
               "operands must be integers at " POS "\n", FMTPOS(ast));

        ast->type = new_type(alloc, common_integer_type(lhs, rhs));
    } break;

    case OP_SHL:
    case OP_SHR: {
        sa_expr(alloc, v->lhs, scope, NULL, SIGN_ANY);
        sa_expr(alloc, v->rhs, scope, NULL, SIGN_ANY);

        assert(type_is_integer(v->lhs->type->kind) &&
                   type_is_integer(v->rhs->type->kind),
               "operands must be integers at " POS "\n", FMTPOS(ast));

        ast->type = type_clone(alloc, v->lhs->type);
    } break;

    case OP_LT:
    case OP_GT:
    case OP_LE:
    case OP_GE: {
        sa_expr(alloc, v->lhs, scope, NULL, SIGN_ANY);
        sa_expr(alloc, v->rhs, scope, NULL, SIGN_ANY);

        TypeKind lhs = v->lhs->type->kind;
        TypeKind rhs = v->rhs->type->kind;

        assert((type_is_integer(lhs) || is_float(lhs)) &&
                   (type_is_integer(rhs) || is_float(rhs)),
               "operands must be numeric at " POS "\n", FMTPOS(ast));

        ast->type = new_type(alloc, TYPE_BOOL);
    } break;

    case OP_EQ:
    case OP_NE: {
        sa_expr(alloc, v->lhs, scope, NULL, SIGN_ANY);
        sa_expr(alloc, v->rhs, scope, NULL, SIGN_ANY);

        assert(type_eq(v->lhs->type, v->rhs->type),
               "operands must have matching types at " POS "\n", FMTPOS(ast));

        ast->type = new_type(alloc, TYPE_BOOL);
    } break;

    case OP_LAND:
    case OP_LOR: {
        Type* boolt = new_type(alloc, TYPE_BOOL);
        sa_expr(alloc, v->lhs, scope, boolt, SIGN_ANY);
        sa_expr(alloc, v->rhs, scope, boolt, SIGN_ANY);
        ast->type = boolt;
    } break;

    case OP_ASSIGN: {
        assert(is_lvalue(v->lhs), "not an lvalue at " POS "\n", FMTPOS(v->lhs));
        sa_expr(alloc, v->lhs, scope, NULL, SIGN_ANY);
        sa_expr(alloc, v->rhs, scope, v->lhs->type, SIGN_ANY);
        ast->type = type_clone(alloc, v->lhs->type);
    } break;
    }
}

void sa_call(Allocator* alloc, AST* ast, Scope* scope) {
    auto v = ast->data.function_call;
    Symbol* sym = get_symbol(scope, v.name, ASPOS(ast));
    Type* ty = sym->type;
    if (ty->kind == TYPE_POINTER)
        ty = ty->data.pointer.child;
    assert(ty->kind == TYPE_FUNCTION, "call to an uncallable at " POS "\n",
           FMTPOS(ast));
    auto fn = ty->data.function;

    ParameterList* params = &fn.params;
    ASTList* args = &ast->data.function_call.args;

    assert(fn.va_args ? args->len >= params->len : args->len == params->len,
           "incorrect argument count in function call at: " POS "\n",
           FMTPOS(ast));

    da_foreach_enum(i, arg, args) {
        Type* expected_arg = NULL;

        if (i < params->len)
            expected_arg = params->data[i].type;
        sa_expr(alloc, *arg, scope, expected_arg, SIGN_ANY);
        Type* actual = (*arg)->type;

        if (expected_arg != NULL) {
            assert(type_eq(actual, expected_arg),
                   "incorrect argument type at: " POS "\n", FMTPOS(*arg));
        }
    }

    ast->type = type_clone(alloc, fn.return_type);
}

void sa_struct_init(Allocator* alloc, AST* ast, Scope* scope) {
    auto v = ast->data.struct_init;
    UserDefined* ud = get_type(scope, v.name, ASPOS(ast));
    assert(ud->kind == UD_STRUCT, "type is not a struct at " POS "\n",
           FMTPOS(ast));
    ParameterList* fields = ud->data.struct_type.params;
    StructInitializerFields* initializers = v.fields;
    if (initializers != NULL) {
        da_foreach_enum(i, initializer, initializers) {
            Parameter* field = NULL;

            da_foreach(candidate, fields) {
                if (string_compare(initializer->name, candidate->name)) {
                    field = candidate;
                    break;
                }
            }

            Pos field_pos = {initializer->value->line, initializer->value->col};

            assert(field != NULL,
                   "unknown field '" STRING "' in struct '" STRING "' at: " POS
                   "\n",
                   FMTSTRING(&initializer->name), FMTSTRING(&v.name),
                   FMTPOS(&field_pos));

            for (size_t j = 0; j < i; j++) {
                assert(!string_compare(initializers->data[j].name,
                                       initializer->name),
                       "duplicate struct initializer field '" STRING
                       "' at: " POS "\n",
                       FMTSTRING(&initializer->name), FMTPOS(&field_pos));
            }

            sa_expr(alloc, initializer->value, scope, field->type, SIGN_ANY);

            assert(type_eq(initializer->value->type, field->type),
                   "initializer type mismatch for field '" STRING "' at: " POS
                   "\n",
                   FMTSTRING(&initializer->name), FMTPOS(&field_pos));
        }
    }
    ast->type = new_type(alloc, TYPE_USER_DEFINED);
    ast->type->data.user_defined.name = string_clone(&v.name, alloc);
    type_valid(scope, ast->type);
}

// expected is NULLable
void sa_expr(Allocator* alloc, AST* ast, Scope* scope, Type* expected,
             SignConstraint signedness) {
    switch (ast->kind) {
    case AST_INT_LITERAL:
        sa_int_lit(alloc, ast, expected, signedness);
        break;
    case AST_STR_LITERAL: {
        auto ty = new_type(alloc, TYPE_CSTR);
        ast->type = ty;
    } break;
    case AST_BOOL_LIT: {
        auto ty = new_type(alloc, TYPE_BOOL);
        ast->type = ty;
    } break;
    case AST_IDENT: {
        Symbol* s = get_symbol(scope, ast->data.ident.name, ASPOS(ast));
        ast->type = type_clone(alloc, s->type);
    } break;
    case AST_FUNCTION_CALL:
        sa_call(alloc, ast, scope);
        break;
    case AST_BINOP:
        sa_binop(alloc, ast, scope);
        break;
    case AST_UNOP:
        sa_unop(alloc, ast, scope);
        break;
    case AST_STRUCT_INIT:
        sa_struct_init(alloc, ast, scope);
        break;
    default:
        panic("unknown expr" ASTF " at " POS "\n", FMTAST(ast->kind),
              FMTPOS(ast));
    }
    if (signedness == SIGN_SIGNED) { // I only care if it needs to be signed
        assert(is_float(ast->type->kind) || type_is_integer(ast->type->kind),
               "type must be an integer or float at " POS "\n", FMTPOS(ast));
        assert(is_signed(ast->type->kind), "type must be signed at " POS "\n",
               FMTPOS(ast));
    }
    if (expected == NULL)
        return;

    assert(type_eq(ast->type, expected), "types must be equal at " POS "\n",
           FMTPOS(ast));
}

void sa_if(Allocator* alloc, AST* ast, Scope* scope) {
    auto v = &ast->data.if_stmt;
    auto boolt = new_type(alloc, TYPE_BOOL);
    sa_expr(alloc, v->cond, scope, boolt, SIGN_ANY);
    type_free(boolt);
    sa_stmt(alloc, v->then, scope);
    if (v->el != NULL) {
        sa_stmt(alloc, v->el, scope);
        if (v->then->type != NULL && v->el->type != NULL) {
            assert(type_eq(v->then->type, v->el->type),
                   "return types of it stmt not equal at " POS "\n",
                   FMTPOS(ast));
            ast->type = type_clone(alloc, v->then->type);
        }
    }
}
void sa_while(Allocator* alloc, AST* ast, Scope* scope) {
    auto v = &ast->data.while_loop;
    auto boolt = new_type(alloc, TYPE_BOOL);
    sa_expr(alloc, v->cond, scope, boolt, SIGN_ANY);
    type_free(boolt);
    sa_stmt(alloc, v->body, scope);
    if (v->body->type != NULL) {
        ast->type = type_clone(alloc, v->body->type);
    }
}

void sa_stmt(Allocator* alloc, AST* ast, Scope* scope) {
    switch (ast->kind) {
    case AST_FUNCTION:
        sa_fn(alloc, ast, scope);
        break;
    case AST_FUNCTION_DECL:
        sa_fn_decl(alloc, ast, scope);
        break;
    case AST_RETURN:
        sa_expr(alloc, ast->data.return_stmt.value, scope,
                return_type(scope, ASPOS(ast)), SIGN_ANY);
        ast->type = type_clone(alloc, ast->data.return_stmt.value->type);
        break;
    case AST_EXPR_STMT:
        sa_expr(alloc, ast->data.expr_stmt.value, scope, NULL, SIGN_ANY);
        break;
    case AST_BLOCK: {
        Scope* child = ast->data.block.scope = append_scope(scope);
        sa_block(alloc, ast, child);
    } break;
    case AST_VARIABLE_DECLARATION: {
        String* mangle = new_string(alloc);
        auto v = &ast->data.var_decl;
        append_string(mangle, &v->name);
        Symbol* sym = add_symbol(scope, v->name, mangle, ASPOS(ast));
        if (v->type->kind == TYPE_INFER) {
            type_free(v->type);
            sa_expr(alloc, v->val, scope, NULL, SIGN_ANY);
            sym->type = type_clone(alloc, v->val->type);
            v->type = type_clone(alloc, sym->type);
        } else {
            sa_expr(alloc, v->val, scope, v->type, SIGN_ANY);
        }
    } break;
    case AST_IF:
        sa_if(alloc, ast, scope);
        break;
    case AST_WHILE:
        sa_while(alloc, ast, scope);
        break;
    case AST_STRUCT:
        sa_struct_def(alloc, ast, scope);
        break;
    default:
        panic("unknown stmt " ASTF " at " POS "\n", FMTAST(ast->kind),
              FMTPOS(ast));
    }
}

void analyze(AST* ast, const char* modname, bool gen_main) {
    assert(ast->kind == AST_BLOCK && ast->data.block.toplevel,
           "expected to be a top level statement\n");

    Allocator* alloc = ast->alloc;
    Scope* scope = ast->data.block.scope = create_scope(alloc, NULL, modname);

    sa_block(alloc, ast, scope);

    if (!gen_main)
        return;

    String name = string_create(alloc);
    append_cstr(&name, "main");

    Symbol* sym = get_symbol(scope, name, (Pos){});

    assert(sym->type->kind == TYPE_FUNCTION,
           "main is not a function at " POS "\n", FMTPOS(sym->type));

    assert(sym->type->data.function.params.len == 0,
           "main must take no arguments at " POS "\n", FMTPOS(sym->type));

    Type* return_ty = type_clone(alloc, sym->type->data.function.return_type);

    // Create the generated function
    AST* mainfn = ALLOC(alloc, sizeof(AST));
    *mainfn = (AST){
        .alloc = alloc,
        .kind = AST_FUNCTION,
        .line = 0,
        .col = 0,
        .data.function =
            {
                .name = string_create(alloc),
                .return_type = return_ty,
                .params = {0},
                .scope = append_scope(scope),
            },
    };

    auto fn = &mainfn->data.function;
    append_cstr(&fn->name, ".lut.main");

    da_init(&fn->params, alloc);
    fn->scope->returnd_type = type_clone(alloc, return_ty);

    // Register generated function in the parent scope
    String* mangled = new_string(alloc);
    mangle_name(scope, mangled);
    append_string(mangled, &fn->name);

    Symbol* generated = add_symbol(scope, fn->name, mangled, (Pos){});
    generated->type = new_type(alloc, TYPE_FUNCTION);

    generated->type->data.function = (typeof(generated->type->data.function)){
        .return_type = type_clone(alloc, return_ty),
        .params = {0},
        .va_args = false,
        .conv = CONV_LUT,
    };

    da_init(&generated->type->data.function.params, alloc);

    // Create function body
    fn->body = ALLOC(alloc, sizeof(AST));
    *fn->body = (AST){
        .alloc = alloc,
        .kind = AST_BLOCK,
        .line = 0,
        .col = 0,
        .data.block =
            {
                .scope = append_scope(fn->scope),
                .statements = {0},
                .toplevel = false,
            },
    };

    da_init(&fn->body->data.block.statements, alloc);

    // Create main() call
    AST* call = ALLOC(alloc, sizeof(AST));
    *call = (AST){
        .alloc = alloc,
        .kind = AST_FUNCTION_CALL,
        .line = 0,
        .col = 0,
        .type = type_clone(alloc, return_ty),
        .data.function_call =
            {
                .name = string_clone(&name, alloc),
                .args = {0},
            },
    };

    da_init(&call->data.function_call.args, alloc);

    // Create return statement
    AST* ret = ALLOC(alloc, sizeof(AST));
    *ret = (AST){
        .alloc = alloc,
        .kind = AST_RETURN,
        .line = 0,
        .col = 0,
        .type = type_clone(alloc, return_ty),
        .data.return_stmt =
            {
                .value = call,
            },
    };

    da_append(&fn->body->data.block.statements, ret);

    // Append generated function to the AST
    da_append(&ast->data.block.statements, mainfn);
    da_free(&name);
}
