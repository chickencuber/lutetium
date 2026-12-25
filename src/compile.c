#include "compile.h"
#include "aids.h"
#include "analysis.h"
#include "ast.h"

#include <libgccjit.h>
#include <stdint.h>
#include <stdio.h>

/*
 * libgccjit backend.
 *
 * The analyzer owns semantic types and scopes.  This file only attaches
 * libgccjit objects to Symbol.compiler_data and translates the analyzed AST.
 */

typedef struct StructInfo StructInfo;
struct StructInfo {
    String* mangled;
    gcc_jit_struct* jit_struct;
    gcc_jit_type* jit_type;
    gcc_jit_field** fields;
    size_t field_count;
    ParameterList* ast_fields;
};
typedef DA(StructInfo) StructList;

typedef struct Compiler Compiler;
struct Compiler {
    gcc_jit_context* ctx;
    Allocator* alloc;
    StructList structs;
};

static char* compile_string(Compiler* c, const String* string) {
    return from_string((String*)string, c->alloc);
}

static Pos ast_pos(const AST* ast) {
    return (Pos){.line = ast->line, .col = ast->col};
}

static bool string_ptr_equal(const String* a, const String* b) {
    return a != NULL && b != NULL && string_compare(*a, *b);
}

static StructInfo* find_struct_by_mangled(Compiler* c, const String* mangled) {
    if (mangled == NULL)
        return NULL;

    da_foreach(info, &c->structs) {
        if (string_ptr_equal(info->mangled, mangled))
            return info;
    }
    return NULL;
}

static StructInfo* get_struct_for_type(Compiler* c, Scope* scope,
                                       const Type* type) {
    assert(type != NULL && type->kind == TYPE_USER_DEFINED,
           "expected a user-defined type\n");

    const String* mangled = type->data.user_defined.mangled;
    if (mangled == NULL) {
        UserDefined* user_type =
            get_type(scope, type->data.user_defined.name,
                     (Pos){.line = type->line, .col = type->col});
        mangled = user_type->mangled;
    }

    StructInfo* info = find_struct_by_mangled(c, mangled);
    assert(info != NULL, "unknown or unsupported user-defined type\n");
    return info;
}

static gcc_jit_type* compile_type(Compiler* c, Scope* scope, Type* type);
static gcc_jit_rvalue* compile_expression(Compiler* c, AST* ast, Scope* scope,
                                          gcc_jit_block* block);
static gcc_jit_lvalue* compile_lvalue(Compiler* c, AST* ast, Scope* scope,
                                      gcc_jit_block* block);

static gcc_jit_type* compile_type(Compiler* c, Scope* scope, Type* type) {
    assert(type != NULL, "cannot compile a NULL type\n");

    switch (type->kind) {
    case TYPE_VOID:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_VOID);
    case TYPE_I8:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_INT8_T);
    case TYPE_I16:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_INT16_T);
    case TYPE_I32:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_INT32_T);
    case TYPE_I64:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_INT64_T);
    case TYPE_U8:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_UINT8_T);
    case TYPE_U16:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_UINT16_T);
    case TYPE_U32:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_UINT32_T);
    case TYPE_U64:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_UINT64_T);
    case TYPE_BOOL:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_BOOL);
    case TYPE_CSTR:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_CONST_CHAR_PTR);
    case TYPE_F32:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_FLOAT);
    case TYPE_F64:
        return gcc_jit_context_get_type(c->ctx, GCC_JIT_TYPE_DOUBLE);

    case TYPE_POINTER:
        return gcc_jit_type_get_pointer(
            compile_type(c, scope, type->data.pointer.child));

    case TYPE_USER_DEFINED:
        return get_struct_for_type(c, scope, type)->jit_type;

    case TYPE_FUNCTION: {
        ParameterList* params = &type->data.function.params;
        gcc_jit_type** jit_params = NULL;

        if (params->len != 0) {
            jit_params = ALLOC(c->alloc, sizeof(*jit_params) * params->len);
            for (size_t i = 0; i < params->len; i++)
                jit_params[i] = compile_type(c, scope, params->data[i].type);
        }

        gcc_jit_type* result = gcc_jit_context_new_function_ptr_type(
            c->ctx, NULL,
            compile_type(c, scope, type->data.function.return_type),
            (int)params->len, jit_params, type->data.function.va_args);

        if (jit_params != NULL)
            FREE(c->alloc, jit_params);
        return result;
    }

    case TYPE_NULL:
    case TYPE_INFER:
    default:
        assert(false, "unresolved or unsupported type in codegen\n");
        return NULL;
    }
}

/* Register all structs before defining any fields, allowing forward references.
 */
static void compile_structs(Compiler* c, AST* ast, Scope* scope) {
    ASTList* statements = &ast->data.block.statements;

    da_foreach(statement, statements) {
        AST* node = *statement;
        if (node->kind != AST_STRUCT)
            continue;

        UserDefined* user_type =
            get_type(scope, node->data.struct_def.name, ast_pos(node));
        assert(user_type->mangled != NULL,
               "struct has no analyzer-generated mangled name\n");

        char* jit_name = compile_string(c, user_type->mangled);
        gcc_jit_struct* jit_struct =
            gcc_jit_context_new_opaque_struct(c->ctx, NULL, jit_name);
        FREE(c->alloc, jit_name);
        assert(jit_struct != NULL, "failed to create opaque struct\n");

        StructInfo info = {
            .mangled = user_type->mangled,
            .jit_struct = jit_struct,
            .jit_type = gcc_jit_struct_as_type(jit_struct),
            .field_count = node->data.struct_def.fields.len,
            .ast_fields = &node->data.struct_def.fields,
        };

        if (info.field_count != 0)
            info.fields =
                ALLOC(c->alloc, sizeof(*info.fields) * info.field_count);
        da_append(&c->structs, info);
    }

    da_foreach(info, &c->structs) {
        for (size_t i = 0; i < info->field_count; i++) {
            Parameter* field = &info->ast_fields->data[i];
            char* field_name = compile_string(c, &field->name);
            info->fields[i] = gcc_jit_context_new_field(
                c->ctx, NULL, compile_type(c, scope, field->type), field_name);
            FREE(c->alloc, field_name);
            assert(info->fields[i] != NULL, "failed to create struct field\n");
        }

        gcc_jit_struct_set_fields(info->jit_struct, NULL,
                                  (int)info->field_count, info->fields);
    }
}

static Symbol* function_symbol(Scope* scope, String name, Pos pos) {
    return get_symbol(scope, name, pos);
}

static gcc_jit_function* compile_function(Compiler* c, AST* ast,
                                          bool is_definition) {
    String name;
    Type* return_type;
    ParameterList* params;
    Scope* fn_scope;
    Scope* lookup_scope;
    bool va_args;
    FnConv conv;
    String external_symbol = {0};

    if (ast->kind == AST_FUNCTION) {
        name = ast->data.function.name;
        return_type = ast->data.function.return_type;
        params = &ast->data.function.params;
        fn_scope = ast->data.function.scope;
        va_args = false;
        conv = CONV_LUT;
    } else {
        name = ast->data.function_decl.name;
        return_type = ast->data.function_decl.return_type;
        params = &ast->data.function_decl.params;
        fn_scope = ast->data.function_decl.scope;
        va_args = ast->data.function_decl.va_args;
        conv = ast->data.function_decl.conv;
        external_symbol = ast->data.function_decl.symbol;
    }

    assert(fn_scope != NULL, "function has no scope\n");
    lookup_scope = fn_scope->parent != NULL ? fn_scope->parent : fn_scope;
    Symbol* symbol = function_symbol(lookup_scope, name, ast_pos(ast));
    assert(symbol != NULL, "function symbol not found\n");

    if (symbol->compiler_data != NULL)
        return (gcc_jit_function*)symbol->compiler_data;

    gcc_jit_param** jit_params = NULL;
    if (params->len != 0)
        jit_params = ALLOC(c->alloc, sizeof(*jit_params) * params->len);

    for (size_t i = 0; i < params->len; i++) {
        Parameter* param = &params->data[i];
        char generated_name[32];
        char* allocated_name = NULL;
        const char* param_name;

        if (param->name.len != 0) {
            Symbol* param_symbol =
                get_symbol(fn_scope, param->name, ast_pos(ast));
            if (param_symbol->mangled != NULL) {
                allocated_name = compile_string(c, param_symbol->mangled);
                param_name = allocated_name;
            } else {
                snprintf(generated_name, sizeof(generated_name), "arg%zu", i);
                param_name = generated_name;
            }
        } else {
            snprintf(generated_name, sizeof(generated_name), "arg%zu", i);
            param_name = generated_name;
        }

        jit_params[i] = gcc_jit_context_new_param(
            c->ctx, NULL, compile_type(c, lookup_scope, param->type),
            param_name);
        if (allocated_name != NULL)
            FREE(c->alloc, allocated_name);
    }

    char* jit_name;
    if (symbol->mangled != NULL) {
        jit_name = compile_string(c, symbol->mangled);
    } else if (external_symbol.len != 0) {
        jit_name = compile_string(c, &external_symbol);
    } else {
        jit_name = compile_string(c, &name);
    }

    /* libgccjit currently uses the platform C ABI for generated functions. */
    (void)conv;
    gcc_jit_function* function = gcc_jit_context_new_function(
        c->ctx, NULL,
        is_definition ? GCC_JIT_FUNCTION_EXPORTED : GCC_JIT_FUNCTION_IMPORTED,
        compile_type(c, lookup_scope, return_type), jit_name, (int)params->len,
        jit_params, va_args);

    FREE(c->alloc, jit_name);
    if (jit_params != NULL)
        FREE(c->alloc, jit_params);

    assert(function != NULL, "failed to create JIT function\n");
    symbol->compiler_data = function;
    return function;
}

static gcc_jit_lvalue* compile_lvalue(Compiler* c, AST* ast, Scope* scope,
                                      gcc_jit_block* block) {
    assert(ast != NULL, "cannot compile NULL lvalue\n");

    switch (ast->kind) {
    case AST_IDENT: {
        Symbol* symbol = get_symbol(scope, ast->data.ident.name, ast_pos(ast));
        assert(symbol->compiler_data != NULL,
               "identifier has no compiled storage\n");
        return (gcc_jit_lvalue*)symbol->compiler_data;
    }

    case AST_UNOP:
        assert(ast->data.unop.op == UP_DEREF,
               "only dereference unary expressions are lvalues\n");
        return gcc_jit_rvalue_dereference(
            compile_expression(c, ast->data.unop.operand, scope, block), NULL);

    default:
        assert(false, "AST node is not an lvalue\n");
        return NULL;
    }
}

static gcc_jit_rvalue* compile_struct_initializer(Compiler* c, AST* ast,
                                                  Scope* scope,
                                                  gcc_jit_block* block) {
    UserDefined* user_type =
        get_type(scope, ast->data.struct_init.name, ast_pos(ast));
    StructInfo* info = find_struct_by_mangled(c, user_type->mangled);
    assert(info != NULL, "unknown struct initializer type\n");

    StructInitializerFields* init_fields = ast->data.struct_init.fields;
    if (init_fields == NULL || init_fields->len == 0)
        return gcc_jit_context_new_struct_constructor(
            c->ctx, NULL, info->jit_type, 0, NULL, NULL);

    gcc_jit_rvalue** values =
        CALLOC(c->alloc, info->field_count, sizeof(*values));
    da_foreach(init_field, init_fields) {
        size_t index = info->field_count;
        for (size_t i = 0; i < info->field_count; i++) {
            if (string_compare(info->ast_fields->data[i].name,
                               init_field->name)) {
                index = i;
                break;
            }
        }
        assert(index < info->field_count, "unknown struct initializer field\n");
        assert(values[index] == NULL, "duplicate struct initializer field\n");
        values[index] = compile_expression(c, init_field->value, scope, block);
    }

    gcc_jit_rvalue* result = gcc_jit_context_new_struct_constructor(
        c->ctx, NULL, info->jit_type, info->field_count, info->fields, values);
    FREE(c->alloc, values);
    assert(result != NULL, "failed to create struct constructor\n");
    return result;
}

static gcc_jit_rvalue* compile_expression(Compiler* c, AST* ast, Scope* scope,
                                          gcc_jit_block* block) {
    assert(ast != NULL, "cannot compile NULL expression\n");

    switch (ast->kind) {
    case AST_STRUCT_INIT:
        return compile_struct_initializer(c, ast, scope, block);

    case AST_UNOP: {
        AST* operand = ast->data.unop.operand;
        switch (ast->data.unop.op) {
        case UP_REF:
            return gcc_jit_lvalue_get_address(
                compile_lvalue(c, operand, scope, block), NULL);
        case UP_DEREF:
            return gcc_jit_lvalue_as_rvalue(
                compile_lvalue(c, ast, scope, block));
        case UP_LNOT:
            return gcc_jit_context_new_unary_op(
                c->ctx, NULL, GCC_JIT_UNARY_OP_LOGICAL_NEGATE,
                compile_type(c, scope, ast->type),
                compile_expression(c, operand, scope, block));
        case UP_NEG:
            return gcc_jit_context_new_unary_op(
                c->ctx, NULL, GCC_JIT_UNARY_OP_MINUS,
                compile_type(c, scope, ast->type),
                compile_expression(c, operand, scope, block));
        case UP_POS:
            return compile_expression(c, operand, scope, block);
        default:
            assert(false, "unsupported unary operator\n");
            return NULL;
        }
    }

    case AST_BINOP: {
        AST* lhs = ast->data.binop.lhs;
        AST* rhs = ast->data.binop.rhs;
        gcc_jit_rvalue* left;
        gcc_jit_rvalue* right;
        enum gcc_jit_binary_op op;

        if (ast->data.binop.op == OP_ASSIGN) {
            assert(block != NULL, "assignment requires a function block\n");
            gcc_jit_lvalue* destination = compile_lvalue(c, lhs, scope, block);
            right = compile_expression(c, rhs, scope, block);
            gcc_jit_block_add_assignment(block, NULL, destination, right);
            return gcc_jit_lvalue_as_rvalue(destination);
        }

        switch (ast->data.binop.op) {
        case OP_ADD:
            op = GCC_JIT_BINARY_OP_PLUS;
            break;
        case OP_SUB:
            op = GCC_JIT_BINARY_OP_MINUS;
            break;
        case OP_MUL:
            op = GCC_JIT_BINARY_OP_MULT;
            break;
        case OP_DIV:
            op = GCC_JIT_BINARY_OP_DIVIDE;
            break;
        case OP_MOD:
            op = GCC_JIT_BINARY_OP_MODULO;
            break;
        case OP_SHL:
            op = GCC_JIT_BINARY_OP_LSHIFT;
            break;
        case OP_SHR:
            op = GCC_JIT_BINARY_OP_RSHIFT;
            break;
        case OP_BAND:
            op = GCC_JIT_BINARY_OP_BITWISE_AND;
            break;
        case OP_BOR:
            op = GCC_JIT_BINARY_OP_BITWISE_OR;
            break;
        case OP_XOR:
            op = GCC_JIT_BINARY_OP_BITWISE_XOR;
            break;
        case OP_LAND:
            op = GCC_JIT_BINARY_OP_LOGICAL_AND;
            break;
        case OP_LOR:
            op = GCC_JIT_BINARY_OP_LOGICAL_OR;
            break;
        default:
            op = GCC_JIT_BINARY_OP_PLUS;
            break;
        }

        switch (ast->data.binop.op) {
        case OP_LT:
        case OP_GT:
        case OP_LE:
        case OP_GE:
        case OP_NE:
        case OP_EQ:
            left = compile_expression(c, lhs, scope, block);
            right = compile_expression(c, rhs, scope, block);
            switch (ast->data.binop.op) {
            case OP_LT:
                return gcc_jit_context_new_comparison(
                    c->ctx, NULL, GCC_JIT_COMPARISON_LT, left, right);
            case OP_GT:
                return gcc_jit_context_new_comparison(
                    c->ctx, NULL, GCC_JIT_COMPARISON_GT, left, right);
            case OP_LE:
                return gcc_jit_context_new_comparison(
                    c->ctx, NULL, GCC_JIT_COMPARISON_LE, left, right);
            case OP_GE:
                return gcc_jit_context_new_comparison(
                    c->ctx, NULL, GCC_JIT_COMPARISON_GE, left, right);
            case OP_NE:
                return gcc_jit_context_new_comparison(
                    c->ctx, NULL, GCC_JIT_COMPARISON_NE, left, right);
            case OP_EQ:
                return gcc_jit_context_new_comparison(
                    c->ctx, NULL, GCC_JIT_COMPARISON_EQ, left, right);
            default:
                break;
            }
            break;
        case OP_NULL:
        case OP_ASSIGN:
            break;
        default:
            left = compile_expression(c, lhs, scope, block);
            right = compile_expression(c, rhs, scope, block);
            return gcc_jit_context_new_binary_op(
                c->ctx, NULL, op, compile_type(c, scope, ast->type), left,
                right);
        }
        assert(false, "unsupported binary operator\n");
        return NULL;
    }

    case AST_INT_LITERAL:
        /* The analyzer currently exposes integer types through 64 bits.  The
         * cast preserves the low 64 bits and lets unsigned JIT types represent
         * values above LONG_MAX correctly. */
        return gcc_jit_context_new_rvalue_from_long(
            c->ctx, compile_type(c, scope, ast->type),
            (long)(uint64_t)ast->data.int_literal.value);

    case AST_BOOL_LIT:
        return gcc_jit_context_new_rvalue_from_int(
            c->ctx, compile_type(c, scope, ast->type),
            ast->data.bool_lit.value ? 1 : 0);

    case AST_STR_LITERAL: {
        char* value = compile_string(c, &ast->data.str_lit.value);
        gcc_jit_rvalue* result =
            gcc_jit_context_new_string_literal(c->ctx, value);
        FREE(c->alloc, value);
        return result;
    }

    case AST_IDENT: {
        gcc_jit_lvalue* value = compile_lvalue(c, ast, scope, block);
        return gcc_jit_lvalue_as_rvalue(value);
    }

    case AST_FUNCTION_CALL: {
        Symbol* symbol =
            get_symbol(scope, ast->data.function_call.name, ast_pos(ast));
        assert(symbol->compiler_data != NULL,
               "called function was not declared/compiled\n");
        gcc_jit_function* function = (gcc_jit_function*)symbol->compiler_data;
        ASTList* args = &ast->data.function_call.args;
        gcc_jit_rvalue** jit_args = NULL;

        if (args->len != 0) {
            jit_args = ALLOC(c->alloc, sizeof(*jit_args) * args->len);
            for (size_t i = 0; i < args->len; i++)
                jit_args[i] =
                    compile_expression(c, args->data[i], scope, block);
        }

        gcc_jit_rvalue* result = gcc_jit_context_new_call(
            c->ctx, NULL, function, (int)args->len, jit_args);
        if (jit_args != NULL)
            FREE(c->alloc, jit_args);
        return result;
    }

    default:
        assert(false, "unsupported expression in compile_expression\n");
        return NULL;
    }
}

static void compile_global(Compiler* c, AST* ast, Scope* scope) {
    Type* type = ast->data.var_decl.type;
    Symbol* symbol = get_symbol(scope, ast->data.var_decl.name, ast_pos(ast));
    assert(type != NULL && symbol->mangled != NULL,
           "global variable is missing its analyzed type or symbol name\n");

    char* name = compile_string(c, symbol->mangled);
    gcc_jit_lvalue* global =
        gcc_jit_context_new_global(c->ctx, NULL, GCC_JIT_GLOBAL_EXPORTED,
                                   compile_type(c, scope, type), name);
    FREE(c->alloc, name);
    assert(global != NULL, "failed to create global variable\n");
    symbol->compiler_data = global;
}

static void initialize_global(Compiler* c, AST* ast, Scope* scope) {
    if (ast->data.var_decl.val == NULL)
        return;
    Symbol* symbol = get_symbol(scope, ast->data.var_decl.name, ast_pos(ast));
    assert(symbol->compiler_data != NULL, "global was not created\n");
    gcc_jit_global_set_initializer_rvalue(
        (gcc_jit_lvalue*)symbol->compiler_data,
        compile_expression(c, ast->data.var_decl.val, scope, NULL));
}

static gcc_jit_block* compile_statement(Compiler* c, gcc_jit_function* function,
                                        gcc_jit_block* block, AST* ast,
                                        Scope* scope);

static gcc_jit_block* compile_block(Compiler* c, gcc_jit_function* function,
                                    gcc_jit_block* block, AST* ast) {
    Scope* block_scope = ast->data.block.scope;
    da_foreach(statement, &ast->data.block.statements) {
        if (block == NULL)
            break;
        block = compile_statement(c, function, block, *statement, block_scope);
    }
    return block;
}

static gcc_jit_block* compile_statement(Compiler* c, gcc_jit_function* function,
                                        gcc_jit_block* block, AST* ast,
                                        Scope* scope) {
    switch (ast->kind) {
    case AST_BLOCK:
        return compile_block(c, function, block, ast);

    case AST_IF: {
        gcc_jit_rvalue* condition =
            compile_expression(c, ast->data.if_stmt.cond, scope, block);
        gcc_jit_block* then_block = gcc_jit_function_new_block(function, NULL);
        gcc_jit_block* else_block = gcc_jit_function_new_block(function, NULL);
        gcc_jit_block_end_with_conditional(block, NULL, condition, then_block,
                                           else_block);

        gcc_jit_block* then_end = compile_statement(
            c, function, then_block, ast->data.if_stmt.then, scope);
        gcc_jit_block* else_end;
        if (ast->data.if_stmt.el != NULL) {
            else_end = compile_statement(c, function, else_block,
                                         ast->data.if_stmt.el, scope);
        } else {
            else_end = else_block;
        }

        if (then_end == NULL && else_end == NULL)
            return NULL;

        gcc_jit_block* after = gcc_jit_function_new_block(function, NULL);
        if (then_end != NULL)
            gcc_jit_block_end_with_jump(then_end, NULL, after);
        if (else_end != NULL)
            gcc_jit_block_end_with_jump(else_end, NULL, after);
        return after;
    }

    case AST_WHILE: {
        gcc_jit_block* condition_block =
            gcc_jit_function_new_block(function, NULL);
        gcc_jit_block* body_block = gcc_jit_function_new_block(function, NULL);
        gcc_jit_block* after_block = gcc_jit_function_new_block(function, NULL);
        gcc_jit_block_end_with_jump(block, NULL, condition_block);
        gcc_jit_rvalue* condition = compile_expression(
            c, ast->data.while_loop.cond, scope, condition_block);
        gcc_jit_block_end_with_conditional(condition_block, NULL, condition,
                                           body_block, after_block);
        gcc_jit_block* body_end = compile_statement(
            c, function, body_block, ast->data.while_loop.body, scope);
        if (body_end != NULL)
            gcc_jit_block_end_with_jump(body_end, NULL, condition_block);
        return after_block;
    }

    case AST_RETURN:
        if (ast->data.return_stmt.value == NULL) {
            gcc_jit_block_end_with_void_return(block, NULL);
        } else {
            gcc_jit_block_end_with_return(
                block, NULL,
                compile_expression(c, ast->data.return_stmt.value, scope,
                                   block));
        }
        return NULL;

    case AST_VARIABLE_DECLARATION: {
        Type* type = ast->data.var_decl.type;
        Symbol* symbol =
            get_symbol(scope, ast->data.var_decl.name, ast_pos(ast));
        assert(type != NULL && symbol->mangled != NULL,
               "local variable is missing its analyzed type or symbol name\n");
        char* name = compile_string(c, symbol->mangled);
        gcc_jit_lvalue* local = gcc_jit_function_new_local(
            function, NULL, compile_type(c, scope, type), name);
        FREE(c->alloc, name);
        assert(local != NULL, "failed to create local variable\n");
        symbol->compiler_data = local;

        if (ast->data.var_decl.val != NULL) {
            gcc_jit_block_add_assignment(
                block, NULL, local,
                compile_expression(c, ast->data.var_decl.val, scope, block));
        }
        return block;
    }

    case AST_EXPR_STMT:
        gcc_jit_block_add_eval(
            block, NULL,
            compile_expression(c, ast->data.expr_stmt.value, scope, block));
        return block;

    case AST_FUNCTION:
    case AST_FUNCTION_DECL:
    case AST_STRUCT:
        return block;

    default:
        assert(false, "unsupported statement in compile_statement\n");
        return block;
    }
}

static void compile_function_body(Compiler* c, AST* ast) {
    gcc_jit_function* function = compile_function(c, ast, true);
    gcc_jit_block* block = gcc_jit_function_new_block(function, NULL);
    assert(block != NULL, "failed to create function entry block\n");

    Scope* scope = ast->data.function.scope;
    ParameterList* params = &ast->data.function.params;
    for (size_t i = 0; i < params->len; i++) {
        Parameter* param = &params->data[i];
        Symbol* symbol = get_symbol(scope, param->name, ast_pos(ast));
        symbol->compiler_data = gcc_jit_param_as_lvalue(
            gcc_jit_function_get_param(function, (int)i));
    }

    block =
        compile_statement(c, function, block, ast->data.function.body, scope);
    if (block != NULL) {
        if (ast->data.function.return_type->kind == TYPE_VOID)
            gcc_jit_block_end_with_void_return(block, NULL);
        else
            assert(false, "non-void function reached end without returning\n");
    }
}

static void compile_ast(Compiler* c, AST* ast) {
    assert(ast->kind == AST_BLOCK && ast->data.block.toplevel,
           "expected top-level AST block\n");
    Scope* scope = ast->data.block.scope;

    compile_structs(c, ast, scope);

    /* Globals must exist before function bodies reference them. */
    da_foreach(statement, &ast->data.block.statements) {
        AST* node = *statement;
        if (node->kind == AST_VARIABLE_DECLARATION)
            compile_global(c, node, scope);
    }

    /* Declare every function before emitting bodies, supporting forward calls.
     */
    da_foreach(statement, &ast->data.block.statements) {
        AST* node = *statement;
        if (node->kind == AST_FUNCTION || node->kind == AST_FUNCTION_DECL)
            compile_function(c, node, node->kind == AST_FUNCTION);
    }

    da_foreach(statement, &ast->data.block.statements) {
        AST* node = *statement;
        if (node->kind == AST_VARIABLE_DECLARATION)
            initialize_global(c, node, scope);
    }

    da_foreach(statement, &ast->data.block.statements) {
        AST* node = *statement;
        if (node->kind == AST_FUNCTION)
            compile_function_body(c, node);
    }
}

void compile_to_file(AST* ast, const char* path) {
    Compiler c = {
        .ctx = gcc_jit_context_acquire(),
        .alloc = ast->alloc,
    };
    da_init(&c.structs, c.alloc);
    assert(c.ctx != NULL, "failed to acquire libgccjit context\n");
    gcc_jit_context_set_str_option(
        c.ctx, GCC_JIT_STR_OPTION_SPECIAL_CHARS_IN_FUNC_NAMES, ".");

    compile_ast(&c, ast);

    const char* error = gcc_jit_context_get_first_error(c.ctx);
    if (error != NULL) {
        fprintf(stderr, "libgccjit: %s\n", error);
    } else {
        gcc_jit_context_compile_to_file(c.ctx, GCC_JIT_OUTPUT_KIND_OBJECT_FILE,
                                        path);
        error = gcc_jit_context_get_first_error(c.ctx);
        if (error != NULL)
            fprintf(stderr, "libgccjit: %s\n", error);
    }

    da_foreach(info, &c.structs) {
        if (info->fields != NULL)
            FREE(c.alloc, info->fields);
    }
    da_free(&c.structs);
    gcc_jit_context_release(c.ctx);
}
