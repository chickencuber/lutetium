#include "compile.h"
#include "aids.h"
#include "analysis.h"
#include "ast.h"
#include "lexer.h"

#include "llvm-mc.h"

#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>

struct Codegen {
    Allocator* alloc;
    anvil_ctx_t* ctx;
    anvil_module_t* mod;
    Targets target;
};

static anvil_block_t* current_block(Codegen* cg, anvil_func_t* func) {
    anvil_block_t* active = anvil_get_insert_block(cg->ctx);
    return active ? active : anvil_func_get_entry(func);
}

static bool block_terminated(Codegen* cg, anvil_func_t* func) {
    anvil_block_t* bb = current_block(cg, func);
    return bb ? anvil_block_has_terminator(bb) : false;
}

anvil_type_t* cc_type(Allocator* alloc, Codegen* cg, Type* type, Scope* scope);

static anvil_value_t* default_zero_value(Codegen* cg, Type* ret_type,
                                         Scope* scope, Allocator* alloc) {
    switch (ret_type->kind) {
    case TYPE_BOOL:
        return anvil_const_i1(cg->ctx, false);
    case TYPE_I8:
        return anvil_const_i8(cg->ctx, 0);
    case TYPE_I16:
        return anvil_const_i16(cg->ctx, 0);
    case TYPE_I32:
        return anvil_const_i32(cg->ctx, 0);
    case TYPE_I64:
        return anvil_const_i64(cg->ctx, 0);
    case TYPE_U8:
        return anvil_const_u8(cg->ctx, 0);
    case TYPE_U16:
        return anvil_const_u16(cg->ctx, 0);
    case TYPE_U32:
        return anvil_const_u32(cg->ctx, 0);
    case TYPE_U64:
        return anvil_const_u64(cg->ctx, 0);
    case TYPE_F32:
        return anvil_const_f32(cg->ctx, 0.0f);
    case TYPE_F64:
        return anvil_const_f64(cg->ctx, 0.0);
    case TYPE_POINTER:
    case TYPE_CSTR:
        return anvil_const_null(cg->ctx, cc_type(alloc, cg, ret_type, scope));
    default:
        return NULL;
    }
}

const char* target_to_name(Targets target) {
#define ENUM(_, t, __, ___, ____, s)                                           \
    case TARGET_##t:                                                           \
        return s;
    switch (target) { TARGETS(ENUM) }
    unreachable();
#undef ENUM
}

anvil_ctx_t* target_to_ctx(Targets target) {
    switch (target) {
    case TARGET_X86_64_LINUX: {
        auto ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64);
        anvil_ctx_set_abi(ctx, ANVIL_ABI_SYSV);
        return ctx;
    }
    case TARGET_ANVIL_IR: {
        auto ctx = anvil_ctx_create_for_target(
            ANVIL_ARCH_X86_64); // needed for module creation, not actually used
                                // though
        return ctx;
    }
    }
    unreachable();
}

anvil_type_t* cc_type(Allocator* alloc, Codegen* cg, Type* type, Scope* scope) {
    switch (type->kind) {
    case TYPE_POINTER:
        return anvil_type_ptr(
            cg->ctx, cc_type(alloc, cg, type->data.pointer.child, scope));
    case TYPE_FUNCTION: {
        auto fn = type->data.function;
        anvil_type_t** params =
            CALLOC(alloc, fn.params.len, sizeof(anvil_type_t*));
        da_foreach_enum(i, param, &fn.params) {
            params[i] = cc_type(alloc, cg, param->type, scope);
        }
        anvil_type_t* fn_ty =
            anvil_type_func(cg->ctx, cc_type(alloc, cg, fn.return_type, scope),
                            params, fn.params.len, fn.va_args);
        FREE(alloc, params);
        return fn_ty;
    }
    case TYPE_USER_DEFINED: {
        UserDefined* ud =
            get_type(scope, type->data.user_defined.name, ASPOS(type));
        return ud->compiler_data;
    }
    case TYPE_VOID:
        return anvil_type_void(cg->ctx);
    case TYPE_I8:
        return anvil_type_i8(cg->ctx);
    case TYPE_I16:
        return anvil_type_i16(cg->ctx);
    case TYPE_I32:
        return anvil_type_i32(cg->ctx);
    case TYPE_I64:
        return anvil_type_i64(cg->ctx);
    case TYPE_U8:
        return anvil_type_u8(cg->ctx);
    case TYPE_U16:
        return anvil_type_u16(cg->ctx);
    case TYPE_U32:
        return anvil_type_u32(cg->ctx);
    case TYPE_U64:
        return anvil_type_u64(cg->ctx);
    case TYPE_CSTR:
        return anvil_type_ptr(cg->ctx, anvil_type_i8(cg->ctx));
    case TYPE_BOOL:
        return anvil_type_i1(cg->ctx);
    case TYPE_F32:
        return anvil_type_f32(cg->ctx);
    case TYPE_F64:
        return anvil_type_f64(cg->ctx);
    case TYPE_NULL:
    case TYPE_INFER:
        unreachable();
    }
    unreachable();
}

anvil_value_t* cc_constant(Allocator* alloc, Codegen* cg, AST* ast) {
    auto type = ast->type;
    switch (type->kind) {
    case TYPE_POINTER:
    case TYPE_FUNCTION:
    case TYPE_USER_DEFINED:
    case TYPE_VOID:
        unreachable();
    case TYPE_I8:
        return anvil_const_i8(cg->ctx, (i8)ast->data.int_literal.value);
    case TYPE_I16:
        return anvil_const_i16(cg->ctx, (i16)ast->data.int_literal.value);
    case TYPE_I32:
        return anvil_const_i32(cg->ctx, (i32)ast->data.int_literal.value);
    case TYPE_I64:
        return anvil_const_i64(cg->ctx, (i64)ast->data.int_literal.value);
    case TYPE_U8:
        return anvil_const_u8(cg->ctx, (u8)ast->data.int_literal.value);
    case TYPE_U16:
        return anvil_const_u16(cg->ctx, (u16)ast->data.int_literal.value);
    case TYPE_U32:
        return anvil_const_u32(cg->ctx, (u32)ast->data.int_literal.value);
    case TYPE_U64:
        return anvil_const_u64(cg->ctx, (u64)ast->data.int_literal.value);
    case TYPE_CSTR: {
        char* s = from_string(&ast->data.str_lit.value, alloc);
        auto str = anvil_const_string(cg->ctx, s);
        FREE(alloc, s);
        return str;
    }
    case TYPE_BOOL:
        return anvil_const_i1(cg->ctx, ast->data.bool_lit.value);
    case TYPE_F32:
        // TASK(20261125-021254-730-n6-998ae36a): add float literal types
        todo();
    case TYPE_F64:
        todo();
    case TYPE_NULL:
    case TYPE_INFER:
        unreachable();
    }
    unreachable();
}

anvil_value_t* cc_address_of(Allocator* alloc, Codegen* cg, AST* ast,
                             Scope* scope) {
    UNUSED(alloc);
    UNUSED(cg);
    switch (ast->kind) {
    case AST_IDENT: {
        auto sym = get_symbol(scope, ast->data.ident.name, ASPOS(ast));
        return sym->compiler_data;
    }
    default:
        panic("cannot take address of " ASTF " at " POS "\n", FMTAST(ast->kind),
              FMTPOS(ast));
    }
}

anvil_value_t* cc_expr(Allocator* alloc, Codegen* cg, AST* ast, Scope* scope) {
    switch (ast->kind) {
    case AST_INT_LITERAL:
    case AST_STR_LITERAL:
    case AST_BOOL_LIT:
        return cc_constant(alloc, cg, ast);
    case AST_IDENT: {
        auto sym = get_symbol(scope, ast->data.ident.name, ASPOS(ast));
        return anvil_build_load(cg->ctx, cc_type(alloc, cg, sym->type, scope),
                                sym->compiler_data, "");
    }
    case AST_FUNCTION_CALL: {
        auto fn_a = ast->data.function_call;
        auto sym = get_symbol(scope, fn_a.name, ASPOS(ast));
        auto fn = anvil_func_get_value(sym->compiler_data);
        anvil_value_t** args =
            fn_a.args.len > 0
                ? CALLOC(alloc, fn_a.args.len, sizeof(anvil_value_t*))
                : NULL;
        da_foreach_enum(i, arg, &fn_a.args) {
            args[i] = cc_expr(alloc, cg, *arg, scope);
        }
        anvil_value_t* result = NULL;
        anvil_build_call_checked(cg->ctx, fn, args, fn_a.args.len, "", &result);
        if (args)
            FREE(alloc, args);
        return result;
    }
    case AST_BINOP:
        todo();
    case AST_UNOP:
        todo();
    case AST_STRUCT_INIT:
        todo();

    default:
        panic("unknown expr " ASTF " at " POS "\n", FMTAST(ast->kind),
              FMTPOS(ast));
    }
}

void cc_stmt(Allocator* alloc, Codegen* cg, AST* ast, Scope* scope,
             bool toplevel, anvil_func_t* func);

void cc_block(Allocator* alloc, Codegen* cg, AST* ast, anvil_func_t* func) {
    auto block = ast->data.block;
    da_foreach(stmt, &block.statements) {
        if (!block.toplevel && func != NULL && block_terminated(cg, func))
            break;
        cc_stmt(alloc, cg, *stmt, block.scope, block.toplevel, func);
    }
}

void cc_stmt(Allocator* alloc, Codegen* cg, AST* ast, Scope* scope,
             bool toplevel, anvil_func_t* func) {
    switch (ast->kind) {
    case AST_FUNCTION: {
        auto fn = ast->data.function;
        auto sym = get_symbol(scope, fn.name, ASPOS(ast));
        auto fn_type = cc_type(alloc, cg, sym->type, scope);
        char* s = sym->mangled == NULL ? from_string(&fn.name, alloc)
                                       : from_string(sym->mangled, alloc);

        anvil_func_t* function =
            anvil_func_create(cg->mod, s, fn_type, ANVIL_LINK_EXTERNAL);
        sym->compiler_data = function;

        anvil_block_t* entry = anvil_func_get_entry(function);
        anvil_set_insert_point(cg->ctx, entry);

        cc_stmt(alloc, cg, fn.body, fn.scope, false, function);

        Type* ret_type = sym->type->data.function.return_type;
        if (!block_terminated(cg, function)) {
            if (ret_type->kind == TYPE_VOID) {
                anvil_build_ret_void(cg->ctx);
            } else {
                anvil_value_t* fallback =
                    default_zero_value(cg, ret_type, fn.scope, alloc);
                if (fallback != NULL)
                    anvil_build_ret(cg->ctx, fallback);
            }
        }

        FREE(alloc, s);
        break;
    }
    case AST_FUNCTION_DECL: {
        auto fn = ast->data.function_decl;
        auto sym = get_symbol(scope, fn.name, ASPOS(ast));
        auto fn_type = cc_type(alloc, cg, sym->type, scope);
        char* s = sym->mangled == NULL ? from_string(&fn.name, alloc)
                                       : from_string(sym->mangled, alloc);

        sym->compiler_data = anvil_func_declare(cg->mod, s, fn_type);
        FREE(alloc, s);
        break;
    }
    case AST_RETURN: {
        if (block_terminated(cg, func))
            break;
        if (ast->data.return_stmt.value != NULL) {
            anvil_value_t* ret_val =
                cc_expr(alloc, cg, ast->data.return_stmt.value, scope);
            anvil_build_ret(cg->ctx, ret_val);
        } else {
            anvil_build_ret_void(cg->ctx);
        }
        break;
    }
    case AST_EXPR_STMT:
        cc_expr(alloc, cg, ast->data.expr_stmt.value, scope);
        break;
    case AST_BLOCK:
        cc_block(alloc, cg, ast, func);
        break;
    case AST_VARIABLE_DECLARATION: {
        auto decl = ast->data.var_decl;
        Symbol* sym = get_symbol(scope, decl.name, ASPOS(ast));
        char* s = sym->mangled == NULL ? from_string(&decl.name, alloc)
                                       : from_string(sym->mangled, alloc);

        auto ty = cc_type(alloc, cg, sym->type, scope);
        anvil_value_t* var;
        if (toplevel) {
            var = anvil_module_add_global(cg->mod, s, ty, ANVIL_LINK_INTERNAL);
            sym->compiler_data = var;
        } else {
            var = anvil_build_alloca(cg->ctx, ty, s);
            sym->compiler_data = var;
        }
        if (decl.val != NULL) {
            anvil_value_t* init_val = cc_expr(alloc, cg, decl.val, scope);
            anvil_build_store(cg->ctx, init_val, var);
        }
        FREE(alloc, s);
        break;
    }
    case AST_IF: {
        auto then_bb = anvil_block_create(func, "if.then");
        auto merge_bb = anvil_block_create(func, "if.merge");

        anvil_block_t* else_bb = NULL;
        if (ast->data.if_stmt.el != NULL)
            else_bb = anvil_block_create(func, "if.else");

        auto cond = cc_expr(alloc, cg, ast->data.if_stmt.cond, scope);
        anvil_build_br_cond(cg->ctx, cond, then_bb,
                            else_bb ? else_bb : merge_bb);

        anvil_set_insert_point(cg->ctx, then_bb);
        cc_stmt(alloc, cg, ast->data.if_stmt.then, scope, false, func);
        bool then_terminated = block_terminated(cg, func);
        if (!then_terminated)
            anvil_build_br(cg->ctx, merge_bb);

        bool else_terminated = false;
        if (else_bb != NULL) {
            anvil_set_insert_point(cg->ctx, else_bb);
            cc_stmt(alloc, cg, ast->data.if_stmt.el, scope, false, func);
            else_terminated = block_terminated(cg, func);
            if (!else_terminated)
                anvil_build_br(cg->ctx, merge_bb);
        }

        bool merge_reachable = else_bb != NULL
                                   ? (!then_terminated || !else_terminated)
                                   : !then_terminated;
        if (merge_reachable) {
            anvil_set_insert_point(cg->ctx, merge_bb);
        }
        break;
    }
    case AST_WHILE: {
        auto cond_bb = anvil_block_create(func, "while.cond");
        auto body_bb = anvil_block_create(func, "while.body");
        auto exit_bb = anvil_block_create(func, "while.exit");

        if (!block_terminated(cg, func)) {
            anvil_build_br(cg->ctx, cond_bb);
        }

        anvil_set_insert_point(cg->ctx, cond_bb);
        auto cond = cc_expr(alloc, cg, ast->data.while_loop.cond, scope);
        anvil_build_br_cond(cg->ctx, cond, body_bb, exit_bb);

        anvil_set_insert_point(cg->ctx, body_bb);
        cc_stmt(alloc, cg, ast->data.while_loop.body, scope, false, func);
        if (!block_terminated(cg, func)) {
            anvil_build_br(cg->ctx, cond_bb);
        }

        anvil_set_insert_point(cg->ctx, exit_bb);
        break;
    }

    case AST_STRUCT:
        todo();
    default:
        panic("unknown stmt " ASTF " at " POS "\n", FMTAST(ast->kind),
              FMTPOS(ast));
    }
}

Codegen* create_codegen(Allocator* alloc, AST* ast, const char* modname,
                        Targets target) {
    Codegen* cg = ALLOC(alloc, sizeof(Codegen));
    auto ctx = target_to_ctx(target);
    *cg = (Codegen){
        .alloc = alloc,
        .ctx = ctx,
        .mod = anvil_module_create(ctx, modname),
        .target = target,
    };
    cc_block(alloc, cg, ast, NULL);
    return cg;
}

void free_codegen(Codegen* cg) {
    if (cg == NULL)
        return;
    anvil_module_destroy(cg->mod);
    anvil_ctx_destroy(cg->ctx);
    FREE(cg->alloc, cg);
}

bool compile_to_file(Codegen* cg, const char* output) {
    char* out = NULL;
    size_t len = 0;
    if (cg->target == TARGET_ANVIL_IR) {
        FILE* f = fopen(output, "w");
        if (!f)
            return false;
        anvil_dump_module(f, cg->mod);
        fclose(f);
        return true;
    } else {
        anvil_error_t err = anvil_module_codegen(cg->mod, &out, &len);
        if (err != ANVIL_OK || !out)
            return false;
        if (!llvm_mc_assemble(out, target_to_name(cg->target), output)) {
            fprintf(stderr, "Failed to assemble generated code\n");
            free(out);
            return false;
        }
        free(out);
        return true;
    }
}
