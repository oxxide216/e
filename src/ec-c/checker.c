// NOTE: no automatic `drop` calling for array elements yet

#include "checker.h"
#include "shl/shl-log.h"
#include "evm-encoder.h"
#include "utils.h"

#define CERROR(fmt)                     \
  PERROR(STR_FMT":%u:%u: ", fmt,        \
         STR_ARG(instr->loc.file_path), \
         instr->loc.row + 1,            \
         instr->loc.col + 1)

#define CERRORF(fmt, ...)               \
  PERROR(STR_FMT":%u:%u: ", fmt,        \
         STR_ARG(instr->loc.file_path), \
         instr->loc.row + 1,            \
         instr->loc.col + 1,            \
         __VA_ARGS__)

#define CERRORT(fmt)                   \
  PERROR(STR_FMT":%u:%u: ", fmt,       \
         STR_ARG(type->loc.file_path), \
         type->loc.row + 1,            \
         type->loc.col + 1)

#define CERRORFT(fmt, ...)             \
  PERROR(STR_FMT":%u:%u: ", fmt,       \
         STR_ARG(type->loc.file_path), \
         type->loc.row + 1,            \
         type->loc.col + 1,            \
         __VA_ARGS__)

#define CHECK_VAR(_index, _name, local_index, check_move)          \
  do {                                                             \
    if (_index == (u32) -1) {                                      \
      CERRORF("Variable "STR_FMT" was not defined before usage\n", \
              STR_ARG(_name));                                     \
      goto fail;                                                   \
    }                                                              \
    Var *var##local_index = varss->items[index].items + _index;    \
    if (check_move && var##local_index->moved) {                   \
      CERRORF("Trying to access variable "STR_FMT" after move\n",  \
              STR_ARG(var##local_index->name));                    \
      PINFO(STR_FMT":%u:%u: ", "Moved here\n",                     \
            STR_ARG(var##local_index->moved_loc.file_path),        \
            var##local_index->moved_loc.row + 1,                   \
            var##local_index->moved_loc.col + 1);                  \
      goto fail;                                                   \
    }                                                              \
  } while (0)

// TODO: "Moved here" hint like above
#define CHECK_MEMBER(type, member_index, member_name)              \
  do {                                                             \
    if ((type)->moved_members_len > member_index &&                \
        (type)->moved_members[member_index]) {                     \
      CERRORF("Trying to access member "STR_FMT" after move\n",    \
              STR_ARG(member_name));                               \
      goto fail;                                                   \
    }                                                              \
  } while (0)

#define FIELD_INDEX(_struct, field) \
  (field - _struct->fields.items)

typedef struct {
  u32 beginning;
  u32 from;
  u32 to;
} VarSubstitution;

typedef Da(VarSubstitution) VarSubstitutions;

static EType make_type_from_kind(ETypeKind kind) {
  return (EType) { kind, {}, {}, NULL, 0, false };
}

static char *get_bin_op_kind_cstr(EBinOpKind kind) {
  switch (kind) {
  case EBinOpKindAdd:    return "+";
  case EBinOpKindSub:    return "-";
  case EBinOpKindMul:    return "*";
  case EBinOpKindDiv:    return "/";
  case EBinOpKindRem:    return "%";
  case EBinOpKindAnd:    return "&";
  case EBinOpKindOr:     return "|";
  case EBinOpKindXor:    return "^";
  case EBinOpKindLShift: return "<<";
  case EBinOpKindRShift: return ">>";
  case EBinOpKindEq:     return "==";
  case EBinOpKindNe:     return "!=";
  case EBinOpKindLs:     return "<";
  case EBinOpKindLe:     return "<=";
  case EBinOpKindGt:     return ">";
  case EBinOpKindGe:     return ">=";
  }

  ERROR("Unreachable\n");
  return NULL;
}

static void fprintf_proc_signature(FILE *stream, Str name, ETypeRefs *arg_types) {
  fprintf(stream, STR_FMT"(", STR_ARG(name));
  for (u32 i = 0; i < arg_types->len; ++i) {
    Str arg_type_str = get_type_str(arg_types->items[i]);
    if (i > 0)
      fputs(", ", stream);
    fprintf(stream, STR_FMT, STR_ARG(arg_type_str));
    free_type_str(arg_type_str, arg_types->items[i]);
  }
  putc(')', stream);
}

static bool is_int(EType *type) {
  return type->kind >= ETypeKindS8 && type->kind <= ETypeKindU64;
}

static bool can_do_bin_op(EBinOpKind kind, EType *a, EType *b) {
  if (kind == EBinOpKindAdd || kind == EBinOpKindSub) {
    if ((is_int(a) && is_int(b) && a->kind == b->kind) ||
        (a->kind == ETypeKindPtr && (type_eq(a, b) || b->kind == ETypeKindU64)))
      return true;
  } if (kind == EBinOpKindAnd || kind == EBinOpKindOr || kind == EBinOpKindXor) {
    if ((is_int(a) && is_int(b) && a->kind == b->kind) ||
        (a->kind == ETypeKindBool && b->kind == ETypeKindBool))
      return true;
  } else {
    if ((is_int(a) && is_int(b) && a->kind == b->kind) ||
        (a->kind == ETypeKindPtr && type_eq(a, b)) ||
        (kind >= EBinOpKindEq && kind <= EBinOpKindGe &&
         a->kind == ETypeKindEnum && a->kind == b->kind &&
         a->_union == b->_union))
      return true;
  }
  return false;
}

static bool can_cast(EType *src, EType *dest) {
  return (is_int(src) && is_int(dest)) ||
         (is_int(src) && dest->kind == ETypeKindBool) ||
         (is_int(src) && dest->kind == ETypeKindPtr) ||
         (src->kind == ETypeKindBool && is_int(dest)) ||
         (src->kind == ETypeKindPtr && is_int(dest)) ||
         (src->kind == ETypeKindPtr && dest->kind == ETypeKindPtr) ||
         (src->kind == ETypeKindPtr && dest->kind == ETypeKindStr) ||
         (src->kind == ETypeKindStr && dest->kind == ETypeKindPtr) ||
         (src->kind == ETypeKindEnum && is_int(dest));
}

static bool can_autocast(EType *src, EType *dest) {
  return is_int(src) && is_int(dest);
}

static void substitute_var_uses_with_its_src(EProc *proc, VarSubstitution *var_subst) {
  u32 var_index = var_subst->from;
  u32 src_index = var_subst->to;

  for (u32 i = var_subst->beginning; i < proc->instrs.len; ++i) {
    EInstr *instr = proc->instrs.items + i;

    switch (instr->kind) {
    case EInstrKindAlloc: break;

    case EInstrKindStore: {
      if (instr->as.store.index == var_index)
        return;
    } break;

    case EInstrKindCopy: {
      if (instr->as.copy.src_index == var_index)
        instr->as.copy.src_index = src_index;
      if (instr->as.copy.dest_index == var_index)
        return;
    } break;

    case EInstrKindBinOp: {
      if (instr->as.bin_op.src0_index == var_index)
        instr->as.bin_op.src0_index = src_index;
      if (instr->as.bin_op.src1_index == var_index)
        instr->as.bin_op.src1_index = src_index;
      if (instr->as.bin_op.dest_index == var_index)
        return;
    } break;

    case EInstrKindCall: {
      for (u32 j = 0; j < instr->as.call.arg_indices.len; ++j)
        if (instr->as.call.arg_indices.items[j] == var_index)
          instr->as.call.arg_indices.items[j] = src_index;
    } break;

    case EInstrKindCallAssign: {
      for (u32 j = 0; j < instr->as.call_assign.arg_indices.len; ++j)
        if (instr->as.call_assign.arg_indices.items[j] == var_index)
          instr->as.call_assign.arg_indices.items[j] = src_index;
      if (instr->as.call_assign.dest_index == var_index)
        return;
    } break;

    case EInstrKindRet: break;

    case EInstrKindRetVal: {
      if (instr->as.ret_val.index == var_index)
        instr->as.ret_val.index = src_index;
    } break;

    case EInstrKindJump: break;

    case EInstrKindJumpIf: {
      if (instr->as.jump_if.cond_index == var_index)
        instr->as.jump_if.cond_index = src_index;
    } break;

    case EInstrKindJumpIfNot: {
      if (instr->as.jump_if_not.cond_index == var_index)
        instr->as.jump_if_not.cond_index = src_index;
    } break;

    case EInstrKindRef: {
      if (instr->as.ref.src_index == var_index)
        instr->as.ref.src_index = src_index;
      if (instr->as.ref.dest_index == var_index)
        return;
    } break;

    case EInstrKindCopyToRef: {
      if (instr->as.copy_to_ref.dest_index == var_index)
        instr->as.copy_to_ref.dest_index = src_index;
      if (instr->as.copy_to_ref.dest_offset_index == var_index)
        instr->as.copy_to_ref.dest_offset_index = src_index;
      if (instr->as.copy_to_ref.src_index == var_index)
        instr->as.copy_to_ref.src_index = src_index;
    } break;

    case EInstrKindCopyFromRef: {
      if (instr->as.copy_from_ref.src_index == var_index)
        instr->as.copy_from_ref.src_index = src_index;
      if (instr->as.copy_from_ref.src_offset_index == var_index)
        instr->as.copy_from_ref.src_offset_index = src_index;
      if (instr->as.copy_from_ref.dest_index == var_index)
        return;
    } break;

    case EInstrKindStoreNull: {
      if (instr->as.store_null.index == var_index)
        return;
    } break;

    case EInstrKindInlineAsm: {
      for (u32 j = 0; j < instr->as.inline_asm.segments.len; ++j)
        if (instr->as.inline_asm.segments.items[j].kind == EAsmSegmentKindVar &&
            instr->as.inline_asm.segments.items[j].value_index == var_index)
          instr->as.inline_asm.segments.items[j].value_index = src_index;
    } break;

    case EInstrKindStoreStr: {
      if (instr->as.store_str.index == var_index)
        return;
    } break;

    case EInstrKindCast: {
      if (instr->as.cast.src_index == var_index)
        instr->as.cast.src_index = src_index;
      if (instr->as.cast.dest_index == var_index)
        return;
    } break;

    case EInstrKindLenOf: {
      if (instr->as.len_of.src_index == var_index)
        instr->as.len_of.src_index = src_index;
      if (instr->as.len_of.dest_index == var_index)
        return;
    } break;

    case EInstrKindCopyToField: {
      if (instr->as.copy_to_field.dest_index == var_index)
        instr->as.copy_to_field.dest_index = src_index;
      if (instr->as.copy_to_field.src_index == var_index)
        instr->as.copy_to_field.src_index = src_index;
    } break;

    case EInstrKindCopyFromField: {
      if (instr->as.copy_from_field.src_index == var_index)
        instr->as.copy_from_field.src_index = src_index;
      if (instr->as.copy_from_field.dest_index == var_index)
        return;
    } break;

    case EInstrKindTuple: {
      for (u32 j = 0; j < instr->as.tuple.field_indices.len; ++j)
        if (instr->as.tuple.field_indices.items[j] == var_index)
          instr->as.tuple.field_indices.items[j] = src_index;
      if (instr->as.tuple.dest_index == var_index)
        return;
    } break;

    case EInstrKindCopyToOffset: {
      if (instr->as.copy_to_offset.dest_index == var_index)
        instr->as.copy_to_offset.dest_index = src_index;
      if (instr->as.copy_to_offset.src_index == var_index)
        instr->as.copy_to_offset.src_index = src_index;
    } break;

    case EInstrKindCopyFromOffset: {
      if (instr->as.copy_from_offset.src_index == var_index)
        instr->as.copy_from_offset.src_index = src_index;
      if (instr->as.copy_from_offset.dest_index == var_index)
        return;
    } break;

    case EInstrKindSizeOf: {
      if (instr->as.size_of.dest_index == var_index)
        return;
    } break;

    case EInstrKindStaticRef: {
      if (instr->as.static_ref.dest_index == var_index)
        return;
    } break;

    case EInstrKindCopyToStatic: {
      if (instr->as.copy_to_static.dest_index == var_index)
        instr->as.copy_to_static.dest_index = src_index;
      if (instr->as.copy_to_static.src_index == var_index)
        instr->as.copy_to_static.src_index = src_index;
    } break;

    case EInstrKindCopyFromStatic: {
      if (instr->as.copy_from_static.src_index == var_index)
        instr->as.copy_from_static.src_index = src_index;
      if (instr->as.copy_from_static.dest_index == var_index)
        return;
    } break;

    case EInstrKindNot: {
      if (instr->as.not.src_index == var_index)
        instr->as.not.src_index = src_index;
      if (instr->as.not.dest_index == var_index)
        return;
    } break;
    }
  }
}

static bool tuple_type_matches(EType *type, ETypes *field_types) {
  if (type->tuple_types.len != field_types->len)
    return false;

  for (u32 i = 0; i < field_types->len; ++i)
    if (!type_eq(type->tuple_types.items + i, field_types->items + i))
      return false;

  return true;
}

static void fprint_tuple_type(FILE *stream, ETypes *field_types) {
  fputc('(', stream);
  for (u32 i = 0; i < field_types->len; ++i) {
    Str field_type_str = get_type_str(field_types->items + i);
    if (i > 0)
      fputs(", ", stream);
    fprintf(stream, STR_FMT, STR_ARG(field_type_str));
    free_type_str(field_type_str, field_types->items + i);
  }
  fputc(')', stream);
}

static void set_member_moved(EType *type, u32 index, bool value) {
  if (type->moved_members_len < index + 1) {
    type->moved_members = realloc(type->moved_members, index + 1);
    memset(type->moved_members, 0, index + 1 - type->moved_members_len);
    type->moved_members_len = index + 1;
  }

  type->moved_members[index] = value;
}

static void generate_drop_for_struct(EIr *ir, Varss *varss,
                                     EStruct *_struct,
                                     bool has_drop) {
  Vars vars = {0};

  EType *struct_type = malloc(sizeof(*struct_type));
  *struct_type = (EType) {
    ETypeKindStruct,
    { .name = _struct->name },
    {},
    NULL,
    0,
    false,
  };
  check_struct_existence(ir, struct_type, NULL, NULL);
  EType arg_type = {
    ETypeKindPtr,
    { .ptr_target = struct_type },
    {},
    NULL,
    0,
    false,
  };

  Var var = {
    {},
    arg_type,
    false,
    {},
    0,
    false,
    false,
    false,
  };
  DA_APPEND(vars, var);

  EArgs args = {0};
  EArg arg = {
    STR_LIT("self"),
    type_clone(&arg_type),
  };
  DA_APPEND(args, arg);

  EInstrs instrs = {0};

  for (u32 j = _struct->fields.len; j > 0; --j) {
    EType arg_type = {
      ETypeKindPtr,
      { .ptr_target = &_struct->fields.items[j - 1].type },
      {},
      NULL,
      0,
      false,
    };
    EType *arg_type_ptr = &arg_type;
    ETypeRefs arg_types = { &arg_type_ptr, 1, 1 };
    EIr *drop_ir = ir;
    EProc *drop = get_proc(ir, STR_LIT("drop"), &arg_types, true, false, &drop_ir, NULL);
    if (drop) {
      EInstr alloc = {
        EInstrKindAlloc,
        { .alloc = { {}, vars.len } },
        {},
      };
      DA_APPEND(instrs, alloc);

      EInstr copy_from_field = {
        EInstrKindCopyFromField,
        {
          .copy_from_field = {
            {},
            vars.len,
            {},
            0,
            _struct->fields.items[j - 1].name,
            true,
            true,
          },
        },
        {},
      };
      DA_APPEND(instrs, copy_from_field);

      Indices arg_indices = {0};
      DA_APPEND(arg_indices, vars.len);

      EInstr call = {
        EInstrKindCall,
        {
          .call = {
            STR_LIT("drop"),
            drop_ir,
            drop - drop_ir->procs.items,
            {},
            arg_indices,
          },
        },
        {},
      };
      DA_APPEND(instrs, call);

      Var var = {
        {},
        { ETypeKindUnit },
        false,
        {},
        0,
        false,
        false,
        false,
      };
      DA_APPEND(vars, var);
    }
  }

  EProc proc = {
    has_drop ? STR_LIT("?drop") : STR_LIT("drop"),
    {},
    args,
    { ETypeKindUnit },
    instrs,
    {},
  };
  DA_APPEND(ir->procs, proc);

  DA_APPEND(*varss, vars);
}

static bool generate_drops_for_structs(EIr *ir, Varss *varss,
                                       u8 *amounts_of_drops_for_structs) {
  bool result = false;

  for (u32 i = 0; i < ir->structs.len; ++i) {
    EStruct *_struct = ir->structs.items + i;

    u8 droppable_fields_len = 0;

    for (u32 j = 0; j < _struct->fields.len; ++j) {
      EType arg_type = {
        ETypeKindPtr,
        { .ptr_target = &_struct->fields.items[j].type },
        {},
        NULL,
        0,
        false,
      };
      EType *arg_type_ptr = &arg_type;
      ETypeRefs arg_types = { &arg_type_ptr, 1, 1 };
      if (get_proc(ir, STR_LIT("drop"), &arg_types, true, false, NULL, NULL))
        ++droppable_fields_len;
    }

    if (droppable_fields_len == 0 ||
        droppable_fields_len == amounts_of_drops_for_structs[i])
      continue;

    result = true;

    EType target_type = {
      ETypeKindStruct,
      { .name = _struct->name },
      {},
      NULL,
      0,
      false,
    };
    check_struct_existence(ir, &target_type, NULL, NULL);
    EType arg_type = {
      ETypeKindPtr,
      { .ptr_target = &target_type },
      {},
      NULL,
      0,
      false,
    };
    EType *arg_type_ptr = &arg_type;
    ETypeRefs arg_types = { &arg_type_ptr, 1, 1 };
    EProc *existing_drop = get_proc(ir, STR_LIT("drop"), &arg_types,
                                    true, false, NULL, NULL);

    if (existing_drop) {
      if (amounts_of_drops_for_structs[i] == 0) {
        Indices arg_indices = {0};
        DA_APPEND(arg_indices, 0);

        EInstr instr = {
          EInstrKindCall,
          {
            .call = {
              STR_LIT("?drop"),
              ir,
              ir->procs.len,
              {},
              arg_indices,
            },
          },
          {},
        };
        DA_APPEND(existing_drop->instrs, instr);
      } else {
        EProc *generated_drop = get_proc(ir, STR_LIT("?drop"), &arg_types,
                                         true, false, NULL, NULL);
        if (generated_drop)
          proc_destroy(ir, varss, generated_drop);
        else
          proc_destroy(ir, varss, existing_drop);
      }
    }

    generate_drop_for_struct(ir, varss, _struct, existing_drop != NULL);

    amounts_of_drops_for_structs[i] = droppable_fields_len;
  }

  return result;
}

static void generate_drop_for_tuple(EIr *ir, Varss *varss, EType *type) {
  Vars vars = {0};

  EType *tuple_type = malloc(sizeof(*tuple_type));
  *tuple_type = type_clone(type);
  EType arg_type = {
    ETypeKindPtr,
    { .ptr_target = tuple_type },
    {},
    NULL,
    0,
    false,
  };

  Var var = {
    {},
    arg_type,
    false,
    {},
    0,
    false,
    false,
    false,
  };
  DA_APPEND(vars, var);

  EArgs args = {0};
  EArg arg = {
    STR_LIT("self"),
    type_clone(&arg_type),
  };
  DA_APPEND(args, arg);

  EInstrs instrs = {0};

  for (u32 i = type->tuple_types.len; i > 0; --i) {
    EType arg_type = {
      ETypeKindPtr,
      { .ptr_target = type->tuple_types.items + i - 1 },
      {},
      NULL,
      0,
      false,
    };
    EType *arg_type_ptr = &arg_type;
    ETypeRefs arg_types = { &arg_type_ptr, 1, 1 };
    if (get_proc(ir, STR_LIT("drop"), &arg_types, true, false, NULL, NULL)) {
      EInstr alloc = {
        EInstrKindAlloc,
        { .alloc = { {}, vars.len } },
        {},
      };
      DA_APPEND(instrs, alloc);

      EInstr copy_from_offset = {
        EInstrKindCopyFromOffset,
        {
          .copy_from_offset = {
            {},
            vars.len,
            {},
            0,
            i - 1,
            true,
            true,
          },
        },
        {},
      };
      DA_APPEND(instrs, copy_from_offset);

      Indices arg_indices = {0};
      DA_APPEND(arg_indices, vars.len);

      EInstr call = {
        EInstrKindCall,
        {
          .call = {
            STR_LIT("drop"),
            ir,
            ir->procs.len,
            {},
            arg_indices,
          },
        },
        {},
      };
      DA_APPEND(instrs, call);

      EType _type = {
        ETypeKindPtr,
        {
          .ptr_target = type->tuple_types.items + i - 1,
        },
        {},
        NULL,
        0,
        false,
      };

      Var var = {
        {},
        type_clone(&_type),
        false,
        {},
        0,
        false,
        false,
        false,
      };
      DA_APPEND(vars, var);
    }
  }

  EProc proc = {
    STR_LIT("drop"),
    {},
    args,
    { ETypeKindUnit },
    instrs,
    {},
  };
  DA_APPEND(ir->procs, proc);

  DA_APPEND(*varss, vars);
}

static bool generate_drops_for_tuples(EIr *ir, Varss *varss,
                                      u8 *amounts_of_drops_for_tuples,
                                      u32 proc_index) {
  bool result = false;

  for (u32 i = 0; i < varss->items[proc_index].len; ++i) {
    Var *var = varss->items[proc_index].items + i;

    if (var->type.kind != ETypeKindTuple)
      continue;

    u8 droppable_fields_len = 0;

    for (u32 j = 0; j < var->type.tuple_types.len; ++j) {
      EType arg_type = {
        ETypeKindPtr,
        { .ptr_target = var->type.tuple_types.items + j },
        {},
        NULL,
        0,
        false,
      };
      EType *arg_type_ptr = &arg_type;
      ETypeRefs arg_types = { &arg_type_ptr, 1, 1 };
      if (get_proc(ir, STR_LIT("drop"), &arg_types, true, false, NULL, NULL))
        ++droppable_fields_len;
    }

    if (droppable_fields_len == 0)
      continue;

    EType arg_type = {
      ETypeKindPtr,
      { .ptr_target = &var->type },
      {},
      NULL,
      0,
      false,
    };
    EType *arg_type_ptr = &arg_type;
    ETypeRefs arg_types = { &arg_type_ptr, 1, 1 };
    EProc *existing_drop = get_proc(ir, STR_LIT("drop"), &arg_types,
                                    true, false, NULL, NULL);
    if (existing_drop) {
      if (droppable_fields_len == amounts_of_drops_for_tuples[i])
        continue;
      else
        proc_destroy(ir, varss, existing_drop);
    }

    result = true;

    generate_drop_for_tuple(ir, varss, &var->type);

    amounts_of_drops_for_tuples[i] = droppable_fields_len;
  }

  return result;
}

static bool tuple_type_contains_unit(EType *type) {
  if (type->kind != ETypeKindTuple)
    return type->kind == ETypeKindUnit;

  for (u32 i = 0; i < type->tuple_types.len; ++i)
    if (tuple_type_contains_unit(type->tuple_types.items + i))
      return true;

  return false;
}

static bool str_eq_str_with_path(Str a, Str b, EModulePath *b_path) {
  for (u32 i = 0; i < b_path->len; ++i) {
    u32 index = str_find(a, STR_LIT("::"));
    if (index == (u32) -1)
      return false;
    if (!str_eq(STR(a.ptr, index), b_path->items[i]))
      return false;
    a.ptr += index + 2;
    a.len -= index + 2;
  }

  return str_eq(a, b);
}

static void push_const(EConst *_const, Vars *vars, EInstrs *instrs,
                       EData *data, EModulePath *path, Arena *arena,
                       u32 *var_index, u32 *check_offset) {
  u32 len = _const->name.len;
  for (u32 i = 0; i < path->len; ++i)
    len += path->items[i].len + 2;

  char *name = arena_alloc(arena, len);

  u32 offset = 0;
  for (u32 i = 0; i < path->len; ++i) {
    memcpy(name + offset, path->items[i].ptr, path->items[i].len);
    offset += path->items[i].len;
    name[offset++] = ':';
    name[offset++] = ':';
  }
  memcpy(name + offset, _const->name.ptr, _const->name.len);

  if (_const->value.type.kind == ETypeKindStruct ||
      _const->value.type.kind == ETypeKindArray ||
      _const->value.type.kind == ETypeKindTuple) {
    EDataEntry entry;
    entry.data = value_to_bytes(&_const->value, &entry.len);
    DA_APPEND(*data, entry);

    Var var0 = {
      {},
      {
        ETypeKindPtr,
        { .ptr_target = malloc(sizeof(EType)) },
        {},
        NULL,
        0,
        false,
      },
      false,
      {},
      0,
      false,
      false,
      false,
    };
    *var0.type.ptr_target = type_clone(&_const->value.type);
    DA_APPEND(*vars, var0);

    *var_index = vars->len;

    Var var1 = {
      STR(name, len),
      type_clone(&_const->value.type),
      false,
      {},
      0,
      false,
      false,
      true,
    };
    DA_APPEND(*vars, var1);

    EInstr alloc0 = {
      EInstrKindAlloc,
      {
        .alloc = {
          var0.name,
          vars->len - 2,
        },
      },
      {},
    };
    insert_instr(instrs, 0, alloc0);
    ++*check_offset;

    EInstr alloc1 = {
      EInstrKindAlloc,
      {
        .alloc = {
          var1.name,
          vars->len - 1,
        },
      },
      {},
    };
    insert_instr(instrs, 1, alloc1);
    ++*check_offset;

    EInstr store_str = {
      EInstrKindStoreStr,
      {
        .store_str = {
          var0.name,
          vars->len - 2,
          data->len - 1,
        },
      },
      {},
    };
    insert_instr(instrs, 2, store_str);
    ++*check_offset;

    EInstr copy_from_ref = {
      EInstrKindCopyFromRef,
      {
        .copy_from_ref = {
          var1.name,
          vars->len - 1,
          {},
          vars->len - 2,
          false,
          {},
          (u32) -1,
          false,
          false,
        },
      },
      {},
    };
    insert_instr(instrs, 3, copy_from_ref);
    ++*check_offset;
  } else {
    *var_index = vars->len;

    Var var = {
      STR(name, len),
      type_clone(&_const->value.type),
      false,
      {},
      0,
      false,
      false,
      false,
    };
    DA_APPEND(*vars, var);

    EInstr alloc = {
      EInstrKindAlloc,
      {
        .alloc = {
          var.name,
          vars->len - 1,
        },
      },
      {},
    };
    insert_instr(instrs, 0, alloc);
    ++*check_offset;

    EInstr store = {
      EInstrKindStore,
      {
        .store = {
          var.name,
          vars->len - 1,
          _const->value,
        },
      },
      {},
    };
    insert_instr(instrs, 1, store);
    ++*check_offset;
  }
}

static void find_and_push_const(EIr *ir, Vars *vars, EInstrs *instrs,
                                EModulePath *path, Arena *arena,
                                Str name, u32 *var_index, u32 *check_offset) {
  for (u32 i = 0; i < ir->consts.len; ++i) {
    if (str_eq_str_with_path(name, ir->consts.items[i].name, path)) {
      push_const(ir->consts.items + i, vars, instrs, &ir->data,
                 path, arena, var_index, check_offset);
      return;
    }
  }

  for (u32 i = 0; i < ir->module_deps.len; ++i) {
    EModuleDep *dep = ir->module_deps.items + i;

    DA_APPEND(*path, dep->path.items[dep->path.len - 1]);
    find_and_push_const(dep->ir, vars, instrs, path,
                        arena, name, var_index, check_offset);
    --path->len;

    for (u32 j = 0; j < dep->imports.len; ++j) {
      if (str_eq(dep->imports.items[j], name)) {
        find_and_push_const(dep->ir, vars, instrs, path,
                            arena, name, var_index, check_offset);
        break;
      }
    }
  }
}

static void collect_consts(EIr *ir, EInstrs *instrs,
                           Vars *vars, Arena *arena,
                           u32 *check_offset) {
  EModulePath path = {0};
  u32 prev_vars_len = vars->len;

  for (u32 i = 0; i < instrs->len; ++i) {
    EInstr *instr = instrs->items + i;

    if (instr->kind == EInstrKindCopy) {
      if (instr->as.copy.src_index == (u32) -1) {
        for (u32 j = prev_vars_len; j < vars->len; ++j) {
          if (str_eq(vars->items[j].name, instr->as.copy.src_name)) {
            instr->as.copy.src_index = j;
            break;
          }
        }

        if (instr->as.copy.src_index == (u32) -1) {
          path.len = 0;
          find_and_push_const(ir, vars, instrs, &path, arena,
                              instr->as.copy.src_name,
                              &instr->as.copy.src_index,
                              check_offset);
        }
      }
    }
  }

  if (path.items)
    free(path.items);
}

static bool patch_statics(EIr *ir, EInstrs *instrs, Vars *vars) {
  for (u32 i = 0; i < instrs->len; ++i) {
    EInstr *instr = instrs->items + i;

    if (instr->kind == EInstrKindCopy) {
      if (instr->as.copy.dest_index == (u32) -1) {
        EStaticVar *static_var = get_static_var(ir, instr->as.copy.dest_name);
        if (static_var) {
          EInstr alloc = {
            EInstrKindAlloc,
            {
              .alloc = {
                {},
                vars->len,
              },
            },
            {},
          };
          EInstr static_ref = {
            EInstrKindStaticRef,
            {
              .static_ref = {
                vars->len,
                static_var->name,
                static_var - ir->static_vars.items,
              },
            },
            {},
          };
          EInstr copy_to_static = {
            EInstrKindCopyToStatic,
            {
              .copy_to_static = {
                vars->len,
                instr->as.copy.src_index,
              },
            },
            {},
          };

          *instr = alloc;
          ++i;
          insert_instr(instrs, i, static_ref);
          ++i;
          insert_instr(instrs, i, copy_to_static);

          Var var = {
            static_var->name,
            {
              ETypeKindPtr,
              {
                .ptr_target = malloc(sizeof(EType)),
              },
              {},
              NULL,
              0,
              false,
            },
            false,
            {},
            0,
            false,
            false,
            false,
          };
          *var.type.ptr_target = type_clone(&static_var->type);
          DA_APPEND(*vars, var);
        }
      } else if (instr->as.copy.src_index == (u32) -1) {
        EStaticVar *static_var = get_static_var(ir, instr->as.copy.src_name);
        if (static_var) {
          // TODO: fix this. Probably by introducing AST
          CERROR("Directly taking value of a static variable is not supported yet. Try taking a reference and then dereference it. This is temporary\n");
          return false;
        }
      }
    } else if (instr->kind == EInstrKindRef) {
      if (instr->as.ref.src_index == (u32) -1) {
        EStaticVar *static_var = get_static_var(ir, instr->as.ref.src_name);
        if (static_var) {
          EInstr static_ref = {
            EInstrKindStaticRef,
            {
              .static_ref = {
                instr->as.ref.dest_index,
                static_var->name,
                static_var - ir->static_vars.items,
              },
            },
            {},
          };

          *instr = static_ref;
        }
      }
    }
  }

  return true;
}

static bool is_movable(EIr *ir, EType *type) {
  EType arg_type = {
    ETypeKindPtr,
    { .ptr_target = type },
    {},
    NULL,
    0,
    false,
  };
  EType *arg_type_ptr = &arg_type;
  ETypeRefs arg_types = { &arg_type_ptr, 1, 1 };
  return get_proc(ir, STR_LIT("drop"), &arg_types, true, false, NULL, NULL) != NULL;
}

static bool check_proc(EIr *ir, EIr *caller_ir, Varss *varss, Arena *arena,
                       VarSubstitutions *var_substs, u32 index,
                       u8 *amounts_of_drops_for_structs);

static EProc *handle_generic_callee(EIr *caller_ir, EIr *callee_ir,
                                    Varss *varss, Arena *arena,
                                    EProc *callee, ETypes *generics,
                                    u8 *amounts_of_drops_for_structs) {
  EType *args = alloca(callee->args.len * sizeof(*args));
  for (u32 i = 0; i < callee->args.len; ++i) {
    if (type_contains_generics(&callee->args.items[i].type)) {
      args[i] = type_replace_generics(&callee->args.items[i].type,
                                      &callee->generics, generics);
      check_struct_existence(caller_ir, args + i, &callee->generics, generics);
    } else {
      args[i] = type_clone(&callee->args.items[i].type);
    }
  }

  EType new_return_type;
  bool cloned_new_return_type =
    type_contains_generics(&callee->return_type);
  if (cloned_new_return_type) {
    new_return_type =
      type_replace_generics(&callee->return_type,
                            &callee->generics, generics);
    check_struct_existence2(callee_ir, caller_ir, &new_return_type,
                            &callee->generics, generics);
  } else {
    new_return_type = callee->return_type;
  }

  EProc *existing = NULL;

  for (u32 i = 0; i < callee_ir->procs.len; ++i) {
    EProc *_proc = callee_ir->procs.items + i;

    if (_proc == callee ||
        !str_eq(_proc->name, callee->name) ||
        _proc->args.len != callee->args.len ||
        !type_eq(&_proc->return_type, &new_return_type))
      continue;

    bool all = true;

    for (u32 j = 0; j < _proc->args.len; ++j) {
      if (!type_eq(&_proc->args.items[j].type, args + j)) {
        all = false;
        break;
      }
    }

    if (all) {
      existing = _proc;
      break;
    }
  }

  if (existing) {
    if (cloned_new_return_type)
      type_free(&new_return_type);
    return existing;
  }

  EProc result;
  Vars vars;
  proc_clone(callee_ir, varss, callee, &result, &vars);
  result.generics.len = 0;

  for (u32 i = 0; i < callee->args.len; ++i) {
    if (type_contains_generics(&callee->args.items[i].type)) {
      result.args.items[i].type =
        type_replace_generics(&callee->args.items[i].type,
                              &callee->generics, generics);
      check_struct_existence2(callee_ir, caller_ir, &result.args.items[i].type,
                              &callee->generics, generics);
    }
  }

  if (cloned_new_return_type) {
    type_free(&result.return_type);
    result.return_type = new_return_type;
  }

  for (u32 i = 0; i < vars.len; ++i) {
    if (type_contains_generics(&vars.items[i].type)) {
      EType type =
        type_replace_generics(&vars.items[i].type,
                              &callee->generics, generics);
      type_free(&vars.items[i].type);
      vars.items[i].type = type;
      check_struct_existence2(callee_ir, caller_ir, &vars.items[i].type,
                              &callee->generics, generics);
    }
  }

  for (u32 i = 0; i < result.instrs.len; ++i) {
    if (result.instrs.items[i].kind == EInstrKindCast &&
        type_contains_generics(&result.instrs.items[i].as.cast.dest_type)) {
      type_free(&result.instrs.items[i].as.cast.dest_type);
      result.instrs.items[i].as.cast.dest_type =
        type_replace_generics(&callee->instrs.items[i].as.cast.dest_type,
                              &callee->generics, generics);
      check_struct_existence(caller_ir, &result.instrs.items[i].as.cast.dest_type,
                             &callee->generics, generics);
    } else if (result.instrs.items[i].kind == EInstrKindSizeOf &&
               type_contains_generics(&result.instrs.items[i].as.size_of.type)) {
      type_free(&result.instrs.items[i].as.size_of.type);
      result.instrs.items[i].as.size_of.type =
        type_replace_generics(&callee->instrs.items[i].as.size_of.type,
                              &callee->generics, generics);
      check_struct_existence2(callee_ir, caller_ir, &result.instrs.items[i].as.size_of.type,
                              &callee->generics, generics);
    }
  }

  DA_APPEND(callee_ir->procs, result);
  DA_APPEND(*varss, vars);

  VarSubstitutions var_substs = {0};
  if (!check_proc(callee_ir, caller_ir, varss, arena, &var_substs,
                  callee_ir->procs.len - 1, amounts_of_drops_for_structs)) {
    if (var_substs.items)
      free(var_substs.items);
    return NULL;
  }

  if (var_substs.items)
    free(var_substs.items);

  return callee_ir->procs.items + callee_ir->procs.len - 1;
}

static void try_autocast(EInstrs *instrs, Vars *vars, u32 *instr_index,
                         EInstr **instr, u32 *var_index, EType *desired_type) {
  if (!vars->items[*var_index].can_be_autocasted ||
      type_eq(&vars->items[*var_index].type, desired_type) ||
      !can_autocast(&vars->items[*var_index].type, desired_type))
    return;

  EInstr new_instr0 = {
      EInstrKindAlloc,
      {
        .alloc = {
          {},
          vars->len,
        },
      },
    {},
  };
  EInstr new_instr1 = {
      EInstrKindCast,
      {
        .cast = {
          {},
          vars->len,
          type_clone(desired_type),
          {},
          *var_index,
        },
      },
    {},
  };

  Var new_var = {
    {},
    type_clone(desired_type),
    false,
    {},
    0,
    false,
    false,
    false,
  };

  *var_index = vars->len;

  insert_instr(instrs, *instr_index, new_instr1);
  insert_instr(instrs, *instr_index, new_instr0);
  DA_APPEND(*vars, new_var);

  *instr_index += 2;
  *instr = instrs->items + *instr_index;
}

static bool check_proc(EIr *ir, EIr *caller_ir, Varss *varss, Arena *arena,
                       VarSubstitutions *var_substs, u32 index,
                       u8 *amounts_of_drops_for_structs) {
  EProc *proc = ir->procs.items + index;
  u32 check_offset = 0;

  collect_consts(ir, &proc->instrs, varss->items + index, arena, &check_offset);
  if (!patch_statics(ir, &proc->instrs, varss->items + index))
    goto fail;

  for (u32 i = 0; i < varss->items[index].len; ++i)
    if (!check_struct_existence2(ir, caller_ir, &varss->items[index].items[i].type, NULL, NULL))
      goto fail;

  for (u32 i = check_offset; i < proc->instrs.len; ++i) {
    EInstr *instr = proc->instrs.items + i;

    if (instr->kind == EInstrKindCopy &&
        !instr->as.copy.is_explicit &&
        instr->as.copy.src_index < varss->items[index].len) {
      Var *src = varss->items[index].items + instr->as.copy.src_index;
      if (is_movable(ir, &src->type) || src->referred_to) {
        VarSubstitution var_subst = {
          i,
          instr->as.copy.dest_index,
          instr->as.copy.src_index,
        };
        DA_APPEND(*var_substs, var_subst);
        remove_instr(&proc->instrs, i);
        --i;
      }
    }
  }

  for (u32 i = 0; i < var_substs->len; ++i)
    substitute_var_uses_with_its_src(proc, var_substs->items + i);
  var_substs->len = 0;

  u8 *amounts_of_drops_for_tuples = alloca(varss->items[index].len * 2);
  memset(amounts_of_drops_for_tuples, 0, varss->items[index].len * 2);

  for (u32 i = check_offset; i < proc->instrs.len; ++i) {
    proc = ir->procs.items + index;

    EInstr *instr = proc->instrs.items + i;

    switch (instr->kind) {
    case EInstrKindAlloc: {
      Var *dest = varss->items[index].items + instr->as.alloc.index;

      if (dest->type.kind == ETypeKindStruct) {
        EStruct *_struct = dest->type._struct;
        if (!_struct) {
          CERRORF("Structure "STR_FMT" was not defined\n",
                  STR_ARG(dest->type.name));
          goto fail;
        }

        if (dest->type.generics.len != _struct->generics.len) {
          CERRORF("Invalid amount of generic arguments for "STR_FMT": %u/%u\n",
                  STR_ARG(dest->type.name),
                  dest->type.generics.len,
                  _struct->generics.len);
          goto fail;
        }

        if (dest->type.generics.len > 0) {
          for (u32 k = 0; k < _struct->fields.len; ++k)
            if (!check_struct_existence2(ir, caller_ir, &_struct->fields.items[k].type,
                                         &_struct->generics, &dest->type.generics))
              goto fail;
        }
      }
    } break;

    case EInstrKindStore: {
      CHECK_VAR(instr->as.store.index, instr->as.store.name, 0, false);

      Var *var = varss->items[index].items + instr->as.store.index;
      var->moved = false;
      if (var->name.len == 0)
        var->can_be_autocasted = true;
      EType *value_type = &instr->as.store.value.type;
      if (var->type.kind == ETypeKindUnit) {
        var->type = type_clone(value_type);
      } else if (!type_eq(value_type, &var->type) &&
                 !can_autocast(value_type, &var->type)) {
        Str value_type_str = get_type_str(value_type);
        Str var_type_str = get_type_str(&var->type);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(value_type_str), STR_ARG(var_type_str));
        free_type_str(value_type_str, value_type);
        free_type_str(var_type_str, &var->type);
        goto fail;
      }
    } break;

    case EInstrKindCopy: {
      CHECK_VAR(instr->as.copy.dest_index, instr->as.copy.dest_name, 0, false);
      CHECK_VAR(instr->as.copy.src_index, instr->as.copy.src_name, 1, true);

      Var *dest = varss->items[index].items + instr->as.copy.dest_index;
      dest->moved = false;

      try_autocast(&proc->instrs, varss->items + index, &i,
                   &instr, &instr->as.copy.src_index, &dest->type);

      dest = varss->items[index].items + instr->as.copy.dest_index;

      Var *src = varss->items[index].items + instr->as.copy.src_index;
      if (src->can_be_autocasted && dest->name.len == 0)
        dest->can_be_autocasted = true;
      if (dest->type.kind == ETypeKindUnit) {
        dest->type = type_clone(&src->type);
      } else if (!type_eq(&src->type, &dest->type)) {
        Str src_type_str = get_type_str(&src->type);
        Str dest_type_str = get_type_str(&dest->type);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(src_type_str), STR_ARG(dest_type_str));
        free_type_str(src_type_str, &src->type);
        free_type_str(dest_type_str, &dest->type);
        goto fail;
      }

      if (instr->as.copy.is_explicit &&
          is_movable(ir, &src->type)) {
        src->moved = true;
        src->moved_loc = instr->loc;
      }
    } break;

    case EInstrKindBinOp: {
      CHECK_VAR(instr->as.bin_op.dest_index, instr->as.bin_op.dest_name, 0, false);
      CHECK_VAR(instr->as.bin_op.src0_index, instr->as.bin_op.src0_name, 1, true);
      CHECK_VAR(instr->as.bin_op.src1_index, instr->as.bin_op.src1_name, 2, true);

      Var *dest = varss->items[index].items + instr->as.bin_op.dest_index;
      dest->moved = false;
      Var *src0 = varss->items[index].items + instr->as.bin_op.src0_index;

      if (src0->type.kind != ETypeKindPtr)
        try_autocast(&proc->instrs, varss->items + index, &i,
                     &instr, &instr->as.bin_op.src1_index, &src0->type);

      dest = varss->items[index].items + instr->as.bin_op.dest_index;
      src0 = varss->items[index].items + instr->as.bin_op.src0_index;

      Var *src1 = varss->items[index].items + instr->as.bin_op.src1_index;

      if (!can_do_bin_op(instr->as.bin_op.kind, &src0->type, &src1->type)) {
        Str src0_type_str = get_type_str(&src0->type);
        Str src1_type_str = get_type_str(&src1->type);
        char *bin_op_cstr = get_bin_op_kind_cstr(instr->as.bin_op.kind);
        CERRORF("Cannot perform "STR_FMT" %s "STR_FMT"\n",
                STR_ARG(src0_type_str),
                bin_op_cstr,
                STR_ARG(src1_type_str));
        free_type_str(src0_type_str, &src0->type);
        free_type_str(src1_type_str, &src1->type);
        goto fail;
      }

      EType new_dest_type;
      if (instr->as.bin_op.kind >= EBinOpKindEq &&
          instr->as.bin_op.kind <= EBinOpKindGe)
        new_dest_type = (EType) { ETypeKindBool, {}, {}, NULL, 0, false };
      else
        new_dest_type = type_clone(&src0->type);

      if (dest->type.kind == ETypeKindUnit) {
        dest->type = type_clone(&new_dest_type);
      } else if (!type_eq(&new_dest_type, &dest->type)) {
        Str new_dest_type_str = get_type_str(&new_dest_type);
        Str dest_type_str = get_type_str(&dest->type);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(new_dest_type_str), STR_ARG(dest_type_str));
        free_type_str(new_dest_type_str, &new_dest_type);
        free_type_str(dest_type_str, &dest->type);
        type_free(&new_dest_type);
        goto fail;
      }

      type_free(&new_dest_type);
    } break;

    case EInstrKindCall: {
      ETypeRefs arg_types = {0};
      for (u32 k = 0; k < instr->as.call.arg_indices.len; ++k) {
        CHECK_VAR(instr->as.call.arg_indices.items[k], (Str) {0}, k, true);

        Var *arg = varss->items[index].items + instr->as.call.arg_indices.items[k];
        if (is_movable(ir, &arg->type)) {
          arg->moved = true;
          arg->moved_loc = instr->loc;
        }
        DA_APPEND(arg_types, &arg->type);
      }

      bool is_drop = str_eq(instr->as.call.name, STR_LIT("drop"));
      EProc *callee = NULL;

      instr->as.call.callee_ir = ir;

      bool removed = false;

      if (is_drop) {
        bool repeat = true;
        while (repeat) {
          repeat = false;

          if (generate_drops_for_structs(ir, varss, amounts_of_drops_for_structs))
            repeat = true;
          if (generate_drops_for_tuples(ir, varss, amounts_of_drops_for_tuples, index))
            repeat = true;
        }

        proc = ir->procs.items + index;

        Varss *callee_varss;
        callee = get_proc(ir, instr->as.call.name, &arg_types,
                          true, false, &instr->as.call.callee_ir,
                          &callee_varss);

        Var *var = NULL;
        if (i > 0) {
          if (instr[-1].kind == EInstrKindRef)
            var = varss->items[index].items + instr[-1].as.ref.src_index;
          else if (instr[-1].kind == EInstrKindCopyFromField &&
                   instr[-1].as.copy_from_field.take_ref)
            var = varss->items[index].items + instr[-1].as.copy_from_field.src_index;
          else if (instr[-1].kind == EInstrKindCopyFromOffset &&
                   instr[-1].as.copy_from_offset.take_ref)
            var = varss->items[index].items + instr[-1].as.copy_from_offset.src_index;
        }

        if (!callee || !var || var->moved || var->returned) {
          free(instr->as.call.arg_indices.items);
          for (u32 k = 0; k < 3; ++k)
            remove_instr(&proc->instrs, i - 2);
          i -= 3;

          removed = true;
        }

        if (!removed &&
            callee &&
            callee->generics.len > 0 &&
            arg_types.len > 0 &&
            arg_types.items[0]->kind == ETypeKindPtr &&
            arg_types.items[0]->ptr_target->kind == ETypeKindStruct) {
          if (arg_types.items[0]->ptr_target->generics.len != callee->generics.len) {
            CERRORF("Invalid amount of generic arguments for "STR_FMT": %u/%u\n",
                    STR_ARG(instr->as.call.name),
                    arg_types.items[0]->ptr_target->generics.len,
                    callee->generics.len);
            goto fail;
          }

          callee =
            handle_generic_callee(ir, instr->as.call.callee_ir, callee_varss, arena, callee,
                                  &arg_types.items[0]->ptr_target->generics,
                                  amounts_of_drops_for_structs);
          if (!callee)
            goto fail;
        }
      } else {
        Varss *callee_varss;
        callee = get_proc(ir, instr->as.call.name, &arg_types,
                          false, false, &instr->as.call.callee_ir,
                          &callee_varss);
        if (!callee) {
          CERROR("Procedure ");
          fprintf_proc_signature(stderr, instr->as.call.name, &arg_types);
          fprintf(stderr, " was not declared or defined\n");
          if (arg_types.items)
            free(arg_types.items);
          goto fail;
        }

        // TODO: infer generic types
        if (instr->as.call.generics.len != callee->generics.len) {
          CERRORF("Invalid amount of generic arguments for "STR_FMT": %u/%u\n",
                  STR_ARG(instr->as.call.name),
                  instr->as.call.generics.len,
                  callee->generics.len);
          goto fail;
        }

        if (callee->generics.len > 0) {
          callee = handle_generic_callee(ir, instr->as.call.callee_ir,
                                         callee_varss, arena, callee,
                                         &instr->as.call.generics,
                                         amounts_of_drops_for_structs);
          if (!callee)
            goto fail;

          for (u32 i = 0; i < callee->args.len; ++i) {
            if (!type_eq(arg_types.items[i], &callee->args.items[i].type)) {
              Str arg0_type_str = get_type_str(arg_types.items[i]);
              Str arg1_type_str = get_type_str(&callee->args.items[i].type);
              CERRORF("Unexpected argument type for "STR_FMT": "STR_FMT", expected "STR_FMT"\n",
                      STR_ARG(instr->as.call.name),
                      STR_ARG(arg0_type_str),
                      STR_ARG(arg1_type_str));
              free_type_str(arg0_type_str, arg_types.items[i]);
              free_type_str(arg1_type_str, &callee->args.items[i].type);
              goto fail;
            }
          }
        }
      }

      if (callee && !removed)
        instr->as.call.callee_index =
          callee - instr->as.call.callee_ir->procs.items;

      if (arg_types.items)
        free(arg_types.items);
    } break;

    case EInstrKindCallAssign: {
      CHECK_VAR(instr->as.call_assign.dest_index, instr->as.call_assign.dest_name, 0, false);

      ETypeRefs arg_types = {0};
      for (u32 k = 0; k < instr->as.call_assign.arg_indices.len; ++k) {
        CHECK_VAR(instr->as.call_assign.arg_indices.items[k], (Str) {0}, k, true);

        Var *arg = varss->items[index].items + instr->as.call_assign.arg_indices.items[k];
        if (is_movable(ir, &arg->type)) {
          arg->moved = true;
          arg->moved_loc = instr->loc;
        }
        DA_APPEND(arg_types, &arg->type);
      }

      bool is_copy =
        arg_types.len == 1 &&
        arg_types.items[0]->kind == ETypeKindPtr &&
        str_eq(instr->as.call_assign.name, STR_LIT("copy"));
      EProc *callee = NULL;

      instr->as.call_assign.callee_ir = ir;

      if (is_copy) {
        callee = get_proc(ir, instr->as.call_assign.name,
                          &arg_types, true, false,
                          &instr->as.call_assign.callee_ir, NULL);
      } else {
        Varss *callee_varss;
        callee = get_proc(ir, instr->as.call_assign.name, &arg_types,
                          false, false, &instr->as.call_assign.callee_ir,
                          &callee_varss);
        if (!callee) {
          CERROR("Procedure ");
          fprintf_proc_signature(stderr, instr->as.call_assign.name, &arg_types);
          fprintf(stderr, " was not declared or defined\n");
          if (arg_types.items)
            free(arg_types.items);
          goto fail;
        }

        // TODO: infer generic types
        if (instr->as.call_assign.generics.len != callee->generics.len) {
          CERRORF("Invalid amount of generic arguments for "STR_FMT": %u/%u\n",
                  STR_ARG(instr->as.call_assign.name),
                  instr->as.call_assign.generics.len,
                  callee->generics.len);
          goto fail;
        }

        if (callee->generics.len > 0) {
          callee =
            handle_generic_callee(ir, instr->as.call_assign.callee_ir,
                                  callee_varss, arena, callee,
                                  &instr->as.call_assign.generics,
                                  amounts_of_drops_for_structs);
          if (!callee)
            goto fail;

          for (u32 i = 0; i < callee->args.len; ++i) {
            if (!type_eq(arg_types.items[i], &callee->args.items[i].type)) {
              Str arg0_type_str = get_type_str(arg_types.items[i]);
              Str arg1_type_str = get_type_str(&callee->args.items[i].type);
              CERRORF("Unexpected argument type for "STR_FMT": "STR_FMT", expected "STR_FMT"\n",
                      STR_ARG(instr->as.call.name),
                      STR_ARG(arg0_type_str),
                      STR_ARG(arg1_type_str));
              free_type_str(arg0_type_str, arg_types.items[i]);
              free_type_str(arg1_type_str, &callee->args.items[i].type);
              goto fail;
            }
          }
        }
      }

      if (callee)
        instr->as.call_assign.callee_index =
          callee - instr->as.call_assign.callee_ir->procs.items;

      EType *return_type =
        (is_copy && !callee) ?
        arg_types.items[0]->ptr_target :
        &callee->return_type;

      if (arg_types.items)
        free(arg_types.items);

      Var *dest = varss->items[index].items + instr->as.call_assign.dest_index;
      dest->moved = false;

      if (dest->type.kind == ETypeKindUnit) {
        dest->type = type_clone(return_type);
      } else if (!type_eq(return_type, &dest->type)) {
        Str return_type_str = get_type_str(return_type);
        Str dest_type_str = get_type_str(&dest->type);
        CERRORF("Cannot assign return value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(return_type_str), STR_ARG(dest_type_str));
        free_type_str(return_type_str, return_type);
        free_type_str(dest_type_str, &dest->type);
        goto fail;
      }

      if (is_copy && !callee) {
        EInstr replacement = {
          EInstrKindCopyFromRef,
          {
            .copy_from_ref = {
              instr->as.call_assign.dest_name,
              instr->as.call_assign.dest_index,
              {},
              instr->as.call_assign.arg_indices.items[0],
              false,
              {},
              0,
              false,
              false,
            },
          },
          instr->loc,
        };
        *instr = replacement;
      }
    } break;

    case EInstrKindRet: {
      if (proc->return_type.kind != ETypeKindUnit) {
        Str return_type_str = get_type_str(&proc->return_type);
        CERRORF("Unexpected return type: unit, expected "STR_FMT"\n",
                STR_ARG(return_type_str));
        free_type_str(return_type_str, &proc->return_type);
        goto fail;
      }
    } break;

    case EInstrKindRetVal: {
      CHECK_VAR(instr->as.ret_val.index, (Str) {0}, 0, true);

      try_autocast(&proc->instrs, varss->items + index, &i,
                   &instr, &instr->as.ret_val.index, &proc->return_type);

      Var *var = varss->items[index].items + instr->as.ret_val.index;
      if (!type_eq(&var->type, &proc->return_type)) {
        Str var_type_str = get_type_str(&var->type);
        Str return_type_str = get_type_str(&proc->return_type);
        CERRORF("Unexpected return type: "STR_FMT", expected "STR_FMT"\n",
                STR_ARG(var_type_str), STR_ARG(return_type_str));
        free_type_str(var_type_str, &var->type);
        free_type_str(return_type_str, &proc->return_type);
        goto fail;
      }

      if (is_movable(ir, &var->type)) {
        var->moved = true;
        var->moved_loc = instr->loc;
      }
    } break;

    case EInstrKindJump: break;

    case EInstrKindJumpIf: {
      Var *cond = varss->items[index].items + instr->as.jump_if.cond_index;
      if (cond->type.kind < ETypeKindS8 && cond->type.kind > ETypeKindBool) {
        Str cond_type_str = get_type_str(&cond->type);
        CERRORF("Unexpected condition type: "STR_FMT", expected integer or boolean\n",
                STR_ARG(cond_type_str));
        free_type_str(cond_type_str, &cond->type);
        goto fail;
      }
    } break;

    case EInstrKindJumpIfNot: {
      Var *cond = varss->items[index].items + instr->as.jump_if_not.cond_index;
      if (cond->type.kind < ETypeKindS8 && cond->type.kind > ETypeKindBool) {
        Str cond_type_str = get_type_str(&cond->type);
        CERRORF("Unexpected condition type: "STR_FMT", expected integer or boolean\n",
                STR_ARG(cond_type_str));
        free_type_str(cond_type_str, &cond->type);
        goto fail;
      }
    } break;

    case EInstrKindRef: {
      if (!instr->as.ref.is_implicit_drop_arg) {
        CHECK_VAR(instr->as.ref.dest_index, instr->as.ref.dest_name, 0, false);
        CHECK_VAR(instr->as.ref.src_index, instr->as.ref.src_name, 1, true);
      }

      Var *dest = varss->items[index].items + instr->as.ref.dest_index;
      dest->moved = false;
      Var *src = varss->items[index].items + instr->as.ref.src_index;

      EType ptr_type = {
        ETypeKindPtr,
        {
          .ptr_target = malloc(sizeof(EType)),
        },
        {},
        NULL,
        0,
        false,
      };
      *ptr_type.ptr_target = type_clone(&src->type);

      if (dest->type.kind == ETypeKindUnit) {
        dest->type = ptr_type;
      } else if (!type_eq(&ptr_type, &dest->type)) {
        Str dest_type_str = get_type_str(&dest->type);
        Str ptr_type_str = get_type_str(&ptr_type);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(ptr_type_str), STR_ARG(dest_type_str));
        free_type_str(dest_type_str, &dest->type);
        free_type_str(ptr_type_str, &ptr_type);
        type_free(&ptr_type);
        goto fail;
      } else {
        type_free(&ptr_type);
      }
    } break;

    case EInstrKindCopyToRef: {
      CHECK_VAR(instr->as.copy_to_ref.dest_index, instr->as.copy_to_ref.dest_name, 0, true);
      if (instr->as.copy_to_ref.has_offset)
        CHECK_VAR(instr->as.copy_to_ref.dest_offset_index, instr->as.copy_to_ref.dest_offset_name, 1, true);
      CHECK_VAR(instr->as.copy_to_ref.src_index, instr->as.copy_to_ref.src_name, 2, true);

      Var *dest = varss->items[index].items + instr->as.copy_to_ref.dest_index;

      if (dest->type.kind == ETypeKindPtr)
        try_autocast(&proc->instrs, varss->items + index, &i,
                     &instr, &instr->as.copy_to_ref.src_index,
                     dest->type.ptr_target);
      else if (dest->type.kind == ETypeKindArray)
        try_autocast(&proc->instrs, varss->items + index, &i,
                     &instr, &instr->as.copy_to_ref.src_index,
                     dest->type.array_element);

      Var *_index = NULL;
      if (instr->as.copy_to_ref.has_offset)
        _index = varss->items[index].items + instr->as.copy_to_ref.dest_offset_index;
      Var *src = varss->items[index].items + instr->as.copy_to_ref.src_index;

      if (_index && !is_int(&_index->type)) {
        Str index_type_str = get_type_str(&_index->type);
        CERRORF("Trying to index using "STR_FMT"\n", STR_ARG(index_type_str));
        free_type_str(index_type_str, &_index->type);
        goto fail;
      }

      if (dest->type.kind != ETypeKindPtr && dest->type.kind != ETypeKindArray) {
        Str dest_type_str = get_type_str(&dest->type);
        CERRORF("Trying to dereference "STR_FMT"\n", STR_ARG(dest_type_str));
        free_type_str(dest_type_str, &dest->type);
        goto fail;
      } else if (dest->type.kind == ETypeKindPtr && !dest->type.ptr_target) {
        dest->type.ptr_target = malloc(sizeof(EType));
        *dest->type.ptr_target = type_clone(&src->type);
      } else if (!type_eq(&src->type, dest->type.ptr_target)) {
        Str ptr_target_type_str = get_type_str(dest->type.ptr_target);
        Str src_type_str = get_type_str(&src->type);
        CERRORF("Cannot assign value of type "STR_FMT" to a pointer target of type "STR_FMT"\n",
                STR_ARG(src_type_str), STR_ARG(ptr_target_type_str));
        free_type_str(ptr_target_type_str, dest->type.ptr_target);
        free_type_str(src_type_str, &src->type);
        goto fail;
      }

      if (is_movable(ir, &src->type)) {
        src->moved = true;
        src->moved_loc = instr->loc;
      }
    } break;

    case EInstrKindCopyFromRef: {
      CHECK_VAR(instr->as.copy_from_ref.dest_index, instr->as.copy_from_ref.dest_name, 0, false);
      CHECK_VAR(instr->as.copy_from_ref.src_index, instr->as.copy_from_ref.src_name, 1, true);
      if (instr->as.copy_from_ref.has_offset)
        CHECK_VAR(instr->as.copy_from_ref.src_offset_index, instr->as.copy_from_ref.src_offset_name, 2, true);

      Var *dest = varss->items[index].items + instr->as.copy_from_ref.dest_index;
      dest->moved = false;
      Var *src = varss->items[index].items + instr->as.copy_from_ref.src_index;
      Var *_index = NULL;
      if (instr->as.copy_from_ref.has_offset)
        _index = varss->items[index].items + instr->as.copy_from_ref.src_offset_index;

      if (_index && !is_int(&_index->type)) {
        Str index_type_str = get_type_str(&_index->type);
        CERRORF("Trying to index using "STR_FMT"\n", STR_ARG(index_type_str));
        free_type_str(index_type_str, &_index->type);
        goto fail;
      }

      if (src->type.kind != ETypeKindPtr && src->type.kind != ETypeKindArray) {
        Str src_type_str = get_type_str(&src->type);
        CERRORF("Trying to dereference "STR_FMT"\n", STR_ARG(src_type_str));
        free_type_str(src_type_str, &src->type);
        goto fail;
      } else if (src->type.kind == ETypeKindPtr && !src->type.ptr_target) {
        CERROR("Trying to dereference a generic pointer\n");
        goto fail;
      } else if (dest->type.kind == ETypeKindUnit) {
        dest->type = type_clone(src->type.ptr_target);
      } else if (!type_eq(src->type.ptr_target, &dest->type)) {
        Str dest_type_str = get_type_str(&dest->type);
        Str ptr_target_type_str = get_type_str(src->type.ptr_target);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(ptr_target_type_str), STR_ARG(dest_type_str));
        free_type_str(dest_type_str, &dest->type);
        free_type_str(ptr_target_type_str, src->type.ptr_target);
        goto fail;
      }

      if (src->type.kind == ETypeKindPtr &&
          src->type.ptr_target->kind == ETypeKindPtr &&
          instr->as.copy_from_ref.take_ref &&
          !instr->as.copy_from_ref.is_ref_explicit)
          instr->as.copy_from_ref.take_ref = false;
      else if (src->type.kind == ETypeKindArray &&
               src->type.array_element->kind == ETypeKindPtr &&
               instr->as.copy_from_ref.take_ref &&
               !instr->as.copy_from_ref.is_ref_explicit)
          instr->as.copy_from_ref.take_ref = false;

      if (instr->as.copy_from_ref.is_ref_explicit) {
        EType new_type = {0};
        new_type.kind = ETypeKindPtr;
        new_type.ptr_target = malloc(sizeof(EType));
        *new_type.ptr_target = dest->type;
        dest->type = new_type;
      } else {
        dest->type.is_implicit_ptr |= instr->as.copy_from_ref.take_ref;
      }
    } break;

    case EInstrKindStoreNull: {
      CHECK_VAR(instr->as.store_null.index, instr->as.store_null.name, 0, false);

      Var *var = varss->items[index].items + instr->as.store_null.index;
      var->moved = false;

      if (var->type.kind == ETypeKindUnit) {
        var->type.kind = ETypeKindPtr;
      } else if (var->type.kind != ETypeKindPtr) {
        Str var_type_str = get_type_str(&var->type);
        CERRORF("Cannot assign value of type pointer to a variable of type "STR_FMT"\n",
                STR_ARG(var_type_str));
        free_type_str(var_type_str, &var->type);
        goto fail;
      }
    } break;

    case EInstrKindInlineAsm: {
      for (u32 k = 0; k < instr->as.inline_asm.segments.len; ++k) {
        EAsmSegment *segment = instr->as.inline_asm.segments.items + k;
        if (segment->kind && EAsmSegmentKindVar)
          CHECK_VAR(segment->value_index, segment->value, 0, true);
      }
    } break;

    case EInstrKindStoreStr: {
      CHECK_VAR(instr->as.store_str.index, instr->as.store_str.name, 0, false);

      Var *var = varss->items[index].items + instr->as.store_str.index;
      var->moved = false;

      if (var->type.kind == ETypeKindUnit) {
        var->type.kind = ETypeKindStr;
      } else if (var->type.kind != ETypeKindStr) {
        Str var_type_str = get_type_str(&var->type);
        CERRORF("Cannot assign value of type str to a variable of type "STR_FMT"\n",
                STR_ARG(var_type_str));
        free_type_str(var_type_str, &var->type);
        goto fail;
      }
    } break;

    case EInstrKindCast: {
      CHECK_VAR(instr->as.cast.dest_index, instr->as.cast.dest_name, 0, false);
      CHECK_VAR(instr->as.cast.src_index, instr->as.cast.src_name, 1, true);

      Var *dest = varss->items[index].items + instr->as.cast.dest_index;
      dest->moved = false;
      Var *src = varss->items[index].items + instr->as.cast.src_index;

      if (!can_cast(&src->type, &instr->as.cast.dest_type)) {
        Str src_type_str = get_type_str(&src->type);
        Str new_type_str = get_type_str(&instr->as.cast.dest_type);
        CERRORF("Cannot perform "STR_FMT" -> "STR_FMT" cast\n",
                STR_ARG(src_type_str), STR_ARG(new_type_str));
        free_type_str(src_type_str, &src->type);
        free_type_str(new_type_str, &instr->as.cast.dest_type);
        goto fail;
      }

      if (dest->type.kind == ETypeKindUnit) {
        dest->type = type_clone(&instr->as.cast.dest_type);
        if (!check_struct_existence2(ir, caller_ir, &dest->type, NULL, NULL))
          goto fail;
      } else if (!type_eq(&instr->as.cast.dest_type, &dest->type)) {
        Str dest_type_str = get_type_str(&dest->type);
        Str new_type_str = get_type_str(&instr->as.cast.dest_type);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(new_type_str), STR_ARG(dest_type_str));
        free_type_str(dest_type_str, &dest->type);
        free_type_str(new_type_str, &instr->as.cast.dest_type);
        goto fail;
      }
    } break;

    case EInstrKindLenOf: {
      CHECK_VAR(instr->as.len_of.dest_index, instr->as.len_of.dest_name, 0, false);
      CHECK_VAR(instr->as.len_of.src_index, instr->as.len_of.src_name, 1, false);

      Var *dest = varss->items[index].items + instr->as.cast.dest_index;
      dest->moved = false;
      Var *src = varss->items[index].items + instr->as.cast.src_index;

      if (dest->type.kind == ETypeKindUnit) {
        dest->type = (EType) {
          ETypeKindU64,
          {},
          {},
          NULL,
          0,
          false,
        };
      } else if (src->type.kind != ETypeKindArray) {
        Str src_type_str = get_type_str(&src->type);
        CERRORF("Cannot take length of a value of type "STR_FMT"\n",
                STR_ARG(src_type_str));
        free_type_str(src_type_str, &src->type);
        goto fail;
      } else if (dest->type.kind != ETypeKindU64) {
        Str dest_type_str = get_type_str(&dest->type);
        CERRORF("Cannot assign value of type u64 to a variable of type "STR_FMT"\n",
                STR_ARG(dest_type_str));
        free_type_str(dest_type_str, &dest->type);
        goto fail;
      }
    } break;

    case EInstrKindCopyToField: {
      CHECK_VAR(instr->as.copy_to_field.dest_index, instr->as.copy_to_field.dest_name, 0, true);
      CHECK_VAR(instr->as.copy_to_field.src_index, instr->as.copy_to_field.src_name, 1, true);

      Var *dest = varss->items[index].items + instr->as.copy_to_field.dest_index;

      EType *dest_type = &dest->type;
      if (dest_type->kind == ETypeKindPtr)
        dest_type = dest_type->ptr_target;

      if (dest_type->kind != ETypeKindStruct &&
          dest_type->kind != ETypeKindStr &&
          dest_type->kind != ETypeKindUnion) {
        Str dest_type_str = get_type_str(&dest->type);
        CERRORF("Attempt to access field of something that is not a structure nor an str nor a union nor a pointer to any of these, but "STR_FMT"\n",
                STR_ARG(dest_type_str));
        free_type_str(dest_type_str, &dest->type);
        goto fail;
      }

      if (dest_type->kind == ETypeKindStruct) {
        EStruct *_struct = dest_type->_struct;
        if (!_struct) {
          CERRORF("Structure "STR_FMT" was not defined\n",
                  STR_ARG(dest->type.name));
          goto fail;
        }

        EField *field = get_struct_field(_struct, instr->as.copy_to_field.dest_field_name);
        if (!field) {
          CERRORF("Field "STR_FMT" does not exist in structure "STR_FMT"\n",
                  STR_ARG(instr->as.copy_to_field.dest_field_name),
                  STR_ARG(dest_type->name));
          goto fail;
        }

        bool cloned = type_contains_generics(&field->type);
        EType field_type;
        if (cloned)
          field_type = type_replace_generics(&field->type,
                                             &_struct->generics,
                                             &dest_type->generics);
        else
          field_type = field->type;

        try_autocast(&proc->instrs, varss->items + index, &i,
                     &instr, &instr->as.copy_to_field.src_index,
                     &field_type);

        Var *src = varss->items[index].items + instr->as.copy_to_field.src_index;

        if (!type_eq(&src->type, &field_type)) {
          Str field_type_str = get_type_str(&field_type);
          Str src_type_str = get_type_str(&src->type);
          CERRORF("Cannot assign value of type "STR_FMT" to a field of type "STR_FMT"\n",
                  STR_ARG(src_type_str), STR_ARG(field_type_str));
          free_type_str(field_type_str, &field_type);
          free_type_str(src_type_str, &src->type);
          if (cloned)
            type_free(&field_type);
          goto fail;
        }

        if (is_movable(ir, &src->type)) {
          set_member_moved(dest_type, FIELD_INDEX(_struct, field), false);
          src->moved = true;
          src->moved_loc = instr->loc;
        }

        if (cloned)
          type_free(&field_type);
      } else if (dest_type->kind == ETypeKindStr) {
        bool is_data = str_eq(instr->as.copy_to_field.dest_field_name, STR_LIT("data"));
        if (!is_data && !str_eq(instr->as.copy_to_field.dest_field_name, STR_LIT("len"))) {
          CERRORF("Field "STR_FMT" does not exist in str\n",
                  STR_ARG(instr->as.copy_to_field.dest_field_name));
          goto fail;
        }

        CERROR("Fields of str type are read-only\n");
        goto fail;
      } else if (dest_type->kind == ETypeKindUnion) {
        EUnion *_union = dest_type->_union;
        if (!_union) {
          CERRORF("Union "STR_FMT" was not defined\n",
                  STR_ARG(dest->type.name));
          goto fail;
        }

        EField *field = get_union_field(_union, instr->as.copy_to_field.dest_field_name);
        if (!field) {
          CERRORF("Field "STR_FMT" does not exist in union "STR_FMT"\n",
                  STR_ARG(instr->as.copy_to_field.dest_field_name),
                  STR_ARG(dest_type->name));
          goto fail;
        }

        try_autocast(&proc->instrs, varss->items + index, &i,
                     &instr, &instr->as.copy_to_field.src_index,
                     &field->type);

        Var *src = varss->items[index].items + instr->as.copy_to_field.src_index;

        if (!type_eq(&src->type, &field->type)) {
          Str field_type_str = get_type_str(&field->type);
          Str src_type_str = get_type_str(&src->type);
          CERRORF("Cannot assign value of type "STR_FMT" to a field of type "STR_FMT"\n",
                  STR_ARG(src_type_str), STR_ARG(field_type_str));
          free_type_str(field_type_str, &field->type);
          free_type_str(src_type_str, &src->type);
          goto fail;
        }
      }
    } break;

    case EInstrKindCopyFromField: {
      CHECK_VAR(instr->as.copy_from_field.dest_index, instr->as.copy_from_field.dest_name, 0, false);
      CHECK_VAR(instr->as.copy_from_field.src_index, instr->as.copy_from_field.src_name, 1, true);

      Var *dest = varss->items[index].items + instr->as.copy_from_field.dest_index;
      dest->moved = false;
      Var *src = varss->items[index].items + instr->as.copy_from_field.src_index;

      EType *src_type = &src->type;
      if (src_type->kind == ETypeKindPtr)
        src_type = src_type->ptr_target;

      if (src_type->kind != ETypeKindStruct &&
          src_type->kind != ETypeKindStr &&
          src_type->kind != ETypeKindUnion) {
        Str src_type_str = get_type_str(&src->type);
        CERRORF("Attempt to access field of something that is not a structure nor an str nor a union nor a pointer to any of these, but "STR_FMT"\n",
                STR_ARG(src_type_str));
        free_type_str(src_type_str, src_type);
        goto fail;
      }

      bool do_not_wrap = false;

      if (src_type->kind == ETypeKindStruct) {
        EStruct *_struct = src_type->_struct;
        if (!_struct) {
          CERRORF("Structure "STR_FMT" was not defined\n",
                  STR_ARG(src_type->name));
          goto fail;
        }

        EField *field = get_struct_field(_struct, instr->as.copy_from_field.src_field_name);
        if (!field) {
          CERRORF("Field "STR_FMT" does not exist in structure "STR_FMT"\n",
                  STR_ARG(instr->as.copy_from_field.src_field_name),
                  STR_ARG(src_type->name));
          goto fail;
        }

        bool cloned = type_contains_generics(&field->type);
        EType field_type;
        if (cloned)
          field_type = type_replace_generics(&field->type,
                                             &_struct->generics,
                                             &src_type->generics);
        else
          field_type = field->type;

        CHECK_MEMBER(src_type, FIELD_INDEX(_struct, field),
                     instr->as.copy_from_field.src_field_name);

        if ((field_type.kind == ETypeKindPtr ||
             field_type.kind == ETypeKindStr) &&
            instr->as.copy_from_field.take_ref &&
            !instr->as.copy_from_field.is_ref_explicit)
          instr->as.copy_from_field.take_ref = false;

        EType ptr_type = {0};
        ptr_type.kind = ETypeKindPtr;
        ptr_type.ptr_target = &field_type;

        if (dest->type.kind == ETypeKindUnit) {
          dest->type = type_clone(&field_type);
        } else if (!instr->as.copy_from_field.take_ref &&
                   !type_eq(&field_type, &dest->type)) {
          Str dest_type_str = get_type_str(&dest->type);
          Str field_type_str = get_type_str(&field_type);
          CERRORF("Cannot assign value of field of type "STR_FMT" to a variable of type "STR_FMT"\n",
                  STR_ARG(field_type_str), STR_ARG(dest_type_str));
          free_type_str(dest_type_str, &dest->type);
          free_type_str(field_type_str, &field_type);
          if (cloned)
            type_free(&field_type);
          goto fail;
        } else if (instr->as.copy_from_field.take_ref &&
                   !type_eq(&ptr_type, &dest->type)) {
          Str dest_type_str = get_type_str(&dest->type);
          Str ptr_type_str = get_type_str(&ptr_type);
          CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                  STR_ARG(ptr_type_str), STR_ARG(dest_type_str));
          free_type_str(dest_type_str, &dest->type);
          free_type_str(ptr_type_str, &ptr_type);
          if (cloned)
            type_free(&field_type);
          goto fail;
        }

        if (!instr->as.copy_from_field.take_ref &&
            is_movable(ir, &dest->type))
          set_member_moved(src_type, FIELD_INDEX(_struct, field), true);

        if (cloned)
          type_free(&field_type);
      } else if (src_type->kind == ETypeKindStr) {
        bool is_data = str_eq(instr->as.copy_from_field.src_field_name, STR_LIT("data"));
        if (!is_data && !str_eq(instr->as.copy_from_field.src_field_name, STR_LIT("len"))) {
          CERRORF("Field "STR_FMT" does not exist in str\n",
                  STR_ARG(instr->as.copy_from_field.src_field_name));
          goto fail;
        }

        EType type;
        if (is_data) {
          do_not_wrap = true;

          type = (EType) {
            ETypeKindPtr,
            {
              .ptr_target = malloc(sizeof(EType)),
            },
            {},
            NULL,
            0,
            false,
          };
          *type.ptr_target = (EType) { ETypeKindU8, {}, {}, NULL, 0, false };
        } else {
          type = (EType) { ETypeKindU32, {}, {}, NULL, 0, false };
        }

        if (dest->type.kind == ETypeKindUnit) {
          dest->type = type;
        } else if (!type_eq(&type, &dest->type)) {
          Str dest_type_str = get_type_str(&dest->type);
          Str field_type_str = get_type_str(&type);
          CERRORF("Cannot assign value of field of type "STR_FMT" to a variable of type "STR_FMT"\n",
                  STR_ARG(field_type_str), STR_ARG(dest_type_str));
          free_type_str(dest_type_str, &dest->type);
          free_type_str(field_type_str, &type);
          type_free(&type);
          goto fail;
        } else {
          type_free(&type);
        }

        if (is_data) {
          if (instr->as.copy_from_field.take_ref &&
              instr->as.copy_from_field.is_ref_explicit) {
            CERROR("Cannot take a reference to field ptr of type str\n");
            goto fail;
          }

          Var new_var = {
            {},
            { ETypeKindU64, {}, {}, NULL, 0, false },
            false,
            {},
            0,
            false,
            false,
            false,
          };
          DA_APPEND(varss->items[index], new_var);

          if (src->type.kind == ETypeKindPtr) {
            EInstr new_instr0 = {
              EInstrKindCopyFromOffset,
              {
                .copy_from_offset = {
                  instr->as.copy_from_field.dest_name,
                  instr->as.copy_from_field.dest_index,
                  instr->as.copy_from_field.src_name,
                  instr->as.copy_from_field.src_index,
                  0,
                  true,
                  false,
                  instr->as.copy_from_field.is_ref_explicit,
                },
              },
              instr->loc,
            };
            EInstr new_instr1 = {
              EInstrKindAlloc,
              {
                .alloc = {
                  {},
                  varss->items[index].len - 1,
                },
              },
              {},
            };
            EInstr new_instr2 = {
              EInstrKindStore,
              {
                .store = {
                  {},
                  varss->items[index].len - 1,
                  {
                    { ETypeKindU64 },
                    {
                      ._unsigned = 4,
                    },
                  },
                },
              },
              {},
            };
            EInstr new_instr3 = {
              EInstrKindBinOp,
              {
                .bin_op = {
                  instr->as.copy_from_field.dest_name,
                  instr->as.copy_from_field.dest_index,
                  instr->as.copy_from_field.dest_name,
                  instr->as.copy_from_field.dest_index,
                  {},
                  varss->items[index].len - 1,
                  EBinOpKindAdd,
                },
              },
              instr->loc,
            };

            remove_instr(&proc->instrs, i);
            insert_instr(&proc->instrs, i, new_instr3);
            insert_instr(&proc->instrs, i, new_instr2);
            insert_instr(&proc->instrs, i, new_instr1);
            insert_instr(&proc->instrs, i, new_instr0);
            i += 3;
          } else {
            EInstr new_instr0 = {
              EInstrKindAlloc,
              {
                .alloc = {
                  {},
                  varss->items[index].len - 1,
                },
              },
              {},
            };
            EInstr new_instr1 = {
              EInstrKindStore,
              {
                .store = {
                  {},
                  varss->items[index].len - 1,
                  {
                    { ETypeKindU64 },
                    {
                      ._unsigned = 4,
                    },
                  },
                },
              },
              {},
            };
            EInstr new_instr2 = {
              EInstrKindBinOp,
              {
                .bin_op = {
                  instr->as.copy_from_field.dest_name,
                  instr->as.copy_from_field.dest_index,
                  instr->as.copy_from_field.src_name,
                  instr->as.copy_from_field.src_index,
                  {},
                  varss->items[index].len - 1,
                  EBinOpKindAdd,
                },
              },
              instr->loc,
            };

            remove_instr(&proc->instrs, i);
            insert_instr(&proc->instrs, i, new_instr2);
            insert_instr(&proc->instrs, i, new_instr1);
            insert_instr(&proc->instrs, i, new_instr0);
            i += 2;
          }
        } else {
          if (src->type.kind == ETypeKindPtr) {
            Var new_var = {
              {},
              { ETypeKindU64, {}, {}, NULL, 0, false },
              false,
              {},
              0,
              false,
              false,
              false,
            };
            DA_APPEND(varss->items[index], new_var);

            EInstr new_instr0 = {
              EInstrKindAlloc,
              {
                .alloc = {
                  {},
                  varss->items[index].len - 1,
                },
              },
              {},
            };
            EInstr new_instr1 = {
              EInstrKindCopyFromOffset,
              {
                .copy_from_offset = {
                  {},
                  varss->items[index].len - 1,
                  instr->as.copy_from_field.src_name,
                  instr->as.copy_from_field.src_index,
                  0,
                  true,
                  false,
                  instr->as.copy_from_field.is_ref_explicit,
                },
              },
              instr->loc,
            };
            EInstr new_instr2 = {
              EInstrKindCopyFromOffset,
              {
                .copy_from_offset = {
                  instr->as.copy_from_field.dest_name,
                  instr->as.copy_from_field.dest_index,
                  {},
                  varss->items[index].len - 1,
                  0,
                  true,
                  instr->as.copy_from_field.take_ref,
                  instr->as.copy_from_field.is_ref_explicit,
                },
              },
              instr->loc,
            };

            remove_instr(&proc->instrs, i);
            insert_instr(&proc->instrs, i, new_instr2);
            insert_instr(&proc->instrs, i, new_instr1);
            insert_instr(&proc->instrs, i, new_instr0);
            i += 2;
          } else {
            EInstr replacement = {
              EInstrKindCopyFromOffset,
              {
                .copy_from_offset = {
                  instr->as.copy_from_field.dest_name,
                  instr->as.copy_from_field.dest_index,
                  instr->as.copy_from_field.src_name,
                  instr->as.copy_from_field.src_index,
                  0,
                  false,
                  instr->as.copy_from_field.take_ref,
                  instr->as.copy_from_field.is_ref_explicit,
                },
              },
              instr->loc,
            };

            *instr = replacement;
          }
        }
      } else if (src_type->kind == ETypeKindUnion) {
        EUnion *_union = src_type->_union;
        if (!_union) {
          CERRORF("Union "STR_FMT" was not defined\n",
                  STR_ARG(src_type->name));
          goto fail;
        }

        EField *field = get_union_field(_union, instr->as.copy_from_field.src_field_name);
        if (!field) {
          CERRORF("Field "STR_FMT" does not exist in union "STR_FMT"\n",
                  STR_ARG(instr->as.copy_from_field.src_field_name),
                  STR_ARG(src_type->name));
          goto fail;
        }

        if ((field->type.kind == ETypeKindPtr ||
             field->type.kind == ETypeKindStr) &&
            instr->as.copy_from_field.take_ref &&
            !instr->as.copy_from_field.is_ref_explicit)
          instr->as.copy_from_field.take_ref = false;

        EType ptr_type = {0};
        ptr_type.kind = ETypeKindPtr;
        ptr_type.ptr_target = &field->type;

        if (dest->type.kind == ETypeKindUnit) {
          dest->type = type_clone(&field->type);
        } else if (!instr->as.copy_from_field.take_ref &&
                   !type_eq(&field->type, &dest->type)) {
          Str dest_type_str = get_type_str(&dest->type);
          Str field_type_str = get_type_str(&field->type);
          CERRORF("Cannot assign value of field of type "STR_FMT" to a variable of type "STR_FMT"\n",
                  STR_ARG(field_type_str), STR_ARG(dest_type_str));
          free_type_str(dest_type_str, &dest->type);
          free_type_str(field_type_str, &field->type);
          goto fail;
        } else if (instr->as.copy_from_field.take_ref &&
                   !type_eq(&ptr_type, &dest->type)) {
          Str dest_type_str = get_type_str(&dest->type);
          Str ptr_type_str = get_type_str(&ptr_type);
          CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                  STR_ARG(ptr_type_str), STR_ARG(dest_type_str));
          free_type_str(dest_type_str, &dest->type);
          free_type_str(ptr_type_str, &ptr_type);
          goto fail;
        }
      }

      if (!do_not_wrap && instr->as.copy_from_field.take_ref) {
        instr = proc->instrs.items + i;
        dest = varss->items[index].items + instr->as.copy_from_field.dest_index;
        if (instr->as.copy_from_field.is_ref_explicit) {
          EType new_type = {0};
          new_type.kind = ETypeKindPtr;
          new_type.ptr_target = malloc(sizeof(EType));
          *new_type.ptr_target = dest->type;
          dest->type = new_type;
        } else {
          dest->type.is_implicit_ptr |= instr->as.copy_from_field.take_ref;
        }
      }
    } break;

    case EInstrKindTuple: {
      CHECK_VAR(instr->as.tuple.dest_index, instr->as.tuple.dest_name, 0, false);

      Var *dest = varss->items[index].items + instr->as.copy_from_field.dest_index;
      dest->moved = false;

      EType *dest_type = &dest->type;
      if (dest_type->kind == ETypeKindPtr)
        dest_type = dest_type->ptr_target;

      ETypes field_types = {0};

      Indices *field_indices = &instr->as.tuple.field_indices;
      for (u32 k = 0; k < field_indices->len; ++k) {
        Var *field_var = varss->items[index].items + field_indices->items[k];
        EType field_type = type_clone(&field_var->type);
        DA_APPEND(field_types, field_type);
      }

      if (dest_type->kind == ETypeKindUnit) {
        dest_type->kind = ETypeKindTuple;
        dest_type->tuple_types = field_types;
      }

      if (!tuple_type_matches(&dest->type, &dest->type.tuple_types)) {
        Str dest_type_str = get_type_str(&dest->type);
        CERROR("Cannot assign value of type ");
        fprint_tuple_type(stderr, &dest->type.tuple_types);
        fprintf(stderr, " to a variable of type "STR_FMT"\n",
                STR_ARG(dest_type_str));
        free_type_str(dest_type_str, &dest->type);
        goto fail;
      }
    } break;

    case EInstrKindCopyToOffset: {
      CHECK_VAR(instr->as.copy_to_offset.dest_index, instr->as.copy_to_offset.dest_name, 0, true);
      CHECK_VAR(instr->as.copy_to_offset.src_index, instr->as.copy_to_offset.src_name, 1, true);

      Var *dest = varss->items[index].items + instr->as.copy_to_offset.dest_index;

      EType *dest_type = &dest->type;
      if (dest_type->kind == ETypeKindPtr)
        dest_type = dest_type->ptr_target;

      if (dest_type->kind != ETypeKindTuple) {
        Str dest_type_str = get_type_str(&dest->type);
        CERRORF("Attempt to access number field of something that is not a tuple, but "STR_FMT"\n",
                STR_ARG(dest_type_str));
        free_type_str(dest_type_str, dest_type);
        goto fail;
      }

      if (instr->as.copy_to_offset.dest_offset >= dest_type->tuple_types.len) {
        Str dest_type_str = get_type_str(dest_type);
        CERRORF("Number field %u does not exist in tuple "STR_FMT"\n",
                instr->as.copy_to_offset.dest_offset,
                STR_ARG(dest_type_str));
        free_type_str(dest_type_str, dest_type);
        goto fail;
      }

      EType *type = dest_type->tuple_types.items +
                    instr->as.copy_to_offset.dest_offset;

      try_autocast(&proc->instrs, varss->items + index, &i,
                   &instr, &instr->as.copy_to_offset.src_index,
                   type);

      Var *src = varss->items[index].items + instr->as.copy_to_offset.src_index;

      if (tuple_type_contains_unit(type)) {
        type_free(type);
        *type = type_clone(&src->type);
      } else if (!type_eq(&src->type, type)) {
        Str src_type_str = get_type_str(&src->type);
        Str field_type_str = get_type_str(type);
        CERRORF("Cannot assign value of type "STR_FMT" to a numbered field of type "STR_FMT"\n",
                STR_ARG(src_type_str), STR_ARG(field_type_str));
        free_type_str(src_type_str, &src->type);
        free_type_str(field_type_str, type);
        goto fail;
      }

      if (is_movable(ir, &src->type)) {
        set_member_moved(dest_type, instr->as.copy_to_offset.dest_offset, false);
        src->moved = true;
        src->moved_loc = instr->loc;
      }
    } break;

    case EInstrKindCopyFromOffset: {
      CHECK_VAR(instr->as.copy_from_offset.dest_index, instr->as.copy_from_offset.dest_name, 0, false);
      CHECK_VAR(instr->as.copy_from_offset.src_index, instr->as.copy_from_offset.src_name, 1, true);

      Var *dest = varss->items[index].items + instr->as.copy_from_offset.dest_index;
      dest->moved = false;
      Var *src = varss->items[index].items + instr->as.copy_from_offset.src_index;

      EType *src_type = &src->type;
      if (src_type->kind == ETypeKindPtr)
        src_type = src_type->ptr_target;

      if (src_type->kind != ETypeKindTuple) {
        Str src_type_str = get_type_str(&src->type);
        CERRORF("Attempt to access numbered field of something that is not a tuple, but "STR_FMT"\n",
                STR_ARG(src_type_str));
        free_type_str(src_type_str, src_type);
        goto fail;
      }

      if (instr->as.copy_from_offset.src_offset >= src_type->tuple_types.len) {
        Str src_type_str = get_type_str(src_type);
        CERRORF("Numbered ield %u does not exist in tuple "STR_FMT"\n",
                instr->as.copy_from_offset.src_offset,
                STR_ARG(src_type_str));
        free_type_str(src_type_str, src_type);
        goto fail;
      }

      EType *type = src_type->tuple_types.items +
                    instr->as.copy_from_offset.src_offset;

      if ((type->kind == ETypeKindPtr ||
           type->kind == ETypeKindStr) &&
          instr->as.copy_from_offset.take_ref &&
          !instr->as.copy_from_offset.is_ref_explicit)
        instr->as.copy_from_offset.take_ref = false;

      EType ptr_type = {0};
      ptr_type.kind = ETypeKindPtr;
      ptr_type.ptr_target = type;

      if (dest->type.kind == ETypeKindUnit) {
        dest->type = type_clone(type);
      } else if (!instr->as.copy_from_offset.take_ref &&
                 !type_eq(type, &dest->type)) {
        Str dest_type_str = get_type_str(&dest->type);
        Str field_type_str = get_type_str(type);
        CERRORF("Cannot assign value of numbered field of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(field_type_str), STR_ARG(dest_type_str));
        free_type_str(dest_type_str, &dest->type);
        free_type_str(field_type_str, type);
        goto fail;
      } else if (instr->as.copy_from_offset.take_ref &&
                 !type_eq(&ptr_type, &dest->type)) {
        Str dest_type_str = get_type_str(&dest->type);
        Str ptr_type_str = get_type_str(&ptr_type);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(ptr_type_str), STR_ARG(dest_type_str));
        free_type_str(dest_type_str, &dest->type);
        free_type_str(ptr_type_str, &ptr_type);
        goto fail;
      }

      char field_name[64];
      snprintf(field_name, sizeof(field_name), "%u",
               instr->as.copy_from_offset.src_offset);

      CHECK_MEMBER(src_type, instr->as.copy_from_offset.src_offset, str_new(field_name));

      if (!instr->as.copy_from_offset.take_ref &&
          is_movable(ir, &dest->type))
        set_member_moved(src_type, instr->as.copy_from_offset.src_offset, true);

      if (instr->as.copy_from_offset.is_ref_explicit) {
        EType new_type = {0};
        new_type.kind = ETypeKindPtr;
        new_type.ptr_target = malloc(sizeof(EType));
        *new_type.ptr_target = dest->type;
        dest->type = new_type;
      } else {
        dest->type.is_implicit_ptr |= instr->as.copy_from_offset.take_ref;
      }
    } break;

    case EInstrKindSizeOf: {
      CHECK_VAR(instr->as.size_of.dest_index, instr->as.size_of.dest_name, 0, false);

      Var *dest = varss->items[index].items + instr->as.size_of.dest_index;
      dest->moved = false;
      EType type = make_type_from_kind(ETypeKindU64);
      if (dest->type.kind == ETypeKindUnit) {
        dest->type = type;
      } else if (!type_eq(&type, &dest->type)) {
        Str type_str = get_type_str(&type);
        Str dest_type_str = get_type_str(&dest->type);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(type_str), STR_ARG(dest_type_str));
        free_type_str(type_str, &type);
        free_type_str(dest_type_str, &dest->type);
        goto fail;
      }
    } break;

    case EInstrKindStaticRef: {
      EStaticVar *static_var = get_static_var(ir, instr->as.static_ref.static_name);
      if (!static_var) {
        CERRORF("Variable "STR_FMT" was not defined before usage\n",
                STR_ARG(instr->as.static_ref.static_name));
        goto fail;
      }

      Var *dest = varss->items[index].items + instr->as.static_ref.dest_index;
      dest->type.kind = ETypeKindPtr;
      dest->type.ptr_target = malloc(sizeof(*dest->type.ptr_target));
      *dest->type.ptr_target = type_clone(&static_var->type);
    } break;

    case EInstrKindCopyToStatic: {
      Var *dest = varss->items[index].items + instr->as.copy_to_static.dest_index;

      if (dest->type.kind != ETypeKindPtr) {
        ERROR("Unreachable\n");
        goto fail;
      }

      try_autocast(&proc->instrs, varss->items + index, &i,
                   &instr, &instr->as.copy_to_static.src_index,
                   dest->type.ptr_target);

      Var *src = varss->items[index].items + instr->as.copy_to_static.src_index;

      if (!type_eq(&src->type, dest->type.ptr_target)) {
        Str src_type_str = get_type_str(&src->type);
        Str dest_type_str = get_type_str(dest->type.ptr_target);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(src_type_str), STR_ARG(dest_type_str));
        free_type_str(src_type_str, &src->type);
        free_type_str(dest_type_str, dest->type.ptr_target);
        goto fail;
      }
    } break;

    case EInstrKindCopyFromStatic: {
      CHECK_VAR(instr->as.copy_from_static.dest_index, instr->as.copy_from_static.dest_name, 0, false);

      Var *dest = varss->items[index].items + instr->as.copy_from_static.dest_index;
      Var *src = varss->items[index].items + instr->as.copy_from_static.src_index;

      if (src->type.kind != ETypeKindPtr) {
        ERROR("Unreachable\n");
        goto fail;
      }

      if (dest->type.kind == ETypeKindUnit) {
        dest->type = type_clone(src->type.ptr_target);
      } else if (!type_eq(src->type.ptr_target, &dest->type)) {
        Str src_type_str = get_type_str(src->type.ptr_target);
        Str dest_type_str = get_type_str(&dest->type);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(src_type_str), STR_ARG(dest_type_str));
        free_type_str(src_type_str, src->type.ptr_target);
        free_type_str(dest_type_str, &dest->type);
        goto fail;
      }
    } break;

    case EInstrKindNot: {
      CHECK_VAR(instr->as.not.dest_index, instr->as.not.dest_name, 0, false);
      CHECK_VAR(instr->as.not.src_index, instr->as.not.src_name, 1, true);

      Var *dest = varss->items[index].items + instr->as.not.dest_index;
      Var *src = varss->items[index].items + instr->as.not.src_index;

      if (src->type.kind != ETypeKindBool && !is_int(&src->type)) {
        Str src_type_str = get_type_str(&src->type);
        CERRORF("Cannot perform !"STR_FMT"\n",
                STR_ARG(src_type_str));
        free_type_str(src_type_str, &src->type);
        goto fail;
      }

      if (dest->type.kind == ETypeKindUnit) {
        dest->type = type_clone(&src->type);
      } else if (!type_eq(&dest->type, &src->type)) {
        Str src_type_str = get_type_str(&src->type);
        Str dest_type_str = get_type_str(&dest->type);
        CERRORF("Cannot assign value of type "STR_FMT" to a variable of type "STR_FMT"\n",
                STR_ARG(src_type_str),
                STR_ARG(dest_type_str));
        free_type_str(src_type_str, &src->type);
        free_type_str(dest_type_str, &dest->type);
        goto fail;
      }
    } break;
    }
  }

  if (proc->return_type.kind != ETypeKindUnit &&
      (proc->instrs.len == 0 ||
       proc->instrs.items[proc->instrs.len - 1].kind != EInstrKindRetVal)) {
    PERROR(STR_FMT":%u:%u: ",
           "`"STR_FMT"` has no trailing return with a value\n",
           STR_ARG(proc->loc.file_path),
           proc->loc.row + 1,
           proc->loc.col + 1,
           STR_ARG(proc->name));
    goto fail;
  }

  return true;
fail:
  return false;
}

bool check_ir(EIr *ir, Varss *varss, Arena *arena, bool require_main) {
  bool found_main = false;
  VarSubstitutions var_substs = {0};

  if (!populate_type_struct_ptrs(ir))
    goto fail;

  u8 *amounts_of_drops_for_structs = alloca(ir->structs.len);
  memset(amounts_of_drops_for_structs, 0, ir->structs.len);

  for (u32 i = 0; i < ir->procs.len; ++i) {
    EProc *proc = ir->procs.items + i;

    if (str_eq(proc->name, STR_LIT("main"))) {
      if (found_main) {
        ERROR("`main` procedure cannot be overloaded\n");
        goto fail;
      } else {
        found_main = true;
      }
    }

    if (proc->generics.len > 0)
      continue;

    if (!check_proc(ir, ir, varss, arena, &var_substs,
                    i, amounts_of_drops_for_structs))
      goto fail;
  }

  if (require_main && !found_main) {
    ERROR("`main` procedure was not found\n");
    goto fail;
  }

  if (var_substs.items)
    free(var_substs.items);
  return true;
fail:
  if (var_substs.items)
    free(var_substs.items);
  return false;
}
