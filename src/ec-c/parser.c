#include "parser.h"
#include "shl/shl-log.h"
#include "grammar.h"
#include "codegen.h"

#define MASK(id) (1lu << (id))

#define parser_expect_token(parser, mask, expected)   \
  do {                                                \
    parser_expect_token_impl(parser, mask, expected); \
    if ((parser)->has_error)                          \
      return;                                         \
  } while (0)

#define parse_moduled_ident(parser, beginning)   \
  do {                                           \
    parse_moduled_ident_impl(parser, beginning); \
    if ((parser)->has_error)                     \
      return;                                    \
  } while (0)

#define parser_parse_primary_expr(parser, dest_name, dest_index, is_const)   \
  do {                                                                       \
    parser_parse_primary_expr_impl(parser, dest_name, dest_index, is_const); \
    if ((parser)->has_error)                                                 \
      return;                                                                \
  } while (0)

#define parser_parse_post_expr(parser, dest_name, dest_index, ref_token)   \
  do {                                                                     \
    parser_parse_post_expr_impl(parser, dest_name, dest_index, ref_token); \
    if ((parser)->has_error)                                               \
      return;                                                              \
  } while (0)

#define parser_parse_unary_expr(parser, dest_name, dest_index)   \
  do {                                                           \
    parser_parse_unary_expr_impl(parser, dest_name, dest_index); \
    if ((parser)->has_error)                                     \
      return;                                                    \
  } while (0)

#define parser_parse_mul(parser, dest_name, dest_index)   \
  do {                                                    \
    parser_parse_mul_impl(parser, dest_name, dest_index); \
    if ((parser)->has_error)                              \
      return;                                             \
  } while (0)

#define parser_parse_add(parser, dest_name, dest_index)   \
  do {                                                    \
    parser_parse_add_impl(parser, dest_name, dest_index); \
    if ((parser)->has_error)                              \
      return;                                             \
  } while (0)

#define parser_parse_shift(parser, dest_name, dest_index)   \
  do {                                                      \
    parser_parse_shift_impl(parser, dest_name, dest_index); \
    if ((parser)->has_error)                                \
      return;                                               \
  } while (0)

#define parser_parse_bit(parser, dest_name, dest_index)   \
  do {                                                    \
    parser_parse_bit_impl(parser, dest_name, dest_index); \
    if ((parser)->has_error)                              \
      return;                                             \
  } while (0)

#define parser_parse_cmp(parser, dest_name, dest_index)   \
  do {                                                    \
    parser_parse_cmp_impl(parser, dest_name, dest_index); \
    if ((parser)->has_error)                              \
      return;                                             \
  } while (0)

#define parser_parse_log(parser, dest_name, dest_index)   \
  do {                                                    \
    parser_parse_log_impl(parser, dest_name, dest_index); \
    if ((parser)->has_error)                              \
      return;                                             \
  } while (0)

#define parser_parse_expr(parser, dest_name, dest_index) \
  parser_parse_log(parser, dest_name, dest_index)

#define parser_parse_stmt(parser)   \
  do {                              \
    parser_parse_stmt_impl(parser); \
    if ((parser)->has_error)        \
      return;                       \
  } while (0)

#define parser_parse_type(parser)   \
  do {                              \
    parser_parse_type_impl(parser); \
    if ((parser)->has_error)        \
      return;                       \
  } while (0)

#define parser_parse_proc(parser)   \
  do {                              \
    parser_parse_proc_impl(parser); \
    if ((parser)->has_error)        \
      return;                       \
  } while (0)

#define parser_parse_struct_or_union(parser, is_union)   \
  do {                                                   \
    parser_parse_struct_or_union_impl(parser, is_union); \
    if ((parser)->has_error)                             \
      return;                                            \
  } while (0)

#define parser_parse_enum(parser)   \
  do {                              \
    parser_parse_enum_impl(parser); \
    if ((parser)->has_error)        \
      return;                       \
  } while (0)

#define parser_parse_union(parser)   \
  do {                               \
    parser_parse_union_impl(parser); \
    if ((parser)->has_error)         \
      return;                        \
  } while (0)

typedef struct {
  u32     scope_begin;
  Indices breaks;
  Indices continues;
} LoopCtx;

typedef struct {
  EIr         *ir;
  Varss       *varss;
  EValue       last_const_value;
  EType        last_type;
  Lexer        lexer;
  TokenStatus  status;
  Token        token;
  Str          moduled_ident;
  Str          file_path;
  u32          scope_begin;
  LoopCtx     *loop_ctx;
  bool         has_error;
} Parser;

TokenStatus parser_peek_token(Parser *parser, Token *token) {
  if (token)
    *token = parser->token;
  return parser->status;
}

TokenStatus parser_next_token(Parser *parser, Token *token) {
  TokenStatus status = parser->status;
  if (token)
    *token = parser->token;
  while ((parser->status = lexer_lex(&parser->lexer,
                                     &parser->token,
                                     parser->file_path)) == TokenStatusEmpty);
  return status;
}

void parser_expect_token_impl(Parser *parser, u64 mask, char *expected) {
  Token token;
  TokenStatus status = parser_next_token(parser, &token);

  if (status == TokenStatusEOF) {
    PERROR(STR_FMT": ", "Unexpected EOF, expected %s\n",
           STR_ARG(parser->file_path), expected);
    parser->has_error = true;
    return;
  }

  if (!(MASK(token.id) & mask)) {
    PERROR(STR_FMT":%u:%u: ", "Unexpected `"STR_FMT"`, expected %s\n",
           STR_ARG(parser->file_path), token.row + 1,
           token.col + 1, STR_ARG(token.lexeme), expected);
    parser->has_error = true;
  }
}

static void parse_moduled_ident_impl(Parser *parser, Token beginning) {
  sb_push_str(&parser->lexer.temp_sb, beginning.lexeme);

  Token token;
  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         token.id == TT_COLONCOLON) {
    parser_expect_token(parser, MASK(TT_COLONCOLON), "`::`");
    sb_push_str(&parser->lexer.temp_sb, STR_LIT("::"));

    parser_peek_token(parser, &token);
    parser_expect_token(parser, MASK(TT_IDENT), "identifier");
    sb_push_str(&parser->lexer.temp_sb, token.lexeme);
  }

  parser->moduled_ident.len = parser->lexer.temp_sb.len;
  parser->moduled_ident.ptr =
    arena_alloc(parser->lexer.arena, parser->moduled_ident.len);
  memcpy(parser->moduled_ident.ptr,
         parser->lexer.temp_sb.buffer,
         parser->moduled_ident.len);

  parser->lexer.temp_sb.len = 0;
}

static EType get_type_from_token(Token *name_token) {
  ETypeLoc loc = { name_token->file_path, name_token->row, name_token->col };
  if (str_eq(name_token->lexeme, STR_LIT("unit")))
    return (EType) { ETypeKindUnit, {}, loc, NULL, 0, false };
  else if (str_eq(name_token->lexeme, STR_LIT("s8")))
    return (EType) { ETypeKindS8, {}, loc, NULL, 0, false };
  else if (str_eq(name_token->lexeme, STR_LIT("s16")))
    return (EType) { ETypeKindS16, {}, loc, NULL, 0, false };
  else if (str_eq(name_token->lexeme, STR_LIT("s32")))
    return (EType) { ETypeKindS32, {}, loc, NULL, 0, false };
  else if (str_eq(name_token->lexeme, STR_LIT("s64")))
    return (EType) { ETypeKindS64, {}, loc, NULL, 0, false };
  else if (str_eq(name_token->lexeme, STR_LIT("u8")))
    return (EType) { ETypeKindU8, {}, loc, NULL, 0, false };
  else if (str_eq(name_token->lexeme, STR_LIT("u16")))
    return (EType) { ETypeKindU16, {}, loc, NULL, 0, false };
  else if (str_eq(name_token->lexeme, STR_LIT("u32")))
    return (EType) { ETypeKindU32, {}, loc, NULL, 0, false };
  else if (str_eq(name_token->lexeme, STR_LIT("u64")))
    return (EType) { ETypeKindU64, {}, loc, NULL, 0, false };
  else if (str_eq(name_token->lexeme, STR_LIT("bool")))
    return (EType) { ETypeKindBool, {}, loc, NULL, 0, false };
  else if (str_eq(name_token->lexeme, STR_LIT("str")))
    return (EType) { ETypeKindStr, {}, loc, NULL, 0, false };
  else
    return (EType) {
      ETypeKindStruct,
      { .name = name_token->lexeme },
      loc,
      NULL,
      0,
      false,
    };
}

static void parser_parse_type_impl(Parser *parser) {
  Token token;
  parser_peek_token(parser, &token);
  parser_expect_token(parser,
                      MASK(TT_IDENT) | MASK(TT_AND) |
                      MASK(TT_OBRACE),
                      "identifier, `&` or `[`");

  if (token.id == TT_IDENT) {
    parse_moduled_ident(parser, token);
    token.lexeme = parser->moduled_ident;
    EType type = get_type_from_token(&token);

    if (type.kind == ETypeKindStruct &&
        parser_peek_token(parser, &token) != TokenStatusEOF &&
        token.id == TT_GBEGIN) {
      parser_next_token(parser, NULL);
      while (parser_peek_token(parser, &token) != TokenStatusEOF &&
             token.id != TT_GEND) {
        parser_parse_type(parser);

        DA_APPEND(type.generics, parser->last_type);

        if (parser_peek_token(parser, &token) != TokenStatusEOF &&
            token.id != TT_GEND)
          parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_GEND), "`,` or `:>`");
      }
      parser_expect_token(parser, MASK(TT_GEND), "`:>`");
    }

    parser->last_type = type;
  } else if (token.id == TT_AND) {
    parser_parse_type(parser);

    EType *ptr_target = malloc(sizeof(EType));
    *ptr_target = parser->last_type;
    ETypeLoc loc = { token.file_path, token.row, token.col };
    parser->last_type = (EType) {
      ETypeKindPtr,
      {
        .ptr_target = ptr_target,
      },
      loc,
      NULL,
      0,
      false,
    };
  } else {
    ETypeLoc loc = { token.file_path, token.row, token.col };

    parser_parse_type(parser);
    parser_expect_token(parser, MASK(TT_SEMI), "`;`");
    parser_expect_token(parser, MASK(TT_SEMI), "`;`");
    parser_peek_token(parser, &token);
    parser_expect_token(parser, MASK(TT_INT), "integer");
    parser_expect_token(parser, MASK(TT_CBRACE), "`]`");

    EType *array_element = malloc(sizeof(EType));
    *array_element = parser->last_type;
    parser->last_type = (EType) {
      ETypeKindArray,
      {
        .array_element = array_element,
        .array_len = str_to_u32(token.lexeme),
      },
      loc,
      NULL,
      0,
      false,
    };
  }
}

static u32 alloc_var(Parser *parser, Str name, Token token) {
  Vars *vars = parser->varss->items + parser->varss->len - 1;

  Var var = { name, {}, false, {}, 0, false, false, false };
  DA_APPEND(*vars, var);

  emit_instr(
    &parser->ir->procs,
    token,
    EInstrKindAlloc,
    .alloc = { name, vars->len - 1 },
  );

  return vars->len - 1;
}

static u32 get_var_index(Varss *varss, Str name) {
  Vars *vars = varss->items + varss->len - 1;

  for (u32 i = vars->len; i > 0; --i)
    if (vars->items[i - 1].scope_end_instr == 0 &&
        str_eq(vars->items[i - 1].name, name))
      return i - 1;

  return (u32) -1;
}

static Var *get_var_by_index(Varss *varss, u32 index) {
  return varss->items[varss->len - 1].items + index;
}

static void end_vars_scope(Parser *parser, u32 prev_begin, u32 end) {
  Vars *vars = parser->varss->items + parser->varss->len - 1;
  EProc *proc = parser->ir->procs.items + parser->ir->procs.len - 1;

  u32 len = vars->len;
  for (u32 i = len; i > end; --i) {
    if (vars->items[i - 1].name.len > 0 &&
        vars->items[i - 1].scope_end_instr == 0) {
      Indices arg_indices = {0};

      vars->items[i - 1].referred_to = true;

      u32 ptr_index = alloc_var(parser, (Str) {0}, (Token) {0});
      emit_instr(
        &parser->ir->procs,
        (Token) {},
        EInstrKindRef,
        .ref = {
          {},
          ptr_index,
          vars->items[i - 1].name,
          i - 1,
          true,
        },
      );

      DA_APPEND(arg_indices, ptr_index);

      emit_instr(
        &parser->ir->procs,
        (Token) {},
        EInstrKindCall,
        .call = { STR_LIT("drop"), NULL, 0, {}, arg_indices },
      );
    }

    if (prev_begin != (u32) -1)
      vars->items[i - 1].scope_end_instr = proc->instrs.len;
  }

  if (prev_begin != (u32) -1)
    parser->scope_begin = prev_begin;
}

static void make_last_copy_returned(Parser *parser) {
  EInstrs *instrs = &parser->ir->procs.items[parser->ir->procs.len - 1].instrs;
  Vars *vars = parser->varss->items + parser->varss->len - 1;

  if (instrs->len > 0 &&
      instrs->items[instrs->len - 1].kind == EInstrKindCopy &&
      instrs->items[instrs->len - 1].as.copy.src_index != (u32) -1)
    vars->items[instrs->items[instrs->len - 1].as.copy.src_index].returned = true;
}

static void backpatch_dest(EProc *proc, u32 starting_index, Str new_dest_name,
                           u32 new_dest_index, u32 prev_dest_index) {
  for (u32 i = starting_index + 1; i > 0; --i) {
    EInstr *instr = proc->instrs.items + i - 1;

    switch (instr->kind) {
    case EInstrKindAlloc: {
      if (instr->as.alloc.index == prev_dest_index) {
        instr->as.alloc.name = new_dest_name;
        instr->as.alloc.index = new_dest_index;
      }
    } break;

    case EInstrKindStore: {
      if (instr->as.store.index == prev_dest_index) {
        instr->as.store.name = new_dest_name;
        instr->as.store.index = new_dest_index;
      }
    } break;

    case EInstrKindCopy: {
      if (instr->as.copy.dest_index == prev_dest_index) {
        instr->as.copy.dest_name = new_dest_name;
        instr->as.copy.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindBinOp: {
      if (instr->as.bin_op.dest_index == prev_dest_index) {
        instr->as.bin_op.dest_name = new_dest_name;
        instr->as.bin_op.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindCall: break;

    case EInstrKindCallAssign: {
      if (instr->as.call_assign.dest_index == prev_dest_index) {
        instr->as.call_assign.dest_name = new_dest_name;
        instr->as.call_assign.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindRet:       break;
    case EInstrKindRetVal:    break;
    case EInstrKindJump:      break;
    case EInstrKindJumpIf:    break;
    case EInstrKindJumpIfNot: break;

    case EInstrKindRef: {
      if (instr->as.ref.dest_index == prev_dest_index) {
        instr->as.ref.dest_name = new_dest_name;
        instr->as.ref.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindCopyToRef: {
      if (instr->as.copy_to_ref.dest_index == prev_dest_index) {
        instr->as.copy_to_ref.dest_name = new_dest_name;
        instr->as.copy_to_ref.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindCopyFromRef: {
      if (instr->as.copy_from_ref.dest_index == prev_dest_index) {
        instr->as.copy_from_ref.dest_name = new_dest_name;
        instr->as.copy_from_ref.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindStoreNull: {
      if (instr->as.store_null.index == prev_dest_index) {
        instr->as.store_null.name = new_dest_name;
        instr->as.store_null.index = new_dest_index;
      }
    } break;

    case EInstrKindInlineAsm: break;

    case EInstrKindStoreStr: {
      if (instr->as.store_str.index == prev_dest_index) {
        instr->as.store_str.name = new_dest_name;
        instr->as.store_str.index = new_dest_index;
      }
    } break;

    case EInstrKindCast: {
      if (instr->as.cast.dest_index == prev_dest_index) {
        instr->as.cast.dest_name = new_dest_name;
        instr->as.cast.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindLenOf: {
      if (instr->as.len_of.dest_index == prev_dest_index) {
        instr->as.len_of.dest_name = new_dest_name;
        instr->as.len_of.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindCopyToField: {
      if (instr->as.copy_to_field.dest_index == prev_dest_index) {
        instr->as.copy_to_field.dest_name = new_dest_name;
        instr->as.copy_to_field.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindCopyFromField: {
      if (instr->as.copy_from_field.dest_index == prev_dest_index) {
        instr->as.copy_from_field.dest_name = new_dest_name;
        instr->as.copy_from_field.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindTuple: {
      if (instr->as.tuple.dest_index == prev_dest_index) {
        instr->as.tuple.dest_name = new_dest_name;
        instr->as.tuple.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindCopyToOffset: {
      if (instr->as.copy_to_offset.dest_index == prev_dest_index) {
        instr->as.copy_to_offset.dest_name = new_dest_name;
        instr->as.copy_to_offset.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindCopyFromOffset: {
      if (instr->as.copy_from_offset.dest_index == prev_dest_index) {
        instr->as.copy_from_offset.dest_name = new_dest_name;
        instr->as.copy_from_offset.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindSizeOf: {
      if (instr->as.size_of.dest_index == prev_dest_index) {
        instr->as.size_of.dest_name = new_dest_name;
        instr->as.size_of.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindStaticRef: {
      if (instr->as.static_ref.dest_index == prev_dest_index)
        instr->as.static_ref.dest_index = new_dest_index;
    } break;

    case EInstrKindCopyToStatic: break;

    case EInstrKindCopyFromStatic: {
      if (instr->as.copy_from_static.dest_index == prev_dest_index) {
        instr->as.copy_from_static.dest_name = new_dest_name;
        instr->as.copy_from_static.dest_index = new_dest_index;
      }
    } break;

    case EInstrKindNot: {
      if (instr->as.not.dest_index == prev_dest_index) {
        instr->as.not.dest_name = new_dest_name;
        instr->as.not.dest_index = new_dest_index;
      }
    } break;
    }
  }
}

static void backpatch_dest_ref(EProc *proc, Vars *vars, u32 starting_index,
                               Str new_dest_name, u32 new_dest_index,
                               u32 prev_dest_index, u32 alloc_index,
                               Token *token) {
  u32 first_index = (u32) -1;

  for (u32 i = starting_index + 2; i > 0; --i) {
    EInstr *instr = proc->instrs.items + i - 1;

    switch (instr->kind) {
    case EInstrKindAlloc: break;

    case EInstrKindStore: {
      if (instr->as.store.index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindCopy: {
      if (instr->as.copy.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindBinOp: {
      if (instr->as.bin_op.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindCall: break;

    case EInstrKindCallAssign: {
      if (instr->as.call_assign.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindRet:       break;
    case EInstrKindRetVal:    break;
    case EInstrKindJump:      break;
    case EInstrKindJumpIf:    break;
    case EInstrKindJumpIfNot: break;

    case EInstrKindRef: {
      if (instr->as.ref.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindCopyToRef: break;

    case EInstrKindCopyFromRef: {
      if (instr->as.copy_from_ref.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindStoreNull: {
      if (instr->as.store_null.index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindInlineAsm: break;

    case EInstrKindStoreStr: {
      if (instr->as.store_str.index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindCast: {
      if (instr->as.cast.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindLenOf: {
      if (instr->as.len_of.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindCopyToField: break;

    case EInstrKindCopyFromField: {
      if (instr->as.copy_from_field.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindTuple: {
      if (instr->as.tuple.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindCopyToOffset: break;

    case EInstrKindCopyFromOffset: {
      if (instr->as.copy_from_offset.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindSizeOf: {
      if (instr->as.size_of.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindStaticRef: {
      if (instr->as.static_ref.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindCopyToStatic: break;

    case EInstrKindCopyFromStatic: {
      if (instr->as.copy_from_static.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;

    case EInstrKindNot: {
      if (instr->as.not.dest_index == prev_dest_index)
        first_index = i - 1;
    } break;
    }
  }

  if (first_index == (u32) -1)
    return;

  EInstr *instr = proc->instrs.items + first_index;
  if (instr->kind == EInstrKindCopy) {
    instr->kind = EInstrKindRef;
    EInstrRef ref = {
      new_dest_name,
      new_dest_index,
      instr->as.copy.src_name,
      instr->as.copy.src_index,
      false,
    };
    instr->as.ref = ref;

    remove_instr(&proc->instrs, alloc_index);
  } else if (instr->kind == EInstrKindCopyFromRef) {
    instr->as.copy_from_ref.take_ref = true;
    instr->as.copy_from_ref.is_ref_explicit = true;
  } else if (instr->kind == EInstrKindCopyFromField) {
    instr->as.copy_from_field.take_ref = true;
    instr->as.copy_from_field.is_ref_explicit = true;
  } else if (instr->kind == EInstrKindCopyFromOffset) {
    instr->as.copy_from_offset.take_ref = true;
    instr->as.copy_from_offset.is_ref_explicit = true;
  } else {
    vars->items[prev_dest_index].referred_to = true;

    EInstr new_instr = {
      EInstrKindRef,
      {
        .ref = {
          new_dest_name,
          new_dest_index,
          {},
          prev_dest_index,
        },
      },
      {
        token->file_path,
        token->row,
        token->col,
      },
    };
    DA_APPEND(proc->instrs, new_instr);
  }
}

static void parser_parse_log_impl(Parser *parser, Str dest_name, u32 dest_index);

static void parser_parse_primary_expr_impl(Parser *parser, Str dest_name,
                                           u32 dest_index, bool is_const) {
  Token token;
  parser_peek_token(parser, &token);
  if (is_const)
    parser_expect_token(parser,
                        MASK(TT_INT) | MASK(TT_BOOL) |
                        MASK(TT_OPAREN) | MASK(TT_OBRACE) |
                        MASK(TT_IDENT),
                        "int, bool, `(`, `[` or identifier");
  else
    parser_expect_token(parser,
                        MASK(TT_INT) | MASK(TT_BOOL) |
                        MASK(TT_STR) | MASK(TT_OPAREN) |
                        MASK(TT_OBRACE) | MASK(TT_IDENT) |
                        MASK(TT_NULL),
                        "int, bool, string, `(`, `[`, identifier or `null`");


  if (is_const) {
    switch (token.id) {
    case TT_INT: {
      ETypeLoc loc = { token.file_path, token.row, token.col };
      parser->last_const_value.type.kind = ETypeKindS64;
      parser->last_const_value.type.loc = loc;
      parser->last_const_value.as = (EValueAs) {
        ._signed = str_to_i64(token.lexeme),
      };
    } break;

    case TT_BOOL: {
      ETypeLoc loc = { token.file_path, token.row, token.col };
      parser->last_const_value.type.kind = ETypeKindBool;
      parser->last_const_value.type.loc = loc;
      parser->last_const_value.as = (EValueAs) {
        ._bool = str_eq(token.lexeme, STR_LIT("true")),
      };
    } break;

    case TT_OPAREN: {
      EValues fields = {0};

      parser_parse_primary_expr(parser, (Str) {0}, (u32) -1, true);

      Token temp_token;
      if (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
          temp_token.id != TT_CPAREN) {

        DA_APPEND(fields, parser->last_const_value);

        while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
               temp_token.id != TT_CPAREN) {
          parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CPAREN), "`,` or `)`");

          parser_parse_primary_expr(parser, (Str) {0}, (u32) -1, true);
          DA_APPEND(fields, parser->last_const_value);

          if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
              temp_token.id != TT_CPAREN)
            parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CPAREN), "`,` or `)`");

        }
      }

      parser_expect_token(parser, MASK(TT_CPAREN), "`,` or `)`");

      if (fields.len > 0) {
        ETypes field_types = {0};

        for (u32 i = 0; i < fields.len; ++i)
          DA_APPEND(field_types, type_clone(&fields.items[i].type));

        parser->last_const_value = (EValue) {
          {
            ETypeKindTuple,
            {
              .tuple_types = field_types,
            },
            {
              token.file_path,
              token.row,
              token.col,
            },
            NULL,
            0,
            false,
          },
          {
            .tuple_fields = fields,
          },
        };
      }
    } break;

    case TT_OBRACE: {
      parser_parse_type(parser);

      EType element_type = parser->last_type;
      EValues elements = {0};

      parser_expect_token(parser, MASK(TT_SEMI), "`;`");

      Token temp_token;
      if (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
          temp_token.id == TT_SEMI) {
        PERROR(STR_FMT":%u:%u: ", "Uninitialized constant arrays are not supported\n",
               STR_ARG(parser->file_path), temp_token.row + 1,
               temp_token.col + 1);
        parser->has_error = true;
        return;
      } else {
        while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
               temp_token.id != TT_CBRACE) {
          parser_parse_primary_expr(parser, (Str) {0}, (u32) -1, true);
          DA_APPEND(elements, parser->last_const_value);

          if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
              temp_token.id != TT_CBRACE)
            parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CBRACE), "`,` or `]`");
        }
      }

      parser_expect_token(parser, MASK(TT_CBRACE), "`,` or `]`");

      parser->last_const_value = (EValue) {
        {
          ETypeKindArray,
          {
            .array_element = malloc(sizeof(EType)),
            .array_len = elements.len,
          },
          {
            token.file_path,
            token.row,
            token.col,
          },
          NULL,
          0,
          false,
        },
        {
          .array_elements = elements,
        },
      };
      *parser->last_const_value.type.array_element = element_type;
    } break;

    case TT_IDENT: {
      Token name_token = token;

      parser_peek_token(parser, &token);
      parser_expect_token(parser,
                          MASK(TT_COLONCOLON) | MASK(TT_COLON),
                          "`::` or `:`");

      if (token.id == TT_COLONCOLON) {
        parse_moduled_ident(parser, name_token);
        name_token.lexeme = parser->moduled_ident;

        parser_expect_token(parser, MASK(TT_COLON), "`:`");

        EValueFields fields = {0};

        Token temp_token;
        while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
               temp_token.id != TT_END) {
          parser_peek_token(parser, &temp_token);
          parser_expect_token(parser, MASK(TT_IDENT), "identifier");
          parser_expect_token(parser, MASK(TT_SET), "`=`");
          parser_parse_primary_expr(parser, (Str) {0}, (u32) -1, true);

          EValueField field = {
            temp_token.lexeme,
            arena_alloc(parser->lexer.arena, sizeof(EValue)),
          };
          *field.value = parser->last_const_value;
          DA_APPEND(fields, field);

          if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
              temp_token.id != TT_END)
            parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_END), "`,` or `end`");
        }

        parser_expect_token(parser, MASK(TT_END), "`,` or `end`");

        parser->last_const_value = (EValue) {
          {
            ETypeKindStruct,
            {
              .name = name_token.lexeme,
              .generics = {},
            },
            {
              token.file_path,
              token.row,
              token.col,
            },
            NULL,
            0,
            false,
          },
          {
            .struct_fields = fields,
          },
        };
      } else if (token.id == TT_COLON) {
        EValueFields fields = {0};

        Token temp_token;
        while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
               temp_token.id != TT_END) {
          parser_peek_token(parser, &temp_token);
          parser_expect_token(parser, MASK(TT_IDENT), "identifier");
          parser_expect_token(parser, MASK(TT_SET), "`=`");
          parser_parse_primary_expr(parser, (Str) {0}, (u32) -1, true);

          EValueField field = {
            temp_token.lexeme,
            arena_alloc(parser->lexer.arena, sizeof(EValue)),
          };
          *field.value = parser->last_const_value;
          DA_APPEND(fields, field);

          if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
              temp_token.id != TT_END)
            parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_END), "`,` or `end`");
        }

        parser_expect_token(parser, MASK(TT_END), "`,` or `end`");

        parser->last_const_value = (EValue) {
          {
            ETypeKindStruct,
            {
              .name = name_token.lexeme,
              .generics = {},
            },
            {
              token.file_path,
              token.row,
              token.col,
            },
            NULL,
            0,
            false,
          },
          {
            .struct_fields = fields,
          },
        };
      }
    } break;
    }
  } else {
    switch (token.id) {
    case TT_INT: {
      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindStore,
        .store = {
          dest_name,
          dest_index,
          {
            { ETypeKindS64 },
            { ._signed = str_to_i64(token.lexeme) },
          },
        },
      );
    } break;

    case TT_BOOL: {
      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindStore,
        .store = {
          dest_name,
          dest_index,
          {
            { ETypeKindBool },
            { ._bool = str_eq(token.lexeme, STR_LIT("true")) },
          },
        },
      );
    } break;

    case TT_STR: {
      u32 index = parser->ir->data.len;

      u8 *data = malloc(4 + token.lexeme.len - 2 + 1);
      *(u32 *) data = token.lexeme.len - 2;
      memcpy(data + 4, token.lexeme.ptr + 1, token.lexeme.len - 2);
      data[4 + token.lexeme.len - 2] = 0;

      emit_data(&parser->ir->data, data, 4 + token.lexeme.len - 2 + 1);

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindStoreStr,
        .store_str = {
          dest_name,
          dest_index,
          index,
        },
      );
    } break;

    case TT_OPAREN: {
      Indices field_indices = {0};

      EProc *proc = parser->ir->procs.items + parser->ir->procs.len - 1;

      u32 alloc_index = proc->instrs.len;
      u32 temp0_index = alloc_var(parser, (Str) {0}, token);
      parser_parse_expr(parser, (Str) {0}, temp0_index);

      Token temp_token;
      if (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
          temp_token.id != TT_CPAREN) {

        DA_APPEND(field_indices, temp0_index);

        while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
               temp_token.id != TT_CPAREN) {
          parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CPAREN), "`,` or `)`");

          u32 temp1_index = alloc_var(parser, (Str) {0}, token);
          parser_parse_expr(parser, (Str) {0}, temp1_index);

          DA_APPEND(field_indices, temp1_index);

          if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
              temp_token.id != TT_CPAREN)
            parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CPAREN), "`,` or `)`");

        }
      }

      parser_expect_token(parser, MASK(TT_CPAREN), "`,` or `)`");

      if (field_indices.len == 0) {
        remove_instr(&proc->instrs, alloc_index);
        backpatch_dest(proc, proc->instrs.len - 1, dest_name, dest_index, temp0_index);
      } else {
        emit_instr(
          &parser->ir->procs,
          token,
          EInstrKindTuple,
          .tuple = {
            dest_name,
            dest_index,
            field_indices,
          },
        );

        for (u32 i = 0; i < field_indices.len; ++i) {
          emit_instr(
            &parser->ir->procs,
            temp_token,
            EInstrKindCopyToOffset,
            .copy_to_offset = {
              dest_name,
              dest_index,
              i,
              {},
              field_indices.items[i],
            },
          );
        }
      }
    } break;

    case TT_OBRACE: {
      parser_parse_type(parser);

      EType element_type = parser->last_type;

      parser_expect_token(parser, MASK(TT_SEMI), "`;`");

      u32 i = 0;

      Token temp_token;
      if (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
          temp_token.id == TT_SEMI) {
        parser_next_token(parser, NULL);
        parser_peek_token(parser, &temp_token);
        parser_expect_token(parser, MASK(TT_INT), "integer");

        i = str_to_u32(temp_token.lexeme);
      } else {
        u32 index_index = alloc_var(parser, (Str) {0}, token);
        u32 element_index = alloc_var(parser, (Str) {0}, token);

        while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
               temp_token.id != TT_CBRACE) {
          parser_peek_token(parser, &temp_token);
          parser_parse_expr(parser, (Str) {0}, element_index);

          emit_instr(
            &parser->ir->procs,
            temp_token,
            EInstrKindStore,
            .store = {
              {},
              index_index,
              {
                { ETypeKindU64 },
                { ._unsigned = i },
              },
            },
          );

          emit_instr(
            &parser->ir->procs,
            temp_token,
            EInstrKindCopyToRef,
            .copy_to_ref = {
              dest_name,
              dest_index,
              true,
              {},
              index_index,
              {},
              element_index,
            },
          );

          ++i;

          if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
              temp_token.id != TT_CBRACE)
            parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CBRACE), "`,` or `]`");
        }
      }

      parser_expect_token(parser, MASK(TT_CBRACE), "`,` or `]`");

      if (i == 0)
        parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len -= 2;

      parser->varss->items[parser->varss->len - 1].items[dest_index].type = (EType) {
        ETypeKindArray,
        {
          .array_element = malloc(sizeof(EType)),
          .array_len = i,
        },
        {
          token.file_path,
          token.row,
          token.col,
        },
        NULL,
        0,
        false,
      };
      *parser->varss->items[parser->varss->len - 1].items[dest_index].type.array_element = element_type;
    } break;

    case TT_IDENT: {
      Token name_token = token;

      bool skip = true;

      ETypes generics = {0};

      if (parser_peek_token(parser, &token) != TokenStatusEOF &&
          token.id == TT_GBEGIN) {
        parser_next_token(parser, NULL);

        Token temp_token;
        while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
               temp_token.id != TT_GEND) {
          parser_parse_type(parser);

          DA_APPEND(generics, parser->last_type);

          if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
              temp_token.id != TT_GEND)
            parser_expect_token(parser,
                                MASK(TT_COMMA) |
                                MASK(TT_GEND),
                                "`,` or `:>`");
        }

        parser_expect_token(parser, MASK(TT_GEND), "`:>`");
        parser_peek_token(parser, &token);
        parser_expect_token(parser, MASK(TT_OPAREN) | MASK(TT_COLON), "`(` or `:`");

        skip = false;
      }

      if ((!skip || parser_peek_token(parser, &token) != TokenStatusEOF) &&
          token.id == TT_COLONCOLON) {
        parse_moduled_ident(parser, name_token);
        name_token.lexeme = parser->moduled_ident;

        if (parser_peek_token(parser, &token) != TokenStatusEOF &&
            token.id == TT_GBEGIN) {
          parser_next_token(parser, NULL);

          Token temp_token;
          while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
                 temp_token.id != TT_GEND) {
            parser_parse_type(parser);

            DA_APPEND(generics, parser->last_type);

            if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
                temp_token.id != TT_GEND)
              parser_expect_token(parser,
                                  MASK(TT_COMMA) |
                                  MASK(TT_GEND),
                                  "`,` or `:>`");
          }

          parser_expect_token(parser, MASK(TT_GEND), "`:>`");
          parser_peek_token(parser, &token);
          parser_expect_token(parser, MASK(TT_OPAREN) | MASK(TT_COLON), "`(` or `:`");

          skip = false;
        }

        if ((!skip || parser_peek_token(parser, &token) != TokenStatusEOF) &&
            token.id == TT_OPAREN) {
          if (skip)
            parser_next_token(parser, NULL);

          Indices arg_indices = {0};

          while (parser_peek_token(parser, &token) != TokenStatusEOF &&
                 token.id != TT_CPAREN) {
            u32 arg_index = alloc_var(parser, (Str) {0}, token);
            DA_APPEND(arg_indices, arg_index);

            parser_parse_expr(parser, (Str) {0}, arg_index);

            if (parser_peek_token(parser, &token) == TokenStatusEOF || token.id != TT_CPAREN)
              parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CPAREN), "`,` or `)`");
          }

          emit_instr(
            &parser->ir->procs,
            name_token,
            EInstrKindCallAssign,
            .call_assign = {
              dest_name,
              dest_index,
              name_token.lexeme,
              NULL,
              0,
              generics,
              arg_indices,
            },
          );

          parser_expect_token(parser, MASK(TT_CPAREN), "`)`");
        } else if ((!skip || parser_peek_token(parser, &token) != TokenStatusEOF) &&
                   token.id == TT_COLON) {
          if (skip)
            parser_next_token(parser, NULL);

          u32 i = 0;

          Token temp_token;
          while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
                 temp_token.id != TT_END) {
            u32 element_index = alloc_var(parser, (Str) {0}, token);

            parser_peek_token(parser, &temp_token);
            parser_expect_token(parser, MASK(TT_IDENT), "identifier");
            parser_expect_token(parser, MASK(TT_SET), "`=`");
            parser_parse_expr(parser, (Str) {0}, element_index);

            emit_instr(
              &parser->ir->procs,
              temp_token,
              EInstrKindCopyToField,
              .copy_to_field = {
                dest_name,
                dest_index,
                temp_token.lexeme,
                {},
                element_index,
              },
            );

            ++i;

            if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
                temp_token.id != TT_END)
              parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_END), "`,` or `end`");
          }

          parser_expect_token(parser, MASK(TT_END), "`,` or `end`");

          if (i == 0)
            --parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len;

          parser->varss->items[parser->varss->len - 1].items[dest_index].type = (EType) {
            ETypeKindStruct,
            {
              .name = name_token.lexeme,
              .generics = generics,
            },
            {
              token.file_path,
              token.row,
              token.col,
            },
            NULL,
            0,
            false,
          };
        } else {
          emit_instr(
            &parser->ir->procs,
            name_token,
            EInstrKindCopy,
            .copy = {
              dest_name,
              dest_index,
              name_token.lexeme,
              (u32) -1,
              false,
            },
          );
        }
      } else if ((!skip || parser_peek_token(parser, &token) != TokenStatusEOF) &&
                 token.id == TT_OPAREN) {
        if (skip)
          parser_next_token(parser, NULL);

        Indices arg_indices = {0};

        while (parser_peek_token(parser, &token) != TokenStatusEOF &&
               token.id != TT_CPAREN) {
          u32 arg_index = alloc_var(parser, (Str) {0}, token);
          DA_APPEND(arg_indices, arg_index);

          parser_parse_expr(parser, (Str) {0}, arg_index);

          if (parser_peek_token(parser, &token) == TokenStatusEOF || token.id != TT_CPAREN)
            parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CPAREN), "`,` or `)`");
        }

        emit_instr(
          &parser->ir->procs,
          name_token,
          EInstrKindCallAssign,
          .call_assign = {
            dest_name,
            dest_index,
            name_token.lexeme,
            NULL,
            0,
            generics,
            arg_indices,
          },
        );

        parser_expect_token(parser, MASK(TT_CPAREN), "`)`");
      } else if ((!skip || parser_peek_token(parser, &token) != TokenStatusEOF) &&
                 token.id == TT_COLON) {
        if (skip)
          parser_next_token(parser, NULL);

        u32 i = 0;

        Token temp_token;
        while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
               temp_token.id != TT_END) {
          u32 element_index = alloc_var(parser, (Str) {0}, token);

          parser_peek_token(parser, &temp_token);
          parser_expect_token(parser, MASK(TT_IDENT), "identifier");
          parser_expect_token(parser, MASK(TT_SET), "`=`");
          parser_parse_expr(parser, (Str) {0}, element_index);

          emit_instr(
            &parser->ir->procs,
            temp_token,
            EInstrKindCopyToField,
            .copy_to_field = {
              dest_name,
              dest_index,
              temp_token.lexeme,
              {},
              element_index,
            },
          );

          ++i;

          if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
              temp_token.id != TT_END)
            parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_END), "`,` or `end`");
        }

        parser_expect_token(parser, MASK(TT_END), "`,` or `end`");

        if (i == 0)
          --parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len;

        parser->varss->items[parser->varss->len - 1].items[dest_index].type = (EType) {
          ETypeKindStruct,
          {
            .name = name_token.lexeme,
            .generics = generics,
          },
          {
            token.file_path,
            token.row,
            token.col,
          },
          NULL,
          0,
          false,
        };
      } else if ((!skip || parser_peek_token(parser, &token) != TokenStatusEOF) &&
                 token.id == TT_TILDE) {
        if (skip)
          parser_next_token(parser, NULL);

        parser_peek_token(parser, &token);
        parser_expect_token(parser, MASK(TT_IDENT), "identifier");

        Token temp_token;
        if (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
            temp_token.id == TT_SET) {
          parser_next_token(parser, NULL);

          u32 temp0_index = alloc_var(parser, (Str) {0}, temp_token);
          parser_parse_expr(parser, (Str) {0}, temp0_index);

          u32 temp1_index = alloc_var(parser, (Str) {0}, temp_token);
          emit_instr(
            &parser->ir->procs,
            token,
            EInstrKindCopyToField,
            .copy_to_field = {
              {},
              temp1_index,
              token.lexeme,
              {},
              temp0_index,
            },
          );

          emit_instr(
            &parser->ir->procs,
            token,
            EInstrKindCopy,
            .copy = {
              dest_name,
              dest_index,
              {},
              temp1_index,
            },
          );

          parser->varss->items[parser->varss->len - 1].items[temp1_index].type = (EType) {
            ETypeKindUnion,
            {
              .name = name_token.lexeme,
            },
            {
              token.file_path,
              token.row,
              token.col,
            },
            NULL,
            0,
            false,
          };
        } else {
          ETypeLoc loc = { token.file_path, token.row, token.col };
          emit_instr(
            &parser->ir->procs,
            token,
            EInstrKindStore,
            .store = {
              dest_name,
              dest_index,
              {
                {
                  .kind = ETypeKindEnum,
                  { { .name = name_token.lexeme } },
                  .loc = loc,
                },
                { .variant = { .name = token.lexeme } },
              },
            },
          );
        }
      } else {
        u32 src_index = get_var_index(parser->varss, name_token.lexeme);
        emit_instr(
          &parser->ir->procs,
          name_token,
          EInstrKindCopy,
          .copy = {
            dest_name,
            dest_index,
            name_token.lexeme,
            src_index,
            false,
          },
        );
      }
    } break;

    case TT_NULL: {
      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindStoreNull,
        .store_null = { dest_name, dest_index },
      );
    } break;
    }
  }
}

static void parser_parse_post_expr_impl(Parser *parser, Str dest_name,
                                        u32 dest_index, Token *ref_token) {
  u32 alloc_index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len;
  u32 temp0_index = alloc_var(parser, (Str) {0}, (Token) {});
  parser_parse_primary_expr(parser, (Str) {0}, temp0_index, false);
  u32 index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len - 2;

  Token token;
  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         (token.id == TT_AS || token.id == TT_OBRACE || token.id == TT_DOT)) {
    parser_next_token(parser, NULL);

    u32 temp1_index = alloc_var(parser, (Str) {0}, (Token) {});

    if (token.id == TT_AS) {
      parser_parse_type(parser);

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindCast,
        .cast = {
          {},
          temp1_index,
          parser->last_type,
          {},
          temp0_index,
        },
      );

      if (ref_token) {
        Vars *vars = parser->varss->items + parser->varss->len - 1;
        vars->items[temp1_index].referred_to = true;

        u32 temp2_index = alloc_var(parser, (Str) {0}, token);
        emit_instr(
          &parser->ir->procs,
          token,
          EInstrKindRef,
          .ref = {
            {},
            temp2_index,
            {},
            temp1_index,
          },
        );
        temp1_index = temp2_index;
      }
    } else if (token.id == TT_OBRACE) {
      u32 temp2_index = alloc_var(parser, (Str) {0}, token);

      parser_parse_expr(parser, (Str) {0}, temp2_index);
      parser_expect_token(parser, MASK(TT_CBRACE), "`]`");

      Token temp_token;
      bool not_last = (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
                       (temp_token.id == TT_OBRACE || temp_token.id == TT_DOT));

      if (not_last || ref_token != NULL) {
        Vars *vars = parser->varss->items + parser->varss->len - 1;
        vars->items[temp1_index].referred_to = true;
      }

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindCopyFromRef,
        .copy_from_ref = {
          {},
          temp1_index,
          {},
          temp0_index,
          true,
          {},
          temp2_index,
          not_last || ref_token != NULL,
          !not_last && ref_token != NULL,
        },
      );
    } else if (token.id == TT_DOT) {
      Token field_name_token;
      parser_peek_token(parser, &field_name_token);
      parser_expect_token(parser, MASK(TT_IDENT) | MASK(TT_INT), "identifier or integer");

      Token temp_token;
      bool not_last = (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
                       (temp_token.id == TT_OBRACE || temp_token.id == TT_DOT));

      if (not_last || ref_token != NULL) {
        Vars *vars = parser->varss->items + parser->varss->len - 1;
        vars->items[temp1_index].referred_to = true;
      }

      if (field_name_token.id == TT_IDENT) {
        emit_instr(
          &parser->ir->procs,
          token,
          EInstrKindCopyFromField,
          .copy_from_field = {
            {},
            temp1_index,
            {},
            temp0_index,
            field_name_token.lexeme,
            not_last || ref_token != NULL,
            !not_last && ref_token != NULL,
          },
        );
      } else {
        emit_instr(
          &parser->ir->procs,
          token,
          EInstrKindCopyFromOffset,
          .copy_from_offset = {
            {},
            temp1_index,
            {},
            temp0_index,
            str_to_u32(field_name_token.lexeme),
            false,
            not_last || ref_token != NULL,
            !not_last && ref_token != NULL,
          },
        );
      }
    }

    index = (u32) -1;
    temp0_index = temp1_index;
  }

  if (index == (u32) -1) {
    emit_instr(
      &parser->ir->procs,
      (Token) {},
      EInstrKindCopy,
      .copy = {
        dest_name,
        dest_index,
        {},
        temp0_index,
        false,
      },
    );
  } else {
    EProc *proc = parser->ir->procs.items + parser->ir->procs.len - 1;
    Vars *vars = parser->varss->items + parser->varss->len - 1;
    if (ref_token) {
      backpatch_dest_ref(proc, vars, index, dest_name, dest_index, temp0_index, alloc_index, &token);
    } else {
      remove_instr(&proc->instrs, alloc_index);
      backpatch_dest(proc, index, dest_name, dest_index, temp0_index);
    }
    if (vars->items[temp0_index].type.kind != ETypeKindUnit)
      vars->items[dest_index].type = type_clone(&vars->items[temp0_index].type);
  }
}

static void parser_parse_unary_expr_impl(Parser *parser, Str dest_name, u32 dest_index) {
  Token token;
  parser_peek_token(parser, &token);

  if (token.id == TT_AND || token.id == TT_STAR ||
      token.id == TT_LENOF || token.id == TT_SIZEOF ||
      token.id == TT_NOT) {
    parser_next_token(parser, NULL);

    switch (token.id) {
    case TT_AND: {
      parser_parse_post_expr(parser, dest_name, dest_index, &token);
    } break;

    case TT_STAR: {
      u32 temp_index = alloc_var(parser, (Str) {0}, (Token) {});
      parser_parse_unary_expr(parser, (Str) {0}, temp_index);

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindCopyFromRef,
        .copy_from_ref = {
          dest_name,
          dest_index,
          {},
          temp_index,
          false,
          {},
          0,
        },
      );
    } break;

    case TT_LENOF: {
      u32 temp_index = alloc_var(parser, (Str) {0}, (Token) {});
      parser_parse_unary_expr(parser, (Str) {0}, temp_index);

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindLenOf,
        .len_of = {
          dest_name,
          dest_index,
          {},
          temp_index,
        },
      );
    } break;

    case TT_SIZEOF: {
      parser_parse_type(parser);

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindSizeOf,
        .size_of = {
          dest_name,
          dest_index,
          parser->last_type,
        },
      );
    } break;

    case TT_NOT: {
      u32 temp_index = alloc_var(parser, (Str) {0}, (Token) {});
      parser_parse_unary_expr(parser, (Str) {0}, temp_index);

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindNot,
        .not = {
          dest_name,
          dest_index,
          {},
          temp_index,
        },
      );
    } break;
    }
  } else {
    parser_parse_post_expr(parser, dest_name, dest_index, NULL);
  }
}

static void parser_parse_mul_impl(Parser *parser, Str dest_name, u32 dest_index) {
  u32 alloc_index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len;
  u32 temp0_index = alloc_var(parser, (Str) {0}, (Token) {});
  parser_parse_unary_expr(parser, (Str) {0}, temp0_index);
  u32 index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len - 2;

  Token token;
  u32 temp1_index = (u32) -1;
  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         (token.id == TT_STAR || token.id == TT_SLASH || token.id == TT_PERC)) {
    parser_next_token(parser, NULL);

    index = (u32) -1;
    if (temp1_index == (u32) -1)
      temp1_index = alloc_var(parser, (Str) {0}, token);

    parser_parse_unary_expr(parser, (Str) {0}, temp1_index);

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindBinOp,
      .bin_op = {
        {},
        temp0_index,
        {},
        temp0_index,
        {},
        temp1_index,
        token.id == TT_STAR ? EBinOpKindMul :
          token.id == TT_SLASH ? EBinOpKindDiv : EBinOpKindRem,
      },
    );
  }

  if (index == (u32) -1) {
    emit_instr(
      &parser->ir->procs,
      (Token) {},
      EInstrKindCopy,
      .copy = {
        dest_name,
        dest_index,
        {},
        temp0_index,
        false,
      },
    );
  } else {
    remove_instr(&parser->ir->procs.items[parser->ir->procs.len - 1].instrs, alloc_index);
    backpatch_dest(parser->ir->procs.items + parser->ir->procs.len - 1,
                   index, dest_name, dest_index, temp0_index);
    Vars *vars = parser->varss->items + parser->varss->len - 1;
    if (vars->items[temp0_index].type.kind != ETypeKindUnit)
      vars->items[dest_index].type = type_clone(&vars->items[temp0_index].type);
  }
}

static void parser_parse_add_impl(Parser *parser, Str dest_name, u32 dest_index) {
  u32 alloc_index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len;
  u32 temp0_index = alloc_var(parser, (Str) {0}, (Token) {});
  parser_parse_mul(parser, (Str) {0}, temp0_index);
  u32 index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len - 2;

  Token token;
  u32 temp1_index = (u32) -1;
  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         (token.id == TT_PLUS || token.id == TT_MINUS)) {
    parser_next_token(parser, NULL);

    index = (u32) -1;
    if (temp1_index == (u32) -1)
      temp1_index = alloc_var(parser, (Str) {0}, token);

    parser_parse_mul(parser, (Str) {0}, temp1_index);

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindBinOp,
      .bin_op = {
        {},
        temp0_index,
        {},
        temp0_index,
        {},
        temp1_index,
        token.id == TT_PLUS ? EBinOpKindAdd : EBinOpKindSub,
      },
    );
  }

  if (index == (u32) -1) {
    emit_instr(
      &parser->ir->procs,
      (Token) {},
      EInstrKindCopy,
      .copy = {
        dest_name,
        dest_index,
        {},
        temp0_index,
        false,
      },
    );
  } else {
    remove_instr(&parser->ir->procs.items[parser->ir->procs.len - 1].instrs, alloc_index);
    backpatch_dest(parser->ir->procs.items + parser->ir->procs.len - 1,
                   index, dest_name, dest_index, temp0_index);
    Vars *vars = parser->varss->items + parser->varss->len - 1;
    if (vars->items[temp0_index].type.kind != ETypeKindUnit)
      vars->items[dest_index].type = type_clone(&vars->items[temp0_index].type);
  }
}

static void parser_parse_shift_impl(Parser *parser, Str dest_name, u32 dest_index) {
  u32 alloc_index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len;
  u32 temp0_index = alloc_var(parser, (Str) {0}, (Token) {});
  parser_parse_add(parser, (Str) {0}, temp0_index);
  u32 index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len - 2;

  Token token;
  u32 temp1_index = (u32) -1;
  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         (token.id == TT_LSHIFT || token.id == TT_RSHIFT)) {
    parser_next_token(parser, NULL);

    index = (u32) -1;
    if (temp1_index == (u32) -1)
      temp1_index = alloc_var(parser, (Str) {0}, token);

    parser_parse_add(parser, (Str) {0}, temp1_index);

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindBinOp,
      .bin_op = {
        {},
        temp0_index,
        {},
        temp0_index,
        {},
        temp1_index,
        token.id == TT_LSHIFT ? EBinOpKindLShift : EBinOpKindRShift,
      },
    );
  }

  if (index == (u32) -1) {
    emit_instr(
      &parser->ir->procs,
      (Token) {},
      EInstrKindCopy,
      .copy = {
        dest_name,
        dest_index,
        {},
        temp0_index,
        false,
      },
    );
  } else {
    remove_instr(&parser->ir->procs.items[parser->ir->procs.len - 1].instrs, alloc_index);
    backpatch_dest(parser->ir->procs.items + parser->ir->procs.len - 1,
                   index, dest_name, dest_index, temp0_index);
    Vars *vars = parser->varss->items + parser->varss->len - 1;
    if (vars->items[temp0_index].type.kind != ETypeKindUnit)
      vars->items[dest_index].type = type_clone(&vars->items[temp0_index].type);
  }
}

static void parser_parse_bit_impl(Parser *parser, Str dest_name, u32 dest_index) {
  u32 alloc_index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len;
  u32 temp0_index = alloc_var(parser, (Str) {0}, (Token) {});
  parser_parse_shift(parser, (Str) {0}, temp0_index);
  u32 index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len - 2;

  Token token;
  u32 temp1_index = (u32) -1;
  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         token.id == TT_XOR) {
    parser_next_token(parser, NULL);

    index = (u32) -1;
    if (temp1_index == (u32) -1)
      temp1_index = alloc_var(parser, (Str) {0}, token);

    parser_parse_shift(parser, (Str) {0}, temp1_index);

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindBinOp,
      .bin_op = {
        {},
        temp0_index,
        {},
        temp0_index,
        {},
        temp1_index,
        EBinOpKindXor,
      },
    );
  }

  if (index == (u32) -1) {
    emit_instr(
      &parser->ir->procs,
      (Token) {},
      EInstrKindCopy,
      .copy = {
        dest_name,
        dest_index,
        {},
        temp0_index,
        false,
      },
    );
  } else {
    remove_instr(&parser->ir->procs.items[parser->ir->procs.len - 1].instrs, alloc_index);
    backpatch_dest(parser->ir->procs.items + parser->ir->procs.len - 1,
                   index, dest_name, dest_index, temp0_index);
    Vars *vars = parser->varss->items + parser->varss->len - 1;
    if (vars->items[temp0_index].type.kind != ETypeKindUnit)
      vars->items[dest_index].type = type_clone(&vars->items[temp0_index].type);
  }
}

static void parser_parse_cmp_impl(Parser *parser, Str dest_name, u32 dest_index) {
  u32 alloc_index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len;
  u32 temp0_index = alloc_var(parser, (Str) {0}, (Token) {});
  parser_parse_bit(parser, (Str) {0}, temp0_index);
  u32 index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len - 2;

  Token token;
  if (parser_peek_token(parser, &token) != TokenStatusEOF &&
      (token.id == TT_EQ || token.id == TT_NE ||
       token.id == TT_LS || token.id == TT_LE ||
       token.id == TT_GT || token.id == TT_GE)) {
    parser_next_token(parser, NULL);

    index = (u32) -1;
    u32 temp1_index = alloc_var(parser, (Str) {0}, token);

    parser_parse_bit(parser, (Str) {0}, temp1_index);

    static EBinOpKind cmp_ops[] = {
      [TT_EQ] = EBinOpKindEq,
      [TT_NE] = EBinOpKindNe,
      [TT_LS] = EBinOpKindLs,
      [TT_LE] = EBinOpKindLe,
      [TT_GT] = EBinOpKindGt,
      [TT_GE] = EBinOpKindGe,
    };

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindBinOp,
      .bin_op = {
        dest_name,
        dest_index,
        {},
        temp0_index,
        {},
        temp1_index,
        cmp_ops[token.id],
      },
    );
  }

  if (index != (u32) -1) {
    remove_instr(&parser->ir->procs.items[parser->ir->procs.len - 1].instrs, alloc_index);
    backpatch_dest(parser->ir->procs.items + parser->ir->procs.len - 1,
                   index, dest_name, dest_index, temp0_index);
    Vars *vars = parser->varss->items + parser->varss->len - 1;
    if (vars->items[temp0_index].type.kind != ETypeKindUnit)
      vars->items[dest_index].type = type_clone(&vars->items[temp0_index].type);
  }
}

static void parser_parse_log_impl(Parser *parser, Str dest_name, u32 dest_index) {
  u32 alloc_index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len;
  u32 temp0_index = alloc_var(parser, (Str) {0}, (Token) {});
  parser_parse_cmp(parser, (Str) {0}, temp0_index);
  u32 index = parser->ir->procs.items[parser->ir->procs.len - 1].instrs.len - 2;

  Token token;
  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         (token.id == TT_AND || token.id == TT_OR)) {
    parser_next_token(parser, NULL);

    Token temp_token;
    if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
        (temp_token.id != TT_AND && temp_token.id != TT_OR)) {
      index = (u32) -1;
      u32 temp1_index = alloc_var(parser, (Str) {0}, token);

      parser_parse_cmp(parser, (Str) {0}, temp1_index);

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindBinOp,
        .bin_op = {
          {},
          temp0_index,
          {},
          temp0_index,
          {},
          temp1_index,
          token.id == TT_AND ? EBinOpKindAnd : EBinOpKindOr,
        },
      );

      continue;
    }

    if (token.id == TT_AND)
      parser_expect_token(parser, MASK(TT_AND), "`&`");
    else if (token.id == TT_OR)
      parser_expect_token(parser, MASK(TT_OR), "`|`");

    if (token.id == TT_AND) {
      EInstrs *instrs = &parser->ir->procs.items[parser->ir->procs.len - 1].instrs;

      u32 cond_jump_index = instrs->len;

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindJumpIfNot,
        .jump_if_not = { temp0_index, 0 },
      );

      index = (u32) -1;

      parser_parse_cmp(parser, (Str) {0}, temp0_index);

      u32 jump_index = instrs->len;

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindJump,
        .jump = { 0 },
      );

      instrs->items[cond_jump_index].as.jump_if_not.target = instrs->len;

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindStore,
        .store = {
          {},
          temp0_index,
          {
            { ETypeKindBool },
            { ._unsigned = 0 },
          },
        },
      );

      instrs->items[jump_index].as.jump.target = instrs->len;
    } else if (token.id == TT_OR) {
      EInstrs *instrs = &parser->ir->procs.items[parser->ir->procs.len - 1].instrs;

      u32 cond_jump_index = instrs->len;

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindJumpIf,
        .jump_if = { temp0_index, 0 },
      );

      index = (u32) -1;

      parser_parse_cmp(parser, (Str) {0}, temp0_index);

      u32 jump_index = instrs->len;

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindJump,
        .jump = { 0 },
      );

      instrs->items[cond_jump_index].as.jump_if.target = instrs->len;

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindStore,
        .store = {
          {},
          temp0_index,
          {
            { ETypeKindBool },
            { ._unsigned = 1 },
          },
        },
      );

      instrs->items[jump_index].as.jump.target = instrs->len;
    }
  }

  if (index == (u32) -1) {
    emit_instr(
      &parser->ir->procs,
      (Token) {},
      EInstrKindCopy,
      .copy = {
        dest_name,
        dest_index,
        {},
        temp0_index,
        false,
      },
    );
  } else {
    remove_instr(&parser->ir->procs.items[parser->ir->procs.len - 1].instrs, alloc_index);
    backpatch_dest(parser->ir->procs.items + parser->ir->procs.len - 1,
                   index, dest_name, dest_index, temp0_index);
    Vars *vars = parser->varss->items + parser->varss->len - 1;
    if (vars->items[temp0_index].type.kind != ETypeKindUnit)
      vars->items[dest_index].type = type_clone(&vars->items[temp0_index].type);
  }
}

static void parser_parse_stmt_impl(Parser *parser) {
  Token token;
  parser_peek_token(parser, &token);
  parser_expect_token(parser,
                      MASK(TT_LET) | MASK(TT_IDENT) |
                      MASK(TT_RET) | MASK(TT_RETVAL) |
                      MASK(TT_WHILE) | MASK(TT_IF) |
                      MASK(TT_ASM) | MASK(TT_BREAK) |
                      MASK(TT_CONTINUE),
                      "`let`, identifier, `ret`, `retval`, `while`, `if`, `asm`, `break` or `continue`");

  if (token.id == TT_LET) {
    Token name_token;
    parser_peek_token(parser, &name_token);
    parser_expect_token(parser, MASK(TT_IDENT) | MASK(TT_OPAREN), "identifier or `(`");

    u32 index = alloc_var(parser, (Str) {0}, token);

    if (name_token.id == TT_IDENT) {
      parser_expect_token(parser, MASK(TT_SET), "`=`");
      parser_parse_expr(parser, (Str) {0}, index);

      EProc *proc = parser->ir->procs.items + parser->ir->procs.len - 1;

      get_var_by_index(parser->varss, index)->name = name_token.lexeme;
      backpatch_dest(proc, proc->instrs.len - 1, name_token.lexeme, index, index);

      EInstr *instr = proc->instrs.items + proc->instrs.len - 1;
      if (instr->kind == EInstrKindCopy)
        instr->as.copy.is_explicit = true;
    } else {
      Tokens name_tokens = {0};

      parser_peek_token(parser, &name_token);
      parser_expect_token(parser, MASK(TT_IDENT), "identifier");

      DA_APPEND(name_tokens, name_token);

      while (parser_peek_token(parser, &name_token) != TokenStatusEOF &&
             name_token.id != TT_CPAREN) {
        parser_expect_token(parser, MASK(TT_COMMA), "`,` or `)`");
        parser_peek_token(parser, &name_token);
        parser_expect_token(parser, MASK(TT_IDENT), "identifier");

        DA_APPEND(name_tokens, name_token);
      }

      parser_expect_token(parser, MASK(TT_CPAREN), "`,` or `)`");
      parser_expect_token(parser, MASK(TT_SET), "`=`");
      parser_parse_expr(parser, (Str) {0}, index);

      for (u32 i = 0; i < name_tokens.len; ++i) {
        Token *name_token = name_tokens.items + i;
        u32 field_index = alloc_var(parser, name_token->lexeme, *name_token);

        emit_instr(
          &parser->ir->procs,
          *name_token,
          EInstrKindCopyFromOffset,
          .copy_from_offset = {
            name_token->lexeme,
            field_index,
            {},
            index,
            i,
            false,
            false,
            false,
          },
        );
      }
    }
  } else if (token.id == TT_IDENT) {
    Token name_token = token;

    parser_peek_token(parser, &token);

    if (token.id == TT_COLONCOLON) {
      parse_moduled_ident(parser, name_token);
      name_token.lexeme = parser->moduled_ident;

      parser_peek_token(parser, &token);
      parser_expect_token(parser, MASK(TT_OPAREN) | MASK(TT_GBEGIN), "`(` or `<:`");
    } else {
      parser_expect_token(parser,
                          MASK(TT_SET) | MASK(TT_COLONSET) |
                          MASK(TT_OPAREN) | MASK(TT_GBEGIN) |
                          MASK(TT_OBRACE) | MASK(TT_DOT),
                          "`=`, `:=`, `(`, `<:`, `[` or `.`");
    }

    if (token.id == TT_SET) {
      u32 index = get_var_index(parser->varss, name_token.lexeme);
      if (index == (u32) -1) {
        u32 temp_index = alloc_var(parser, (Str) {0}, token);
        parser_parse_expr(parser, (Str) {0}, temp_index);

        emit_instr(
          &parser->ir->procs,
          token,
          EInstrKindCopy,
          .copy = {
            name_token.lexeme,
            index,
            {},
            temp_index,
          },
        );
      } else {
        parser_parse_expr(parser, name_token.lexeme, index);
      }

      EProc *proc = parser->ir->procs.items + parser->ir->procs.len - 1;
      EInstr *instr = proc->instrs.items + proc->instrs.len - 1;
      if (instr->kind == EInstrKindCopy)
        instr->as.copy.is_explicit = true;
    } else if (token.id == TT_COLONSET) {
      u32 index = get_var_index(parser->varss, name_token.lexeme);
      u32 temp_index = alloc_var(parser, (Str) {0}, token);
      parser_parse_expr(parser, (Str) {0}, temp_index);

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindCopyToRef,
        .copy_to_ref = {
          name_token.lexeme,
          index,
          false,
          {},
          0,
          {},
          temp_index,
        },
      );
    } else if (token.id == TT_OPAREN || token.id == TT_GBEGIN) {
      ETypes generics = {0};

      if (token.id == TT_GBEGIN) {
        Token temp_token;
        while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
               temp_token.id != TT_GEND) {
          parser_parse_type(parser);

          DA_APPEND(generics, parser->last_type);

          if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
              temp_token.id != TT_GEND)
            parser_expect_token(parser,
                                MASK(TT_COMMA) |
                                MASK(TT_GEND),
                                "`,` or `:>`");
        }

        parser_expect_token(parser, MASK(TT_GEND), "`:>`");
        parser_expect_token(parser, MASK(TT_OPAREN), "`(`");
      }

      Indices arg_indices = {0};

      Token temp_token;
      while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
             temp_token.id != TT_CPAREN) {
        u32 arg_index = alloc_var(parser, (Str) {0}, token);
        DA_APPEND(arg_indices, arg_index);

        parser_parse_expr(parser, (Str) {0}, arg_index);

        if (parser_peek_token(parser, &temp_token) == TokenStatusEOF ||
            temp_token.id != TT_CPAREN)
          parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CPAREN), "`,` or `)`");
      }
      parser_expect_token(parser, MASK(TT_CPAREN), "`,` or `)`");

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindCall,
        .call = { name_token.lexeme, NULL, 0, generics, arg_indices },
      );
    } else if (token.id == TT_OBRACE || token.id == TT_DOT) {
      u32 temp0_index;
      if (token.id == TT_DOT) {
        Token field_name_token;
        parser_peek_token(parser, &field_name_token);
        parser_expect_token(parser, MASK(TT_IDENT) | MASK(TT_INT), "identifier or integer");

        Token temp_token;
        if (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
            (temp_token.id == TT_DOT || temp_token.id == TT_OBRACE)) {
          temp0_index = alloc_var(parser, (Str) {0}, token);
          if (field_name_token.id == TT_IDENT) {
            emit_instr(
              &parser->ir->procs,
              token,
              EInstrKindCopyFromField,
              .copy_from_field = {
                {},
                temp0_index,
                name_token.lexeme,
                get_var_index(parser->varss, name_token.lexeme),
                field_name_token.lexeme,
                true,
                false,
              },
            );
          } else {
            emit_instr(
              &parser->ir->procs,
              token,
              EInstrKindCopyFromOffset,
              .copy_from_offset = {
                {},
                temp0_index,
                name_token.lexeme,
                get_var_index(parser->varss, name_token.lexeme),
                str_to_u32(field_name_token.lexeme),
                false,
                true,
                false,
              },
            );
          }
        } else {
          parser_peek_token(parser, &token);
          parser_expect_token(parser, MASK(TT_SET), "`=`");

          u32 new_index = alloc_var(parser, (Str) {0}, token);
          parser_parse_expr(parser, (Str) {0}, new_index);

          if (field_name_token.id == TT_IDENT) {
            emit_instr(
              &parser->ir->procs,
              token,
              EInstrKindCopyToField,
              .copy_to_field = {
                name_token.lexeme,
                get_var_index(parser->varss, name_token.lexeme),
                field_name_token.lexeme,
                {},
                new_index,
              },
            );
          } else {
            emit_instr(
              &parser->ir->procs,
              token,
              EInstrKindCopyToOffset,
              .copy_to_offset = {
                name_token.lexeme,
                get_var_index(parser->varss, name_token.lexeme),
                str_to_u32(field_name_token.lexeme),
                {},
                new_index,
              },
            );
          }
        }
      } else {
        u32 index_index = alloc_var(parser, (Str) {0}, token);
        parser_parse_expr(parser, (Str) {0}, index_index);
        parser_expect_token(parser, MASK(TT_CBRACE), "`]`");

        Token temp_token;
        if (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
            (temp_token.id == TT_DOT || temp_token.id == TT_OBRACE)) {
          temp0_index = alloc_var(parser, (Str) {0}, token);
          emit_instr(
            &parser->ir->procs,
            token,
            EInstrKindCopyFromRef,
            .copy_from_ref = {
              {},
              temp0_index,
              name_token.lexeme,
              get_var_index(parser->varss, name_token.lexeme),
              true,
              {},
              index_index,
              true,
            },
          );
        } else {
          parser_peek_token(parser, &token);
          parser_expect_token(parser, MASK(TT_SET), "`=`");

          u32 new_index = alloc_var(parser, (Str) {0}, token);
          parser_parse_expr(parser, (Str) {0}, new_index);

          emit_instr(
            &parser->ir->procs,
            token,
            EInstrKindCopyToRef,
            .copy_to_ref = {
              name_token.lexeme,
              get_var_index(parser->varss, name_token.lexeme),
              true,
              {},
              index_index,
              {},
              new_index,
            },
          );
        }
      }

      while (parser_peek_token(parser, &token) != TokenStatusEOF &&
             (token.id == TT_DOT || token.id == TT_OBRACE)) {
        parser_next_token(parser, NULL);

        Token field_name_token;
        u32 index_index;
        if (token.id == TT_DOT) {
          parser_peek_token(parser, &field_name_token);
          parser_expect_token(parser, MASK(TT_IDENT) | MASK(TT_INT), "identifier or integer");
        } else {
          index_index = alloc_var(parser, (Str) {0}, token);
          parser_parse_expr(parser, (Str) {0}, index_index);
          parser_expect_token(parser, MASK(TT_CBRACE), "`]`");
        }

        Token temp_token;
        if (parser_peek_token(parser, &temp_token) == TokenStatusEOF)
          break;

        if (temp_token.id == TT_DOT || temp_token.id == TT_OBRACE) {
          u32 temp1_index = alloc_var(parser, (Str) {0}, token);
          if (token.id == TT_DOT) {
            if (field_name_token.id == TT_IDENT) {
              emit_instr(
                &parser->ir->procs,
                token,
                EInstrKindCopyFromField,
                .copy_from_field = {
                  {},
                  temp1_index,
                  {},
                  temp0_index,
                  field_name_token.lexeme,
                  true,
                  false,
                },
              );
            } else {
              emit_instr(
                &parser->ir->procs,
                token,
                EInstrKindCopyFromOffset,
                .copy_from_offset = {
                  {},
                  temp1_index,
                  {},
                  temp0_index,
                  str_to_u32(field_name_token.lexeme),
                  false,
                  true,
                  false,
                },
              );
            }
          } else {
            emit_instr(
              &parser->ir->procs,
              token,
              EInstrKindCopyFromRef,
              .copy_from_ref = {
                {},
                temp1_index,
                {},
                temp0_index,
                true,
                {},
                index_index,
                true,
              },
            );
          }
          temp0_index = temp1_index;
        } else {
          parser_peek_token(parser, &temp_token);
          parser_expect_token(parser, MASK(TT_SET), "`=`");

          u32 new_index = alloc_var(parser, (Str) {0}, temp_token);
          parser_parse_expr(parser, (Str) {0}, new_index);

          if (token.id == TT_DOT) {
            if (field_name_token.id == TT_IDENT) {
              emit_instr(
                &parser->ir->procs,
                temp_token,
                EInstrKindCopyToField,
                .copy_to_field = {
                  {},
                  temp0_index,
                  field_name_token.lexeme,
                  {},
                  new_index,
                },
              );
            } else {
              emit_instr(
                &parser->ir->procs,
                temp_token,
                EInstrKindCopyToOffset,
                .copy_to_offset = {
                  {},
                  temp0_index,
                  str_to_u32(field_name_token.lexeme),
                  {},
                  new_index,
                },
              );
            }
          } else {
            emit_instr(
              &parser->ir->procs,
              temp_token,
              EInstrKindCopyToRef,
              .copy_to_ref = {
                {},
                temp0_index,
                true,
                {},
                index_index,
                {},
                new_index,
              },
            );
          }
          break;
        }
      }
    }
  } else if (token.id == TT_RET) {
    end_vars_scope(parser, (u32) -1, 0);

    emit_instr(&parser->ir->procs, token, EInstrKindRet,);
  } else if (token.id == TT_RETVAL) {
    u32 ret_val_index = alloc_var(parser, (Str) {0}, token);
    parser_parse_expr(parser, (Str) {0}, ret_val_index);

    make_last_copy_returned(parser);
    end_vars_scope(parser, (u32) -1, 0);

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindRetVal,
      .ret_val = { ret_val_index },
    );
  } else if (token.id == TT_WHILE) {
    EInstrs *instrs = &parser->ir->procs.items[parser->ir->procs.len - 1].instrs;
    Vars *vars = parser->varss->items + parser->varss->len - 1;

    u32 prev_scope_begin = parser->scope_begin;
    parser->scope_begin = vars->len;

    u32 label_index = instrs->len;

    u32 cond_index = alloc_var(parser, (Str) {0}, token);
    parser_parse_expr(parser, (Str) {0}, cond_index);

    u32 jump_index = instrs->len;

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindJumpIfNot,
      .jump_if_not = { cond_index, 0 },
    );

    LoopCtx loop_ctx = {0};
    loop_ctx.scope_begin = parser->scope_begin;

    LoopCtx *prev_loop_ctx = parser->loop_ctx;
    parser->loop_ctx = &loop_ctx;

    while (parser_peek_token(parser, &token) != TokenStatusEOF &&
           (token.id != TT_END && token.id != TT_NOBREAK)) {
      parser_parse_stmt(parser);
    }
    parser_expect_token(parser,
                        MASK(TT_END) | MASK(TT_NOBREAK),
                        "`end` or `nobreak`");

    parser->loop_ctx = prev_loop_ctx;

    end_vars_scope(parser, prev_scope_begin, parser->scope_begin);

    for (u32 i = 0; i < loop_ctx.continues.len; ++i)
      instrs->items[loop_ctx.continues.items[i]].as.jump.target = instrs->len;

    if (loop_ctx.continues.items)
      free(loop_ctx.continues.items);

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindJump,
      .jump = { label_index },
    );

    instrs->items[jump_index].as.jump_if_not.target = instrs->len;

    if (token.id == TT_NOBREAK) {
      u32 prev_scope_begin = parser->scope_begin;
      parser->scope_begin = vars->len;

      while (parser_peek_token(parser, &token) != TokenStatusEOF &&
             token.id != TT_END) {
        parser_parse_stmt(parser);
      }
      parser_expect_token(parser, MASK(TT_END), "`end`");

      end_vars_scope(parser, prev_scope_begin, parser->scope_begin);
    }

    for (u32 i = 0; i < loop_ctx.breaks.len; ++i)
      instrs->items[loop_ctx.breaks.items[i]].as.jump.target = instrs->len;

    if (loop_ctx.breaks.items)
      free(loop_ctx.breaks.items);
  } else if (token.id == TT_IF) {
    EInstrs *instrs = &parser->ir->procs.items[parser->ir->procs.len - 1].instrs;
    Vars *vars = parser->varss->items + parser->varss->len - 1;

    u32 prev_scope_begin = parser->scope_begin;
    parser->scope_begin = vars->len;

    u32 cond_index = alloc_var(parser, (Str) {0}, token);
    parser_parse_expr(parser, (Str) {0}, cond_index);

    u32 jump_index = instrs->len;
    Da(u32) jumps_to_end_indices = {0};

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindJumpIfNot,
      .jump_if_not = { cond_index, 0 },
    );

    while (parser_peek_token(parser, &token) != TokenStatusEOF &&
           token.id != TT_ELIF && token.id != TT_ELSE && token.id != TT_END) {
      parser_parse_stmt(parser);
    }

    end_vars_scope(parser, prev_scope_begin, parser->scope_begin);

    DA_APPEND(jumps_to_end_indices, instrs->len);

    emit_instr(&parser->ir->procs, token, EInstrKindJump, .jump = { 0 });

    while (parser_peek_token(parser, &token) != TokenStatusEOF &&
           token.id != TT_ELSE && token.id != TT_END) {
      prev_scope_begin = parser->scope_begin;
      parser->scope_begin = vars->len;

      instrs->items[jump_index].as.jump_if_not.target = instrs->len;

      parser_expect_token(parser,
                          MASK(TT_ELIF) | MASK(TT_ELSE) | MASK(TT_END),
                          "`elif`, `else` or `end`");
      parser_parse_expr(parser, (Str) {0}, cond_index);

      emit_instr(
        &parser->ir->procs,
        token,
        EInstrKindJumpIfNot,
        .jump_if_not = { cond_index, 0 },
      );

      jump_index = instrs->len - 1;

      while (parser_peek_token(parser, &token) != TokenStatusEOF &&
             token.id != TT_ELIF && token.id != TT_ELSE && token.id != TT_END) {
        parser_parse_stmt(parser);
      }

      end_vars_scope(parser, prev_scope_begin, parser->scope_begin);

      DA_APPEND(jumps_to_end_indices, instrs->len);

      emit_instr(&parser->ir->procs, token, EInstrKindJump, .jump = { 0 });

      instrs->items[jump_index].as.jump_if_not.target = instrs->len;
    }
    parser_expect_token(parser,
                        MASK(TT_ELIF) | MASK(TT_ELSE) | MASK(TT_END),
                        "`elif`, `else` or `end`");

    if (token.id == TT_ELSE) {
      prev_scope_begin = parser->scope_begin;
      parser->scope_begin = vars->len;

      instrs->items[jump_index].as.jump_if_not.target = instrs->len;
      jump_index = instrs->len - 1;

      while (parser_peek_token(parser, &token) != TokenStatusEOF &&
             token.id != TT_END) {
        parser_parse_stmt(parser);
      }
      parser_expect_token(parser, MASK(TT_END), "`end`");

      end_vars_scope(parser, prev_scope_begin, parser->scope_begin);

      instrs->items[jump_index].as.jump.target = instrs->len;
    } else {
      instrs->items[jump_index].as.jump_if_not.target = instrs->len;
    }

    for (u32 i = 0; i < jumps_to_end_indices.len; ++i)
      instrs->items[jumps_to_end_indices.items[i]].as.jump.target = instrs->len;

    if (jumps_to_end_indices.items)
      free(jumps_to_end_indices.items);
  } else if (token.id == TT_ASM) {
    EAsmSegments asm_segments = {0};

    Token temp_token = {0};
    do {
      if (temp_token.id == TT_COMMA)
        parser_next_token(parser, NULL);

      parser_peek_token(parser, &temp_token);
      parser_expect_token(parser,
                          MASK(TT_STR) | MASK(TT_IDENT),
                          "string literal or identifier");

      if (temp_token.id == TT_STR) {
        EAsmSegment asm_segment = {
          EAsmSegmentKindStr,
          {
            temp_token.lexeme.ptr + 1,
            temp_token.lexeme.len - 2,
          },
          0,
        };
        DA_APPEND(asm_segments, asm_segment);
      } else {
        EAsmSegment asm_segment = {
          EAsmSegmentKindVar,
          temp_token.lexeme,
          get_var_index(parser->varss, temp_token.lexeme),
        };
        DA_APPEND(asm_segments, asm_segment);
      }
    } while (parser_peek_token(parser, &temp_token) != TokenStatusEOF &&
             temp_token.id == TT_COMMA);

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindInlineAsm,
      .inline_asm = { asm_segments },
    );
  } else if (token.id == TT_BREAK) {
    if (!parser->loop_ctx) {
      PERROR(STR_FMT":%u:%u: ", "`break` not inside of a loop\n",
             STR_ARG(parser->file_path), token.row + 1,
             token.col + 1);
      parser->has_error = true;
      return;
    }

    end_vars_scope(parser, (u32) -1, parser->loop_ctx->scope_begin);

    EInstrs *instrs = &parser->ir->procs.items[parser->ir->procs.len - 1].instrs;
    DA_APPEND(parser->loop_ctx->breaks, instrs->len);

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindJump,
      .jump = { 0 },
    );
  } else if (token.id == TT_CONTINUE) {
    if (!parser->loop_ctx) {
      PERROR(STR_FMT":%u:%u: ", "`continue` not inside of a loop\n",
             STR_ARG(parser->file_path), token.row + 1,
             token.col + 1);
      parser->has_error = true;
      return;
    }

    end_vars_scope(parser, (u32) -1, parser->loop_ctx->scope_begin);

    EInstrs *instrs = &parser->ir->procs.items[parser->ir->procs.len - 1].instrs;
    DA_APPEND(parser->loop_ctx->continues, instrs->len);

    emit_instr(
      &parser->ir->procs,
      token,
      EInstrKindJump,
      .jump = { 0 },
    );
  }
}

static void parser_parse_proc_impl(Parser *parser) {
  Token token;
  parser_peek_token(parser, &token);
  parser_expect_token(parser, MASK(TT_IDENT), "identifier");
  Token name_token = token;

  ENames generics = {0};

  if (parser_peek_token(parser, &token) != TokenStatusEOF &&
      token.id == TT_GBEGIN) {
    parser_next_token(parser, NULL);
    while (parser_peek_token(parser, &token) != TokenStatusEOF &&
           token.id != TT_GEND) {
      parser_peek_token(parser, &token);
      parser_expect_token(parser, MASK(TT_IDENT), "identifier");

      DA_APPEND(generics, token.lexeme);

      if (parser_peek_token(parser, &token) != TokenStatusEOF &&
          token.id != TT_GEND)
        parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_GEND), "`,` or `:>`");
    }
    parser_expect_token(parser, MASK(TT_GEND), "`:>`");
  }

  emit_proc(&parser->ir->procs, name_token.lexeme, generics, name_token);
  DA_APPEND(*parser->varss, (Vars) {0});

  parser_expect_token(parser, MASK(TT_OPAREN), "`(`");
  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         token.id != TT_CPAREN) {
    parser_peek_token(parser, &token);
    parser_expect_token(parser, MASK(TT_IDENT), "identifier");
    parser_expect_token(parser, MASK(TT_COLON), "`:`");
    parser_parse_type(parser);

    emit_arg(&parser->ir->procs, token.lexeme, parser->last_type);

    if (parser_peek_token(parser, &token) != TokenStatusEOF &&
        token.id != TT_CPAREN)
      parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CPAREN), "`,` or `)`");
  }
  parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_CPAREN), "`,` or `)`");

  if (parser_peek_token(parser, &token) != TokenStatusEOF &&
      token.id == TT_ARROW) {
    parser_next_token(parser, NULL);
    parser_parse_type(parser);
    emit_return_type(&parser->ir->procs, parser->last_type);
  }

  EProc *proc = parser->ir->procs.items + parser->ir->procs.len - 1;
  Vars *vars = parser->varss->items + parser->varss->len - 1;

  for (u32 i = 0; i < proc->args.len; ++i) {
    Var var = {
      proc->args.items[i].name,
      type_clone(&proc->args.items[i].type),
      false,
      {},
      0,
      false,
      false,
      false,
    };
    DA_APPEND(*vars, var);
  }

  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         token.id != TT_END) {
    parser_parse_stmt(parser);
  }

  EInstrs *instrs = &parser->ir->procs.items[parser->ir->procs.len - 1].instrs;
  if (instrs->len == 0 ||
      (instrs->items[instrs->len - 1].kind != EInstrKindRet &&
       instrs->items[instrs->len - 1].kind != EInstrKindRetVal))
  end_vars_scope(parser, 0, true);

  parser_expect_token(parser, MASK(TT_END), "`end`");
}

static void parser_parse_struct_or_union_impl(Parser *parser, bool is_union) {
  Token token;
  parser_peek_token(parser, &token);
  parser_expect_token(parser, MASK(TT_IDENT), "identifier");

  Token name_token = token;
  ENames generics = {0};

  if (!is_union &&
      parser_peek_token(parser, &token) != TokenStatusEOF &&
      token.id == TT_GBEGIN) {
    parser_next_token(parser, NULL);
    while (parser_peek_token(parser, &token) != TokenStatusEOF &&
           token.id != TT_GEND) {
      parser_peek_token(parser, &token);
      parser_expect_token(parser, MASK(TT_IDENT), "identifier");

      DA_APPEND(generics, token.lexeme);

      if (parser_peek_token(parser, &token) == TokenStatusEOF ||
          token.id != TT_GEND)
        parser_expect_token(parser,
                            MASK(TT_COMMA) |
                            MASK(TT_GEND),
                            "`,` or `:>`");
    }
    parser_expect_token(parser, MASK(TT_GEND), "`/`");
  }

  if (is_union)
    emit_union(&parser->ir->unions, name_token.lexeme);
  else
    emit_struct(&parser->ir->structs, name_token.lexeme, generics);

  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         token.id != TT_END) {
    parser_peek_token(parser, &token);
    parser_expect_token(parser, MASK(TT_IDENT), "identifier");
    parser_expect_token(parser, MASK(TT_COLON), "`:`");
    parser_parse_type(parser);

    if (is_union)
      emit_union_field(&parser->ir->unions, token.lexeme, parser->last_type);
    else
      emit_struct_field(&parser->ir->structs, token.lexeme, parser->last_type);

    if (parser_peek_token(parser, &token) == TokenStatusEOF || token.id != TT_END)
      parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_END), "`,` or `end`");
  }
  parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_END), "`,` or `end`");
}

static void parser_parse_enum_impl(Parser *parser) {
  Token token;
  parser_peek_token(parser, &token);
  parser_expect_token(parser, MASK(TT_IDENT), "identifier");

  Token name_token = token;
  ETypeLoc loc = { token.file_path, token.row, token.col };
  EType backing_type = { ETypeKindU32, {}, loc, NULL, 0, false };

  if (parser_peek_token(parser, &token) != TokenStatusEOF &&
      token.id == TT_COLON) {
    parser_next_token(parser, NULL);
    parser_peek_token(parser, &token);
    parser_parse_type(parser);
    backing_type = parser->last_type;

    if (backing_type.kind < ETypeKindS8 ||
        backing_type.kind > ETypeKindU64) {
      PERROR(STR_FMT":%u:%u: ", "backing enum type should be an integer\n",
             STR_ARG(parser->file_path), token.row + 1,
             token.col + 1);
      parser->has_error = true;
      return;
    }
  }

  emit_enum(&parser->ir->enums, name_token.lexeme, backing_type);

  while (parser_peek_token(parser, &token) != TokenStatusEOF &&
         token.id != TT_END) {
    parser_peek_token(parser, &token);
    parser_expect_token(parser, MASK(TT_IDENT), "identifier");

    emit_variant(&parser->ir->enums, token.lexeme);

    if (parser_peek_token(parser, &token) == TokenStatusEOF || token.id != TT_END)
      parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_END), "`,` or `end`");
  }
  parser_expect_token(parser, MASK(TT_COMMA) | MASK(TT_END), "`,` or `end`");
}

static void parser_parse_program(Parser *parser) {
  Token token;
  while (parser_peek_token(parser, &token) != TokenStatusEOF) {
    parser_expect_token(parser,
                        MASK(TT_PROC) | MASK(TT_CONST) |
                        MASK(TT_USE) | MASK(TT_STRUCT) |
                        MASK(TT_STATIC) | MASK(TT_ENUM) |
                        MASK(TT_UNION),
                        "`proc`, `const`, `use`, `struct`, `static`, `enum` or `union`");

    switch (token.id) {
    case TT_PROC: {
      parser_parse_proc(parser);
    } break;

    case TT_CONST: {
      parser_peek_token(parser, &token);
      parser_expect_token(parser, MASK(TT_IDENT), "identifier");
      parser_expect_token(parser, MASK(TT_SET), "`=`");
      parser_parse_primary_expr(parser, (Str) {0}, 0, true);

      emit_const(&parser->ir->consts, token.lexeme, parser->last_const_value);
    } break;

    case TT_USE: {
      EModulePath module_path = {0};

      parser_peek_token(parser, &token);
      DA_APPEND(module_path, token.lexeme);
      parser_expect_token(parser, MASK(TT_IDENT) | MASK(TT_SUPER), "identifier or `super`");
      while (parser_peek_token(parser, &token) != TokenStatusEOF &&
             token.id == TT_COLONCOLON) {
        parser_next_token(parser, NULL);
        parser_peek_token(parser, &token);
        parser_expect_token(parser, MASK(TT_IDENT) | MASK(TT_SUPER), "identifier or `super`");
        DA_APPEND(module_path, token.lexeme);
      }

      EModuleImports imports = {0};

      if (parser_peek_token(parser, &token) != TokenStatusEOF &&
          token.id == TT_ARROW) {
        parser_next_token(parser, NULL);

        parser_peek_token(parser, &token);
        parser_expect_token(parser, MASK(TT_IDENT), "identifier");
        DA_APPEND(imports, token.lexeme);

        while (parser_peek_token(parser, &token) != TokenStatusEOF &&
             token.id == TT_COMMA) {
          parser_next_token(parser, NULL);
          parser_peek_token(parser, &token);
          parser_expect_token(parser, MASK(TT_IDENT), "identifier");
          DA_APPEND(imports, token.lexeme);
        }
      }

      emit_module_dep(&parser->ir->module_deps, module_path, imports);
    } break;

    case TT_STRUCT:
    case TT_UNION: {
      parser_parse_struct_or_union(parser, token.id == TT_UNION);
    } break;

    case TT_STATIC: {
      parser_peek_token(parser, &token);
      parser_expect_token(parser, MASK(TT_IDENT), "identifier");
      parser_expect_token(parser, MASK(TT_COLON), "`:`");
      parser_parse_type(parser);

      EStaticVar static_var = { token.lexeme, parser->last_type };
      DA_APPEND(parser->ir->static_vars, static_var);
    } break;

    case TT_ENUM: {
      parser_parse_enum(parser);
    } break;
    }
  }
}

bool parse(EIr *ir, Varss *varss, Arena *arena, Str code, Str file_path) {
  Parser parser = {
    ir,
    varss,
    {},
    {},
    lexer_create(code, arena),
    TokenStatusOk,
    {},
    {},
    file_path,
    0,
    NULL,
    false,
  };

  parser_next_token(&parser, NULL);
  parser_parse_program(&parser);

  lexer_destroy(&parser.lexer);

  return !parser.has_error;
}
