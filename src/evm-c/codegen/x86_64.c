#include <assert.h>

#include "../codegen.h"
#include "../utils.h"
#include "../opt.h"
#include "../ir-print.h"
#include "shl/shl-log.h"

// 8 bytes for base pointer + 8 for return address
#define DEFAULT_STACK_SIZE 16
// 8 bytes for base pointer + 8 for return address
#define ARGS_STACK_OFFSET  16

typedef struct {
  bool      applied;
  BinOpKind bin_op_kind;
  ValueKind value_kind;
} JumpOpt;

static Str scratch_regs1[] = {
  STR_LIT("bl"),
  STR_LIT("r12b"),
  STR_LIT("r13b"),
  STR_LIT("r14b"),
  STR_LIT("r15b"),
};

static Str scratch_regs2[] = {
  STR_LIT("bx"),
  STR_LIT("r12w"),
  STR_LIT("r13w"),
  STR_LIT("r14w"),
  STR_LIT("r15w"),
};

static Str scratch_regs4[] = {
  STR_LIT("ebx"),
  STR_LIT("r12d"),
  STR_LIT("r13d"),
  STR_LIT("r14d"),
  STR_LIT("r15d"),
};

static Str scratch_regs8[] = {
  STR_LIT("rbx"),
  STR_LIT("r12"),
  STR_LIT("r13"),
  STR_LIT("r14"),
  STR_LIT("r15"),
};

static Str arg_regs1[] = {
  STR_LIT("dil"),
  STR_LIT("sil"),
  STR_LIT("dl"),
  STR_LIT("cl"),
  STR_LIT("r8b"),
  STR_LIT("r9b"),
};

static Str arg_regs2[] = {
  STR_LIT("di"),
  STR_LIT("si"),
  STR_LIT("dx"),
  STR_LIT("cx"),
  STR_LIT("r8w"),
  STR_LIT("r9w"),
};

static Str arg_regs4[] = {
  STR_LIT("edi"),
  STR_LIT("esi"),
  STR_LIT("edx"),
  STR_LIT("ecx"),
  STR_LIT("r8d"),
  STR_LIT("r9d"),
};

static Str arg_regs8[] = {
  STR_LIT("rdi"),
  STR_LIT("rsi"),
  STR_LIT("rdx"),
  STR_LIT("rcx"),
  STR_LIT("r8"),
  STR_LIT("r9"),
};

static Str temp_regs1[] = {
  STR_LIT("r10b"),
  STR_LIT("r11b"),
  STR_LIT("al"),
};

static Str temp_regs2[] = {
  STR_LIT("r10w"),
  STR_LIT("r11w"),
  STR_LIT("ax"),
};

static Str temp_regs4[] = {
  STR_LIT("r10d"),
  STR_LIT("r11d"),
  STR_LIT("eax"),
};

static Str temp_regs8[] = {
  STR_LIT("r10"),
  STR_LIT("r11"),
  STR_LIT("rax"),
};

static Str get_return_reg(u32 size) {
  switch (size) {
  case 1:  return STR_LIT("al");
  case 2:  return STR_LIT("ax");
  case 4:  return STR_LIT("eax");
  case 8:  return STR_LIT("rax");

  default: {
    ERROR("Size %u\n", size);
    return (Str) {0};
  }
  }
}

static Str get_remainder_reg(u32 size) {
  switch (size) {
  case 1:  return STR_LIT("dl");
  case 2:  return STR_LIT("dx");
  case 4:  return STR_LIT("edx");
  case 8:  return STR_LIT("rdx");

  default: {
    ERROR("Size %u\n", size);
    return (Str) {0};
  }
  }
}

static Str *get_scratch_regs(u32 size) {
  switch (size) {
  case 1:  return scratch_regs1;
  case 2:  return scratch_regs2;
  case 4:  return scratch_regs4;
  case 8:  return scratch_regs8;

  default: {
    ERROR("Size %u\n", size);
    return NULL;
  }
  }
}

static Str *get_arg_regs(u32 size) {
  switch (size) {
  case 1:  return arg_regs1;
  case 2:  return arg_regs2;
  case 4:  return arg_regs4;
  case 8:  return arg_regs8;

  default: {
    ERROR("Size %u\n", size);
    return NULL;
  }
  }
}

static Str *get_temp_regs(u32 size) {
  switch (size) {
  case 1:  return temp_regs1;
  case 2:  return temp_regs2;
  case 4:  return temp_regs4;
  case 8:  return temp_regs8;

  default: {
    ERROR("Size %u\n", size);
    return NULL;
  }
  }
}

static Str get_mem_prefix(u32 size) {
  switch (size) {
  case 1:  return STR_LIT("byte");
  case 2:  return STR_LIT("word");
  case 4:  return STR_LIT("dword");
  case 8:  return STR_LIT("qword");

  default: {
    ERROR("Size %u\n", size);
    return (Str) {0};
  }
  }
}

static void write_loc_of_size(FILE *stream, VarLoc *loc, u32 size) {
  if (loc->has_imm_value) {
    switch (loc->kind) {
    case ValueKindSigned: {
      fprintf(stream, "%ld", loc->imm_value);
    } break;

    case ValueKindUnsigned: {
      fprintf(stream, "%lu", (u64) loc->imm_value);
    } break;
    }

    return;
  }

  if (loc->is_ret) {
    write_str(stream, get_return_reg(size));

    return;
  }

  if (loc->is_arg) {
    if (loc->value >= 0) {
      fprintf(stream, STR_FMT, STR_ARG(get_arg_regs(size)[loc->value]));
    } else {
      u32 reg_size = size <= 8 ? size : 8;
      fprintf(stream, STR_FMT"[rbp+%d]", STR_ARG(get_mem_prefix(reg_size)), -loc->value);
    }
  } else {
    if (loc->value >= 0) {
      fprintf(stream, STR_FMT, STR_ARG(get_scratch_regs(size)[loc->value]));
    } else {
      u32 reg_size = size <= 8 ? size : 8;
      fprintf(stream, STR_FMT"[rbp-%d]", STR_ARG(get_mem_prefix(reg_size)), -loc->value);
    }
  }
}

static void write_loc(FILE *stream, VarLoc *loc) {
  write_loc_of_size(stream, loc, loc->size);
}

static void write_loc_of_size_ensure_in_reg(FILE *stream, VarLoc *loc, u32 size, u32 temp_reg_index) {
  if (loc->has_imm_value) {
    switch (loc->kind) {
    case ValueKindSigned: {
      fprintf(stream, "%ld", loc->imm_value);
    } break;

    case ValueKindUnsigned: {
      fprintf(stream, "%lu", (u64) loc->imm_value);
    } break;
    }

    return;
  }

  if (loc->is_ret) {
    write_str(stream, get_return_reg(size));

    return;
  }

  assert(temp_reg_index < ARRAY_LEN(temp_regs8));

  if (loc->value >= 0) {
    write_loc_of_size(stream, loc, size);
  } else {
    u32 reg_size = size <= 8 ? size : 8;
    fprintf(stream, STR_FMT, STR_ARG(get_temp_regs(reg_size)[temp_reg_index]));
  }
}

static void write_loc_ensure_in_reg(FILE *stream, VarLoc *loc, u32 temp_reg_index) {
  write_loc_of_size_ensure_in_reg(stream, loc, loc->size, temp_reg_index);
}

static void write_loc_ensure_not_imm(FILE *stream, VarLoc *loc, u32 temp_reg_index) {
  if (loc->has_imm_value) {
    write_str(stream, get_temp_regs(loc->size)[temp_reg_index]);

    return;
  }

  if (loc->is_ret) {
    write_str(stream, get_return_reg(loc->size));

    return;
  }

  if (loc->is_arg) {
    if (loc->value >= 0) {
      write_str(stream, get_arg_regs(loc->size)[loc->value]);
    } else {
      u32 reg_size = loc->size <= 8 ? loc->size : 8;
      fprintf(stream, STR_FMT"[rbp+%d]", STR_ARG(get_mem_prefix(reg_size)), -loc->value);
    }
  } else {
    if (loc->value >= 0) {
      fprintf(stream, STR_FMT, STR_ARG(get_scratch_regs(loc->size)[loc->value]));
    } else {
      u32 reg_size = loc->size <= 8 ? loc->size : 8;
      fprintf(stream, STR_FMT"[rbp-%d]", STR_ARG(get_mem_prefix(reg_size)), -loc->value);
    }
  }
}

static void write_loc_part_of_size(FILE *stream, VarLoc *loc, u32 offset, u32 size) {
  if (loc->value >= 0) {
    if (loc->is_arg)
      write_str(stream, get_arg_regs(size)[loc->value + offset / size]);
    else
      write_str(stream, get_scratch_regs(size)[loc->value + offset / size]);
  } else {
    if (loc->is_arg) {
      if (loc->value >= 0) {
        fprintf(stream, STR_FMT, STR_ARG(get_arg_regs(size)[loc->value + offset / size]));
      } else {
        write_str(stream, get_mem_prefix(size));
        write_cstr(stream, "[");
        fprintf(stream, "rbp+%u]", -loc->value + offset);
      }
    } else {
      if (loc->value >= 0) {
        fprintf(stream, STR_FMT, STR_ARG(get_scratch_regs(size)[loc->value + offset / size]));
      } else {
        write_str(stream, get_mem_prefix(size));
        write_cstr(stream, "[");
        fprintf(stream, "rbp-%u]", -loc->value - offset);
      }
    }
  }
}

static void ensure_in_reg_of_size(FILE *stream, VarLoc *loc, u32 size, u32 temp_reg_index, bool ref) {
  if (loc->has_imm_value)
    return;

  if (loc->value < 0) {
    if (ref)
      fprintf(stream, "  lea "STR_FMT",", STR_ARG(get_temp_regs(8)[temp_reg_index]));
    else
      fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(size)[temp_reg_index]));
    write_loc_of_size(stream, loc, size);
    write_cstr(stream, "\n");
  } else if (!ref && size > loc->size) {
    if (loc->size == 4) {
      if (loc->kind == ValueKindSigned) {
        write_cstr(stream, "  movsxd ");
        write_loc_of_size(stream, loc, size);
        write_cstr(stream, ",");
        write_loc(stream, loc);
        write_cstr(stream, "\n");
      } else {
        write_cstr(stream, "  mov ");
        write_loc(stream, loc);
        write_cstr(stream, ",");
        write_loc(stream, loc);
        write_cstr(stream, "\n");
      }
    } else {
      write_cstr(stream, loc->kind == ValueKindSigned ? "  movsx " : "  movzx ");
      write_loc_of_size(stream, loc, size);
      write_cstr(stream, ",");
      write_loc(stream, loc);
      write_cstr(stream, "\n");
    }
  }
}

static void ensure_in_reg(FILE *stream, VarLoc *loc, u32 temp_reg_index, bool ref) {
  ensure_in_reg_of_size(stream, loc, loc->size, temp_reg_index, ref);
}

static void ensure_not_imm(FILE *stream, VarLoc *loc, u32 temp_reg_index) {
  if (loc->has_imm_value) {
    fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(loc->size)[temp_reg_index]));
    write_loc(stream, loc);
    write_cstr(stream, "\n");
  }
}

static void write_basic_op(FILE *stream, VarLocs *locs, u32 dest_index,
                           u32 src0_index, u32 src1_index, char *op) {
  locs->items[dest_index].kind = locs->items[src0_index].kind;

  if (locs->items[dest_index].is_arg !=
      locs->items[src0_index].is_arg ||
      locs->items[dest_index].value !=
      locs->items[src0_index].value) {
    if (locs->items[dest_index].value < 0)
      ensure_in_reg(stream, locs->items + src0_index, 0, false);
    write_cstr(stream, "  mov ");
    write_loc(stream, locs->items + dest_index);
    write_cstr(stream, ",");
    if (locs->items[dest_index].value < 0)
      write_loc_ensure_in_reg(stream, locs->items + src0_index, 0);
    else
      write_loc(stream, locs->items + src0_index);
    write_cstr(stream, "\n");
  }

  ensure_in_reg(stream, locs->items + src1_index, 0, false);

  write_cstr(stream, "  ");
  write_cstr(stream, op);
  write_cstr(stream, " ");
  write_loc(stream, locs->items + dest_index);
  write_cstr(stream, ",");
  write_loc_ensure_in_reg(stream, locs->items + src1_index, 0);
  write_cstr(stream, "\n");
}

static bool clutters_first_return_reg_x86_64(Instr *instr) {
  return instr->kind == InstrKindCall || instr->kind == InstrKindCallAssign ||
         instr->kind == InstrKindCallRef || instr->kind == InstrKindCallRefAssign ||
         (instr->kind == InstrKindCopyToRef && instr->as.copy_to_ref.dest_offset_index != (u32) -1) ||
         (instr->kind == InstrKindCopyFromRef && instr->as.copy_from_ref.src_offset_index != (u32) -1);
}

static bool clutters_second_return_reg_x86_64(Instr *instr) {
  return instr->kind == InstrKindBinOp &&
    (instr->as.bin_op.kind == BinOpKindMulInt ||
     instr->as.bin_op.kind == BinOpKindDivInt ||
     instr->as.bin_op.kind == BinOpKindRem);
}

static bool is_valid_index_mul(u32 mul) {
  return mul == 1 || mul == 2 || mul == 4;
}

static void write_instr(FILE *stream, Proc *proc, Instrs *instrs,
                        u32 index, VarLocs *locs, JumpOpt *jump_opt,
                        bool *data_uninit_opt, Str proc_name,
                        u32 total_space_used, Ir *ir) {
  Instr *instr = instrs->items + index;

  u32 *dest = get_dest(instr);
  if (dest)
    locs->items[*dest].has_imm_value = false;

  switch (instr->kind) {
  case InstrKindAlloc: break;

  case InstrKindStore: {
    VarLoc *dest_loc = locs->items + instr->as.store.index;

    if (dest_loc->uses > 1) {
      dest_loc->kind = instr->as.store.value.kind;

      write_cstr(stream, "  mov ");
      write_loc(stream, dest_loc);
      write_cstr(stream, ",");
      switch (instr->as.store.value.kind) {
      case ValueKindSigned: {
        fprintf(stream, "%ld\n", instr->as.store.value.as._signed);
      } break;

      case ValueKindUnsigned: {
        fprintf(stream, "%lu\n", instr->as.store.value.as._unsigned);
      } break;
      }
    } else {
      dest_loc->has_imm_value = true;
      dest_loc->imm_value = instr->as.store.value.as._signed;
    }
  } break;

  case InstrKindCopy: {
    VarLoc *dest_loc = locs->items + instr->as.copy.dest_index;
    VarLoc *src_loc = locs->items + instr->as.copy.src_index;

    dest_loc->kind = src_loc->kind;

    if (dest_loc->value != src_loc->value || dest_loc->is_arg != src_loc->is_arg) {
      if (dest_loc->size <= 8) {
        if (dest_loc->value < 0)
          ensure_in_reg(stream, src_loc, 0, false);
        write_cstr(stream, "  mov ");
        write_loc(stream, dest_loc);
        write_cstr(stream, ",");
        if (dest_loc->value < 0)
          write_loc_ensure_in_reg(stream, src_loc, 0);
        else
          write_loc(stream, src_loc);
        write_cstr(stream, "\n");
      } else {
        u32 size = 0;
        while (size < dest_loc->size) {
          u32 part_size = 8;
          if (size + part_size > dest_loc->size)
            part_size = dest_loc->size - size;

          fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(part_size)[0]));
          write_loc_part_of_size(stream, src_loc, size, part_size);
          write_cstr(stream, "\n");
          write_cstr(stream, "  mov ");
          write_loc_part_of_size(stream, dest_loc, size, part_size);
          write_cstr(stream, ",");
          write_str(stream, get_temp_regs(part_size)[0]);
          write_cstr(stream, "\n");

          size += part_size;
        }
      }
    }
  } break;

  case InstrKindBinOp: {
    switch (instr->as.bin_op.kind) {
    case BinOpKindAddInt: {
      write_basic_op(stream, locs, instr->as.bin_op.dest_index,
                     instr->as.bin_op.src0_index, instr->as.bin_op.src1_index,
                     "add");
    } break;

    case BinOpKindSubInt: {
      write_basic_op(stream, locs, instr->as.bin_op.dest_index,
                     instr->as.bin_op.src0_index, instr->as.bin_op.src1_index,
                     "sub");
    } break;

    case BinOpKindMulInt: {
      locs->items[instr->as.bin_op.dest_index].kind =
        locs->items[instr->as.bin_op.src0_index].kind;

      write_cstr(stream, "  mov ");
      write_str(stream, get_return_reg(locs->items[instr->as.bin_op.dest_index].size));
      write_cstr(stream, ",");
      write_loc(stream, locs->items + instr->as.bin_op.src0_index);
      write_cstr(stream, "\n");

      ensure_not_imm(stream, locs->items + instr->as.bin_op.src1_index, 0);

      if (locs->items[instr->as.bin_op.dest_index].kind == ValueKindSigned)
        write_cstr(stream, "  imul ");
      else
        write_cstr(stream, "  mul ");
      write_loc_ensure_not_imm(stream, locs->items + instr->as.bin_op.src1_index, 0);
      write_cstr(stream, "\n");

      write_cstr(stream, "  mov ");
      write_loc(stream, locs->items + instr->as.bin_op.dest_index);
      write_cstr(stream, ",");
      write_str(stream, get_return_reg(locs->items[instr->as.bin_op.dest_index].size));
      write_cstr(stream, "\n");
    } break;

    case BinOpKindDivInt:
    case BinOpKindRem: {
      locs->items[instr->as.bin_op.dest_index].kind =
        locs->items[instr->as.bin_op.src0_index].kind;

      write_cstr(stream, "  mov ");
      write_str(stream, get_return_reg(locs->items[instr->as.bin_op.dest_index].size));
      write_cstr(stream, ",");
      write_loc(stream, locs->items + instr->as.bin_op.src0_index);
      write_cstr(stream, "\n");

      switch (locs->items[instr->as.bin_op.dest_index].size) {
      case 2: {
        write_cstr(stream, "  cwd\n");
      } break;

      case 4: {
        write_cstr(stream, "  cdq\n");
      } break;

      case 8: {
        write_cstr(stream, "  cqo\n");
      } break;
      }

      ensure_not_imm(stream, locs->items + instr->as.bin_op.src1_index, 0);

      if (locs->items[instr->as.bin_op.dest_index].kind == ValueKindSigned)
        write_cstr(stream, "  idiv ");
      else
        write_cstr(stream, "  div ");
      write_loc_ensure_not_imm(stream, locs->items + instr->as.bin_op.src1_index, 0);
      write_cstr(stream, "\n");

      write_cstr(stream, "  mov ");
      write_loc(stream, locs->items + instr->as.bin_op.dest_index);
      write_cstr(stream, ",");
      if (instr->as.bin_op.kind == BinOpKindDivInt)
        write_str(stream, get_return_reg(locs->items[instr->as.bin_op.dest_index].size));
      else
        write_str(stream, get_remainder_reg(locs->items[instr->as.bin_op.dest_index].size));
      write_cstr(stream, "\n");
    } break;

    case BinOpKindAnd: {
      write_basic_op(stream, locs, instr->as.bin_op.dest_index,
                     instr->as.bin_op.src0_index, instr->as.bin_op.src1_index,
                     "and");
    } break;

    case BinOpKindOr: {
      write_basic_op(stream, locs, instr->as.bin_op.dest_index,
                     instr->as.bin_op.src0_index, instr->as.bin_op.src1_index,
                     "or");
    } break;

    case BinOpKindXor: {
      write_basic_op(stream, locs, instr->as.bin_op.dest_index,
                     instr->as.bin_op.src0_index, instr->as.bin_op.src1_index,
                     "xor");
    } break;

    case BinOpKindLShift:
    case BinOpKindRShift: {
      locs->items[instr->as.bin_op.dest_index].kind =
        locs->items[instr->as.bin_op.src0_index].kind;

      if (locs->items[instr->as.bin_op.dest_index].value !=
          locs->items[instr->as.bin_op.src0_index].value ||
          locs->items[instr->as.bin_op.dest_index].is_arg !=
          locs->items[instr->as.bin_op.src0_index].is_arg) {
        if (locs->items[instr->as.bin_op.dest_index].value < 0)
          ensure_in_reg(stream, locs->items + instr->as.bin_op.src0_index, 0, false);
        write_cstr(stream, "  mov ");
        write_loc(stream, locs->items + instr->as.bin_op.dest_index);
        write_cstr(stream, ",");
        if (locs->items[instr->as.bin_op.dest_index].value < 0)
          write_loc_ensure_in_reg(stream, locs->items + instr->as.bin_op.src0_index, 0);
        else
          write_loc(stream, locs->items + instr->as.bin_op.src0_index);
        write_cstr(stream, "\n");
      }

      write_cstr(stream, "  mov cl,");
      write_loc_of_size(stream, locs->items + instr->as.bin_op.src1_index, 1);
      write_cstr(stream, "\n");

      if (instr->as.bin_op.kind == BinOpKindLShift) {
        if (locs->items[instr->as.bin_op.dest_index].kind == ValueKindSigned)
          write_cstr(stream, "  sal ");
        else
          write_cstr(stream, "  shl ");
      } else {
        if (locs->items[instr->as.bin_op.dest_index].kind == ValueKindSigned)
          write_cstr(stream, "  sar ");
        else
          write_cstr(stream, "  shr ");
      }
      write_loc(stream, locs->items + instr->as.bin_op.dest_index);
      write_cstr(stream, ",cl\n");
    } break;

    case BinOpKindEqInt:
    case BinOpKindNeInt:
    case BinOpKindLsInt:
    case BinOpKindLeInt:
    case BinOpKindGtInt:
    case BinOpKindGeInt: {
      locs->items[instr->as.bin_op.dest_index].kind = ValueKindUnsigned;

      static char *cmp_mnemonics[] = {
        "sete",
        "setne",
        "setl",
        "setle",
        "setg",
        "setge",
        "sete",
        "setne",
        "setb",
        "setbe",
        "seta",
        "setae",
      };

      ensure_not_imm(stream, locs->items + instr->as.bin_op.src0_index, 0);
      ensure_in_reg(stream, locs->items + instr->as.bin_op.src1_index, 1, false);

      write_cstr(stream, "  cmp ");
      write_loc_ensure_not_imm(stream, locs->items + instr->as.bin_op.src0_index, 0);
      write_cstr(stream, ",");
      write_loc_ensure_in_reg(stream, locs->items + instr->as.bin_op.src1_index, 1);
      write_cstr(stream, "\n");

      jump_opt->applied =
        locs->items[instr->as.bin_op.dest_index].uses == 2 &&
        index + 1 < instrs->len &&
        !instr[1].has_label &&
        ((instr[1].kind == InstrKindJumpIf &&
          instr[1].as.jump_if.cond_index == instr->as.bin_op.dest_index) ||
         (instr[1].kind == InstrKindJumpIfNot &&
          instr[1].as.jump_if_not.cond_index == instr->as.bin_op.dest_index));
      if (jump_opt->applied) {
        jump_opt->bin_op_kind = instr->as.bin_op.kind;
        jump_opt->value_kind = locs->items[instr->as.bin_op.src0_index].kind;
      } else {
        u32 index = instr->as.bin_op.kind - BinOpKindEqInt +
                    6 * (locs->items[instr->as.bin_op.src0_index].kind == ValueKindUnsigned);

        if (locs->items[instr->as.bin_op.dest_index].size > 1) {
          write_cstr(stream, "  mov ");
          write_loc(stream, locs->items + instr->as.bin_op.dest_index);
          write_cstr(stream, ",0\n");
        }

        write_cstr(stream, "  ");
        write_cstr(stream, cmp_mnemonics[index]);
        write_cstr(stream, " ");
        write_loc_of_size(stream, locs->items + instr->as.bin_op.dest_index, 1);
        write_cstr(stream, "\n");
      }
    } break;
    }
  } break;

  case InstrKindCall:
  case InstrKindCallAssign:
  case InstrKindCallRef:
  case InstrKindCallRefAssign: {
    Str name = {0};
    u32 index = (u32) -1;
    Indices *arg_indices;
    VarLoc *loc;
    if (instr->kind == InstrKindCall) {
      name = instr->as.call.name;
      arg_indices = &instr->as.call.arg_indices;
    } else if (instr->kind == InstrKindCallAssign) {
      name = instr->as.call_assign.name;
      arg_indices = &instr->as.call_assign.arg_indices;
      loc = locs->items + instr->as.call_assign.dest_index;
      loc->kind = instr->as.call_assign.return_kind;
    } else if (instr->kind == InstrKindCallRef) {
      index = instr->as.call_ref.index;
      arg_indices = &instr->as.call_ref.arg_indices;
    } else if (instr->kind == InstrKindCallRefAssign) {
      index = instr->as.call_ref_assign.index;
      arg_indices = &instr->as.call_ref_assign.arg_indices;
      loc = locs->items + instr->as.call_ref_assign.dest_index;
      loc->kind = instr->as.call_ref_assign.return_kind;
    }

    bool is_tail = str_eq(name, proc_name) &&
                   (index + 1 == instrs->len ||
                    instr[1].kind == InstrKindRet ||
                    instr[1].kind == InstrKindRetVal);

    SpaceUsed args_space = {0};

    if (!is_tail) {
      if (proc->return_size > 8 && proc->return_size != 16)
        write_cstr(stream, "  push rdi\n");

      if (instr->kind == InstrKindCallAssign ||
          instr->kind == InstrKindCallRefAssign) {
        if (loc->size > 8 && loc->size != 16) {
          write_cstr(stream, "  lea rdi,");
          write_loc(stream, loc);
          write_cstr(stream, "\n");

          args_space.regs = 1;
        }
      } else {
        u32 return_size = 0;
        bool found = false;

        for (u32 i = 0; i < ir->procs.len; ++i) {
          if (str_eq(ir->procs.items[i].name, name)) {
            return_size = ir->procs.items[i].return_size;
            found = true;
          }
        }

        if (!found) {
          for (u32 i = 0; i < ir->imports.len; ++i) {
            if (str_eq(ir->imports.items[i].name, name)) {
              return_size = ir->imports.items[i].return_size;
              found = true;
            }
          }
        }

        if (return_size > 8 && return_size != 16) {
          write_cstr(stream, "  mov rdi,0\n");

          args_space.regs = 1;
        }
      }
    }

    u32 prev_regs = args_space.regs;

    for (u32 i = 0; i < arg_indices->len; ++i) {
      VarLoc *loc = locs->items + arg_indices->items[i];

      if (loc->size <= 8) {
        if (args_space.regs < ARRAY_LEN(arg_regs8))
          ++args_space.regs;
        else
          args_space.stack_size += loc->size;
      } else if (loc->size == 16) {
        if (args_space.regs + 1 < ARRAY_LEN(arg_regs8))
          args_space.regs += 2;
        else
          args_space.stack_size += loc->size;
      } else {
        args_space.stack_size += align(loc->size, 8);
      }
    }

    u32 size = args_space.stack_size;
    u32 aligned = 0;
    if (args_space.stack_size > 0)
      aligned = align(size + total_space_used, 16) - total_space_used;

    if (!is_tail && aligned > 0)
      fprintf(stream, "  sub rsp,%u\n", aligned);

    args_space.regs = prev_regs;
    for (u32 i = 0; i < arg_indices->len; ++i) {
      VarLoc *loc = locs->items + arg_indices->items[i];

      if (loc->size <= 8) {
        if (args_space.regs < ARRAY_LEN(arg_regs8)) {
          write_cstr(stream, "  mov ");
          write_str(stream, get_arg_regs(loc->size)[args_space.regs++]);
          write_cstr(stream, ",");
          write_loc(stream, loc);
          write_cstr(stream, "\n");
        } else {
          ensure_in_reg(stream, loc, 0, false);

          u32 loc_size = loc->size;
          if (loc_size < 8)
            loc_size = 8;

          if (loc_size == loc->size)
            write_cstr(stream, "  mov ");
          else if (loc->size == 4 && loc->kind == ValueKindSigned)
            write_cstr(stream, "  movsxd ");
          else if (loc->kind == ValueKindSigned)
            write_cstr(stream, "  movsx ");
          else if (loc->kind == ValueKindUnsigned)
            write_cstr(stream, "  movzx ");

          if (is_tail) {
            write_loc_of_size(stream, locs->items + i, loc_size);
          } else {
            write_str(stream, get_mem_prefix(loc_size));
            fprintf(stream, "[rsp+%u]", size - args_space.stack_size);
          }
          write_cstr(stream, ",");
          write_loc_ensure_in_reg(stream, loc, 0);
          write_cstr(stream, "\n");
          args_space.stack_size -= align(loc->size, 8);
        }
      } else if (loc->size == 16) {
        if (args_space.regs + 1 < ARRAY_LEN(arg_regs8)) {
          write_cstr(stream, "  mov ");
          write_str(stream, get_arg_regs(8)[args_space.regs++]);
          write_cstr(stream, ",");
          write_loc_part_of_size(stream, loc, 0, 8);
          write_cstr(stream, "\n");

          write_cstr(stream, "  mov ");
          write_str(stream, get_arg_regs(8)[args_space.regs++]);
          write_cstr(stream, ",");
          write_loc_part_of_size(stream, loc, 8, 8);
          write_cstr(stream, "\n");
        } else {
          u32 loc_size = loc->size;
          if (loc_size < 8)
            loc_size = 8;

          if (loc_size == loc->size)
            write_cstr(stream, "  mov ");
          else if (loc->size == 4 && loc->kind == ValueKindSigned)
            write_cstr(stream, "  movsxd ");
          else if (loc->kind == ValueKindSigned)
            write_cstr(stream, "  movsx ");
          else if (loc->kind == ValueKindUnsigned)
            write_cstr(stream, "  movzx ");

          fprintf(stream, STR_FMT",", STR_ARG(get_temp_regs(loc_size)[0]));
          write_loc_part_of_size(stream, loc, 0, 8);
          write_cstr(stream, "\n");
          write_cstr(stream, "  mov ");
          if (is_tail) {
            write_loc(stream, locs->items + i);
          } else {
            write_str(stream, get_mem_prefix(loc_size));
            fprintf(stream, "[rsp+%u]", size - args_space.stack_size);
          }
          write_cstr(stream, ",");
          write_str(stream, get_temp_regs(8)[0]);
          write_cstr(stream, "\n");
          args_space.stack_size -= 8;

          fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(8)[0]));
          write_loc_part_of_size(stream, loc, 8, 8);
          write_cstr(stream, "\n");
          write_cstr(stream, "  mov ");
          if (is_tail)
            write_loc(stream, locs->items + i);
          else
            fprintf(stream, "[rsp+%u]", size - args_space.stack_size);
          write_cstr(stream, ",");
          write_str(stream, get_temp_regs(8)[0]);
          write_cstr(stream, "\n");
          args_space.stack_size -= 8;
        }
      } else {
        u32 stack_size = args_space.stack_size;

        u32 arg_size = 0;
        while (arg_size < loc->size) {
          u32 part_size = 8;
          if (arg_size + part_size > loc->size)
            part_size = loc->size - arg_size;

          fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(part_size)[0]));
          write_loc_part_of_size(stream, loc, arg_size, part_size);
          write_cstr(stream, "\n");
          write_cstr(stream, "  mov ");
          if (is_tail) {
            write_loc_part_of_size(stream, locs->items + i, arg_size, part_size);
          } else {
            write_str(stream, get_mem_prefix(part_size));
            fprintf(stream, "[rsp+%u]", size - stack_size);
          }
          write_cstr(stream, ",");
          write_str(stream, get_temp_regs(part_size)[0]);
          write_cstr(stream, "\n");

          stack_size -= part_size;
          arg_size += part_size;
        }

        args_space.stack_size -= align(args_space.stack_size - stack_size, 8);
      }
    }

    if (is_tail) {
      write_cstr(stream, "  jmp .begin\n");
    } else {
      if (index == (u32) -1) {
        fprintf(stream, "  call $"STR_FMT"\n", STR_ARG(name));
      } else {
        write_cstr(stream, "  call ");
        write_loc(stream, locs->items + index);
        write_cstr(stream, "\n");
      }
    }

    if (!is_tail && aligned > 0)
      fprintf(stream, "  add rsp,%u\n", aligned);

    if (!is_tail) {
      if (instr->kind == InstrKindCallAssign ||
          instr->kind == InstrKindCallRefAssign) {
        if (!loc->is_ret && (loc->size <= 8 || loc->size == 16)) {
          u32 size = loc->size == 16 ? 8 : loc->size;

          write_cstr(stream, "  mov ");
          write_loc(stream, loc);
          write_cstr(stream, ",");
          write_str(stream, get_return_reg(size));
          write_cstr(stream, "\n");
        }

        if (loc->size == 16) {
          write_cstr(stream, "  mov ");
          write_loc_part_of_size(stream, loc, 8, 8);
          write_cstr(stream, ",");
          write_str(stream, get_remainder_reg(8));
          write_cstr(stream, "\n");
        }
      }

      if (proc->return_size > 8 && proc->return_size != 16)
        write_cstr(stream, "  pop rdi\n");
    }
  } break;

  case InstrKindRet: {
    if (index + 1 < instrs->len)
      write_cstr(stream, "  jmp .end\n");
  } break;

  case InstrKindRetVal: {
    VarLoc *loc = locs->items + instr->as.ret_val.index;

    if (!loc->is_ret || loc->has_imm_value) {
      if (loc->size <= 8 || loc->size == 16) {
        u32 size = loc->size == 16 ? 8 : loc->size;

        write_cstr(stream, "  mov ");
        write_str(stream, get_return_reg(size));
        write_cstr(stream, ",");
        write_loc_of_size(stream, loc, size);
        write_cstr(stream, "\n");
      }

      if (loc->size == 16) {
        write_cstr(stream, "  mov ");
        write_str(stream, get_remainder_reg(8));
        write_cstr(stream, ",");
        write_loc_part_of_size(stream, loc, 8, 8);
        write_cstr(stream, "\n");
      }

      if (loc->size > 16) {
        write_cstr(stream, "  cmp rdi, 0\n");
        fprintf(stream, "  je .ret%u\n", index);

        u32 arg_size = 0;
        while (arg_size < loc->size) {
          u32 part_size = 8;
          if (part_size + arg_size > loc->size)
            part_size = loc->size - arg_size;

          fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(part_size)[0]));
          write_loc_part_of_size(stream, loc, arg_size, part_size);
          write_cstr(stream, "\n");
          write_cstr(stream, "  mov ");
          write_str(stream, get_mem_prefix(part_size));
          fprintf(stream, "[rdi+%u],", arg_size);
          write_str(stream, get_temp_regs(part_size)[0]);
          write_cstr(stream, "\n");

          arg_size += part_size;
        }

        fprintf(stream, ".ret%u:\n", index);
      }
    }

    if (index + 1 < instrs->len)
      write_cstr(stream, "  jmp .end\n");
  } break;

  case InstrKindJump: {
    fprintf(stream, "  jmp .l%u\n", instr->as.jump.target);
  } break;

  case InstrKindJumpIf: {
    if (jump_opt->applied) {
      jump_opt->applied = false;

      static char *cmp_mnemonics[] = {
        "je",
        "jne",
        "jl",
        "jle",
        "jg",
        "jge",
        "je",
        "jne",
        "jb",
        "jbe",
        "ja",
        "jae",
      };

      u32 index = jump_opt->bin_op_kind - BinOpKindEqInt +
                  6 * (jump_opt->value_kind == ValueKindUnsigned);

      write_cstr(stream, "  ");
      write_cstr(stream, cmp_mnemonics[index]);
      fprintf(stream, " .l%u\n", instr->as.jump_if.target);
    } else {
      ensure_not_imm(stream, locs->items + instr->as.jump_if.cond_index, 0);

      write_cstr(stream, "  cmp ");
      write_loc_ensure_not_imm(stream, locs->items + instr->as.jump_if.cond_index, 0);
      fprintf(stream, ",0\n  jne .l%u\n", instr->as.jump_if.target);
    }
  } break;

  case InstrKindJumpIfNot: {
    if (jump_opt->applied) {
      jump_opt->applied = false;

      static char *cmp_mnemonics[] = {
        "jne",
        "je",
        "jge",
        "jg",
        "jle",
        "jl",
        "jne",
        "je",
        "jae",
        "ja",
        "jbe",
        "jb",
      };

      u32 index = jump_opt->bin_op_kind - BinOpKindEqInt +
                  6 * (jump_opt->value_kind == ValueKindUnsigned);

      write_cstr(stream, "  ");
      write_cstr(stream, cmp_mnemonics[index]);
      fprintf(stream, " .l%u\n", instr->as.jump_if_not.target);
    } else {
      ensure_not_imm(stream, locs->items + instr->as.jump_if_not.cond_index, 0);

      write_cstr(stream, "  cmp ");
      write_loc_ensure_not_imm(stream, locs->items + instr->as.jump_if_not.cond_index, 0);
      fprintf(stream, ",0\n  je .l%u\n", instr->as.jump_if_not.target);
    }
  } break;

  case InstrKindRef: {
    locs->items[instr->as.ref.dest_index].kind = ValueKindUnsigned;

    write_cstr(stream, "  lea ");
    write_loc_ensure_in_reg(stream, locs->items + instr->as.ref.dest_index, 0);
    write_cstr(stream, ",");
    write_loc(stream, locs->items + instr->as.ref.src_index);
    write_cstr(stream, "\n");

    if (locs->items[instr->as.ref.dest_index].value < 0) {
      write_cstr(stream, "  mov ");
      write_loc(stream, locs->items + instr->as.ref.dest_index);
      write_cstr(stream, ",");
      write_str(stream, get_temp_regs(locs->items[instr->as.ref.dest_index].size)[0]);
      write_cstr(stream, "\n");
    }
  } break;

  case InstrKindCopyToRef: {
    VarLoc *dest_loc = locs->items + instr->as.copy_to_ref.dest_index;
    VarLoc *src_loc = locs->items + instr->as.copy_to_ref.src_index;

    if (instr->as.copy_to_ref.dest_offset_index != (u32) -1) {
      if (is_valid_index_mul(src_loc->size)) {
        ensure_in_reg_of_size(stream, locs->items + instr->as.copy_to_ref.dest_offset_index, 8, 2, false);
      } else {
        u32 index_size = locs->items[instr->as.copy_to_ref.dest_offset_index].size;
        fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(index_size)[2]));
        write_loc(stream, locs->items + instr->as.copy_to_ref.dest_offset_index);
        write_cstr(stream, "\n");
        fprintf(stream, "  mov "STR_FMT",%u\n",
                STR_ARG(get_temp_regs(index_size)[0]), src_loc->size);
        fprintf(stream, "  mul "STR_FMT"\n", STR_ARG(get_temp_regs(index_size)[0]));
      }
    }
    if (!*data_uninit_opt)
      ensure_in_reg(stream, dest_loc, 0, !instr->as.copy_to_ref.deref);

    if (src_loc->size <= 8) {
      ensure_in_reg(stream, src_loc, 1, false);

      write_cstr(stream, "  mov ");
      write_str(stream, get_mem_prefix(src_loc->size));
      write_cstr(stream, "[");
      if (*data_uninit_opt) {
        if (instr[-1].kind == InstrKindStoreData)
          fprintf(stream, "data_%u", instr[-1].as.store_data.data_index);
        else if (instr[-1].kind == InstrKindStoreUninit)
          fprintf(stream, "uninit_%u", instr[-1].as.store_uninit.uninit_index);
      } else {
        write_loc_of_size_ensure_in_reg(stream, dest_loc, 8, 0);
      }
      if (instr->as.copy_to_ref.dest_offset_index != (u32) -1) {
        write_cstr(stream, "+");
        if (is_valid_index_mul(src_loc->size)) {
          write_loc_of_size_ensure_in_reg(stream, locs->items + instr->as.copy_to_ref.dest_offset_index, 8, 2);
          fprintf(stream, "*%u", src_loc->size);
        } else {
          write_str(stream, get_temp_regs(8)[2]);
        }
      }
      write_cstr(stream, "],");
      write_loc_ensure_in_reg(stream, src_loc, 1);
      write_cstr(stream, "\n");
    } else {
      write_cstr(stream, "  lea ");
      write_str(stream, get_temp_regs(8)[0]);
      write_cstr(stream, ",[");
      if (*data_uninit_opt) {
        if (instr[-1].kind == InstrKindStoreData)
          fprintf(stream, "data_%u", instr[-1].as.store_data.data_index);
        else if (instr[-1].kind == InstrKindStoreUninit)
          fprintf(stream, "uninit_%u", instr[-1].as.store_uninit.uninit_index);
      } else {
        write_loc_of_size_ensure_in_reg(stream, dest_loc, 8, 0);
      }
      if (instr->as.copy_to_ref.dest_offset_index != (u32) -1) {
        write_cstr(stream, "+");
        if (is_valid_index_mul(src_loc->size)) {
          write_loc_of_size_ensure_in_reg(stream, locs->items + instr->as.copy_to_ref.dest_offset_index, 8, 2);
          fprintf(stream, "*%u", src_loc->size);
        } else {
          write_str(stream, get_temp_regs(8)[2]);
        }
      }
      write_cstr(stream, "]\n");

      u32 size = 0;
      while (size < src_loc->size) {
        u32 part_size = 8;
        if (size + part_size > src_loc->size)
          part_size = src_loc->size - size;

        fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(part_size)[2]));
        write_loc_part_of_size(stream, src_loc, size, part_size);
        write_cstr(stream, "\n");
        fprintf(stream, "  mov ["STR_FMT"+%u],",
                STR_ARG(get_temp_regs(part_size)[0]), size);
        write_str(stream, get_temp_regs(part_size)[2]);
        write_cstr(stream, "\n");

        size += part_size;
      }
    }

    *data_uninit_opt = false;
  } break;

  case InstrKindCopyFromRef: {
    VarLoc *dest_loc = locs->items + instr->as.copy_from_ref.dest_index;
    VarLoc *src_loc = locs->items + instr->as.copy_from_ref.src_index;

    dest_loc->kind = instr->as.copy_from_ref.src_target_kind;

    if (instr->as.copy_from_ref.src_offset_index != (u32) -1) {
      if (is_valid_index_mul(dest_loc->size)) {
        ensure_in_reg_of_size(stream, locs->items + instr->as.copy_from_ref.src_offset_index, 8, 2, false);
      } else {
        u32 index_size = locs->items[instr->as.copy_from_ref.src_offset_index].size;
        fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(index_size)[2]));
        write_loc(stream, locs->items + instr->as.copy_from_ref.src_offset_index);
        write_cstr(stream, "\n");
        fprintf(stream, "  mov "STR_FMT",%u\n",
                STR_ARG(get_temp_regs(index_size)[0]),
                instr->as.copy_from_ref.src_target_size);
        fprintf(stream, "  mul "STR_FMT"\n", STR_ARG(get_temp_regs(index_size)[0]));
      }
    }
    if (!*data_uninit_opt)
      ensure_in_reg(stream, src_loc, 0, !instr->as.copy_from_ref.deref);

    if (dest_loc->size <= 8 ||
        instr->as.copy_from_ref.take_ref) {
      if (instr->as.copy_from_ref.take_ref)
        write_cstr(stream, "  lea ");
      else
        write_cstr(stream, "  mov ");
      write_loc_ensure_in_reg(stream, dest_loc, 0);
      write_cstr(stream, ",");
      if (!instr->as.copy_from_ref.take_ref)
        write_str(stream, get_mem_prefix(instr->as.copy_from_ref.src_target_size));
      write_cstr(stream, "[");
      if (*data_uninit_opt) {
        if (instr[-1].kind == InstrKindStoreData)
          fprintf(stream, "data_%u", instr[-1].as.store_data.data_index);
        else if (instr[-1].kind == InstrKindStoreUninit)
          fprintf(stream, "uninit_%u", instr[-1].as.store_uninit.uninit_index);
      } else {
        write_loc_of_size_ensure_in_reg(stream, src_loc, 8, 0);
      }
      if (instr->as.copy_from_ref.src_offset_index != (u32) -1) {
        write_cstr(stream, "+");
        if (is_valid_index_mul(dest_loc->size)) {
          write_loc_of_size_ensure_in_reg(stream, locs->items + instr->as.copy_from_ref.src_offset_index, 8, 2);
          fprintf(stream, "*%u", instr->as.copy_from_ref.src_target_size);
        } else {
          write_str(stream, get_temp_regs(8)[2]);
        }
      }
      write_cstr(stream, "]\n");

      if (dest_loc->value < 0) {
        write_cstr(stream, "  mov ");
        write_loc(stream, dest_loc);
        write_cstr(stream, ",");
        if (instr->as.copy_from_ref.take_ref)
          write_str(stream, get_temp_regs(8)[0]);
        else
          write_str(stream, get_temp_regs(dest_loc->size)[0]);
        write_cstr(stream, "\n");
      }
    } else {
      write_cstr(stream, "  lea ");
      write_str(stream, get_temp_regs(8)[0]);
      write_cstr(stream, ",[");
      if (*data_uninit_opt) {
        if (instr[-1].kind == InstrKindStoreData)
          fprintf(stream, "data_%u", instr[-1].as.store_data.data_index);
        else if (instr[-1].kind == InstrKindStoreUninit)
          fprintf(stream, "uninit_%u", instr[-1].as.store_uninit.uninit_index);
      } else {
        write_loc_of_size_ensure_in_reg(stream, src_loc, 8, 0);
      }
      if (instr->as.copy_from_ref.src_offset_index != (u32) -1) {
        write_cstr(stream, "+");
        if (is_valid_index_mul(dest_loc->size)) {
          write_loc_of_size_ensure_in_reg(stream, locs->items + instr->as.copy_from_ref.src_offset_index, 8, 2);
          fprintf(stream, "*%u", instr->as.copy_from_ref.src_target_size);
        } else {
          write_str(stream, get_temp_regs(8)[2]);
        }
      }
      write_cstr(stream, "]\n");

      u32 size = 0;
      while (size < instr->as.copy_from_ref.src_target_size) {
        u32 part_size = 8;
        if (size + part_size > instr->as.copy_from_ref.src_target_size)
          part_size = instr->as.copy_from_ref.src_target_size - size;

        fprintf(stream, "  mov "STR_FMT",["STR_FMT"+%u]\n",
                STR_ARG(get_temp_regs(part_size)[1]),
                STR_ARG(get_temp_regs(8)[0]), size);
        write_cstr(stream, "  mov ");
        write_loc_part_of_size(stream, dest_loc, size, part_size);
        write_cstr(stream, ",");
        write_str(stream, get_temp_regs(part_size)[1]);
        write_cstr(stream, "\n");

        size += part_size;
      }
    }

    *data_uninit_opt = false;
  } break;

  case InstrKindInlineAsm: {
    write_cstr(stream, "  ");
    for (u32 i = 0; i < instr->as.inline_asm.segments.len; ++i) {
      AsmSegment *segment = instr->as.inline_asm.segments.items + i;

      if (segment->kind == AsmSegmentKindStr)
        write_str(stream, segment->value);
      else
        write_loc(stream, locs->items + segment->index);
    }
    fputc('\n', stream);
  } break;

  case InstrKindStoreData: {
    locs->items[instr->as.store_data.index].kind = ValueKindUnsigned;

    if (locs->items[instr->as.store_data.index].uses == 2 &&
        index + 1 < instrs->len &&
        !instr[1].has_label &&
        ((instr[1].kind == InstrKindCopyToRef &&
          instr[1].as.copy_to_ref.dest_index ==
          instr->as.store_data.index) ||
         (instr[1].kind == InstrKindCopyFromRef &&
          instr[1].as.copy_from_ref.src_index ==
          instr->as.store_data.index) ||
         (instr[1].kind == InstrKindCopyToRefFixed &&
          instr[1].as.copy_to_ref_fixed.dest_index ==
          instr->as.store_data.index) ||
         (instr[1].kind == InstrKindCopyFromRefFixed &&
          instr[1].as.copy_from_ref_fixed.src_index ==
          instr->as.store_data.index))) {
      *data_uninit_opt = true;
    } else {
      write_cstr(stream, "  lea ");
      write_loc_ensure_in_reg(stream, locs->items + instr->as.store_data.index, 0);
      write_cstr(stream, ",");
      write_str(stream, get_mem_prefix(8));
      fprintf(stream, "[data_%u]\n", instr->as.store_data.data_index);

      if (locs->items[instr->as.store_data.index].value < 0) {
        write_cstr(stream, "  mov ");
        write_loc(stream, locs->items + instr->as.store_data.index);
        write_cstr(stream, ",");
        write_str(stream, get_temp_regs(locs->items[instr->as.store_data.index].size)[0]);
        write_cstr(stream, "\n");
      }
    }
  } break;

  case InstrKindConvert: {
    locs->items[instr->as.convert.dest_index].kind = instr->as.convert.dest_kind;

    u32 dest_size = instr->as.convert.dest_size;
    ValueKind src_kind = locs->items[instr->as.convert.src_index].kind;
    u32 src_size = locs->items[instr->as.convert.src_index].size;

    if (locs->items[instr->as.convert.src_index].has_imm_value) {
      write_cstr(stream, "  mov ");
      write_loc(stream, locs->items + instr->as.convert.dest_index);
      write_cstr(stream, ",");
      write_loc(stream, locs->items + instr->as.convert.src_index);
      write_cstr(stream, "\n");

      break;
    }

    bool needs_convertation = dest_size != src_size && dest_size <= 8 &&
                              src_size <= 8 && dest_size > src_size;

    if (needs_convertation) {
      if (src_kind == ValueKindSigned) {
        if (dest_size == 2 && src_size == 1)
          write_cstr(stream, "  movsx ");
        else if (dest_size == 4 && src_size == 1)
          write_cstr(stream, "  movsx ");
        else if (dest_size == 8 && src_size == 1)
          write_cstr(stream, "  movsx ");
        else if (dest_size == 4 && src_size == 2)
          write_cstr(stream, "  movsx ");
        else if (dest_size == 8 && src_size == 2)
          write_cstr(stream, "  movsx ");
        else if (dest_size == 8 && src_size == 4)
          write_cstr(stream, "  movsxd ");
      } else {
        if (dest_size == 2 && src_size == 1)
          write_cstr(stream, "  movzx ");
        else if (dest_size == 4 && src_size == 1)
          write_cstr(stream, "  movzx ");
        else if (dest_size == 8 && src_size == 1)
          write_cstr(stream, "  movzx ");
        else if (dest_size == 4 && src_size == 2)
          write_cstr(stream, "  movzx ");
        else if (dest_size == 8 && src_size == 2)
          write_cstr(stream, "  movzx ");
        else if (dest_size == 8 && src_size == 4)
          write_cstr(stream, "  mov ");
      }
    } else if (locs->items[instr->as.convert.dest_index].value !=
               locs->items[instr->as.convert.src_index].value) {
      write_cstr(stream, "  mov ");
    }

    if (needs_convertation ||
        locs->items[instr->as.convert.dest_index].value !=
        locs->items[instr->as.convert.src_index].value) {
      if (!needs_convertation ||
          (dest_size == 8 &&
           src_size == 4 &&
           src_kind == ValueKindUnsigned))
        write_loc_of_size_ensure_in_reg(stream, locs->items + instr->as.convert.dest_index, src_size, 0);
      else
        write_loc_ensure_in_reg(stream, locs->items + instr->as.convert.dest_index, 0);
      write_cstr(stream, ",");
      write_loc(stream, locs->items + instr->as.convert.src_index);
      write_cstr(stream, "\n");

      if (locs->items[instr->as.convert.dest_index].value < 0) {
        write_cstr(stream, "  mov ");
        write_loc(stream, locs->items + instr->as.convert.dest_index);
        write_cstr(stream, ",");
        write_str(stream, get_temp_regs(locs->items[instr->as.convert.dest_index].size)[0]);
        write_cstr(stream, "\n");
      }
    }
  } break;

  case InstrKindCopyToRefFixed: {
    VarLoc *dest_loc = locs->items + instr->as.copy_to_ref_fixed.dest_index;
    VarLoc *src_loc = locs->items + instr->as.copy_to_ref_fixed.src_index;

    i32 offset = instr->as.copy_to_ref_fixed.dest_offset;
    bool deref =
      instr->as.copy_to_ref_fixed.deref ||
      offset != 0 || src_loc->size > 8;

    if (src_loc->size <= 8) {
      if (deref) {
        bool opt = dest_loc->value < 0 && !instr->as.copy_to_ref_fixed.deref;
        if (!*data_uninit_opt && !opt)
          ensure_in_reg_of_size(stream, dest_loc, 8, 0, false);
        ensure_in_reg(stream, src_loc, 1, false);

        write_cstr(stream, "  mov ");
        if (!instr->as.copy_from_ref.take_ref)
          write_str(stream, get_mem_prefix(src_loc->size));
        write_cstr(stream, "[");
        if (*data_uninit_opt) {
          if (instr[-1].kind == InstrKindStoreData)
            fprintf(stream, "data_%u+%u],", instr[-1].as.store_data.data_index, offset);
          else if (instr[-1].kind == InstrKindStoreUninit)
            fprintf(stream, "uninit_%u+%u],", instr[-1].as.store_uninit.uninit_index, offset);
        } else {
          if (opt) {
            if (dest_loc->is_arg)
              fprintf(stream, "rbp+%d],", -dest_loc->value + offset);
            else
              fprintf(stream, "rbp-%d],", -dest_loc->value - offset);
          } else {
            write_loc_of_size_ensure_in_reg(stream, dest_loc, 8, 0);
            if (offset >= 0)
              fprintf(stream, "+%d],", offset);
            else
              fprintf(stream, "-%d],", -offset);
          }
        }
        write_loc_ensure_in_reg(stream, src_loc, 1);
        write_cstr(stream, "\n");
      } else {
        u32 size = src_loc->size;
        ensure_in_reg(stream, src_loc, 1, false);

        write_cstr(stream, "  mov ");
        write_loc_of_size(stream, dest_loc, size);
        write_cstr(stream, ",");
        write_loc_ensure_in_reg(stream, src_loc, 1);
        write_cstr(stream, "\n");
      }
    } else {
      u32 size = 0;
      while (size < src_loc->size) {
        u32 part_size = 8;
        if (size + part_size > src_loc->size)
          part_size = src_loc->size - size;

        fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(part_size)[0]));
        write_loc_part_of_size(stream, src_loc, size, part_size);
        write_cstr(stream, "\n");
        write_cstr(stream, "  mov ");
        if (*data_uninit_opt) {
          if (instr[-1].kind == InstrKindStoreData)
            fprintf(stream, "[data_%u+%u]", instr[-1].as.store_data.data_index, size + offset);
          else if (instr[-1].kind == InstrKindStoreUninit)
            fprintf(stream, "[uninit_%u+%u]", instr[-1].as.store_uninit.uninit_index, size + offset);
        } else {
          write_loc_part_of_size(stream, dest_loc, size + offset, part_size);
        }
        write_cstr(stream, ",");
        write_str(stream, get_temp_regs(part_size)[0]);
        write_cstr(stream, "\n");

        size += part_size;
      }
    }

    *data_uninit_opt = false;
  } break;

  case InstrKindCopyFromRefFixed: {
    VarLoc *dest_loc = locs->items + instr->as.copy_from_ref_fixed.dest_index;
    VarLoc *src_loc = locs->items + instr->as.copy_from_ref_fixed.src_index;

    dest_loc->kind = instr->as.copy_from_ref_fixed.src_target_kind;

    i32 offset = instr->as.copy_from_ref_fixed.src_offset;
    bool deref =
      instr->as.copy_from_ref_fixed.deref ||
      offset != 0 || dest_loc->size > 8;

    if (dest_loc->size <= 8 ||
        instr->as.copy_from_ref_fixed.take_ref) {
      if (deref) {
        bool opt = src_loc->value < 0 && !instr->as.copy_from_ref_fixed.deref;
        if (!*data_uninit_opt && !opt)
          ensure_in_reg_of_size(stream, src_loc, 8, 1, false);

        if (instr->as.copy_from_ref_fixed.take_ref)
          write_cstr(stream, "  lea ");
        else
          write_cstr(stream, "  mov ");

        write_loc_ensure_in_reg(stream, dest_loc, 0);
        write_cstr(stream, ",");
        if (!instr->as.copy_from_ref_fixed.take_ref)
          write_str(stream, get_mem_prefix(instr->as.copy_from_ref_fixed.src_target_size));
        write_cstr(stream, "[");
        if (*data_uninit_opt) {
          if (instr[-1].kind == InstrKindStoreData)
            fprintf(stream, "data_%u+%u]\n", instr[-1].as.store_data.data_index, offset);
          else if (instr[-1].kind == InstrKindStoreUninit)
            fprintf(stream, "uninit_%u+%u]\n", instr[-1].as.store_uninit.uninit_index, offset);
        } else {
          if (opt) {
            if (src_loc->is_arg)
              fprintf(stream, "rbp+%d]\n", -src_loc->value + offset);
            else
              fprintf(stream, "rbp-%d]\n", -src_loc->value - offset);
          } else {
            write_loc_of_size_ensure_in_reg(stream, src_loc, 8, 1);
            if (offset >= 0)
              fprintf(stream, "+%d]\n", offset);
            else
              fprintf(stream, "-%d]\n", -offset);
          }
        }

        if (dest_loc->value < 0) {
          write_cstr(stream, "  mov ");
          write_loc(stream, dest_loc);
          write_cstr(stream, ",");
          if (instr->as.copy_from_ref_fixed.take_ref)
            write_str(stream, get_temp_regs(8)[0]);
          else
            write_str(stream, get_temp_regs(dest_loc->size)[0]);
          write_cstr(stream, "\n");
        }
      } else {
        u32 size = dest_loc->size;

        if (instr->as.copy_from_ref_fixed.take_ref)
          write_cstr(stream, "  lea ");
        else
          write_cstr(stream, "  mov ");
        write_loc_ensure_in_reg(stream, dest_loc, 0);
        write_cstr(stream, ",");
        write_loc_of_size(stream, src_loc, size);
        write_cstr(stream, "\n");

        if (dest_loc->value < 0) {
          write_cstr(stream, "  mov ");
          write_loc(stream, dest_loc);
          write_cstr(stream, ",");
          if (instr->as.copy_from_ref_fixed.take_ref)
            write_str(stream, get_temp_regs(8)[0]);
          else
            write_str(stream, get_temp_regs(dest_loc->size)[0]);
          write_cstr(stream, "\n");
        }
      }
    } else {
      u32 size = 0;
      while (size < instr->as.copy_from_ref_fixed.src_target_size) {
        u32 part_size = 8;
        if (size + part_size > instr->as.copy_from_ref_fixed.src_target_size)
          part_size = instr->as.copy_from_ref_fixed.src_target_size - size;

        fprintf(stream, "  mov "STR_FMT",", STR_ARG(get_temp_regs(part_size)[0]));
        if (*data_uninit_opt) {
          if (instr[-1].kind == InstrKindStoreData)
            fprintf(stream, "[data_%u+%u]", instr[-1].as.store_data.data_index, size + offset);
          else if (instr[-1].kind == InstrKindStoreUninit)
            fprintf(stream, "[uninit_%u+%u]", instr[-1].as.store_uninit.uninit_index, size + offset);
        } else {
          write_loc_part_of_size(stream, src_loc, size + offset, part_size);
        }
        write_cstr(stream, "\n");
        write_cstr(stream, "  mov ");
        write_loc_part_of_size(stream, dest_loc, size, part_size);
        write_cstr(stream, ",");
        write_str(stream, get_temp_regs(part_size)[0]);
        write_cstr(stream, "\n");

        size += part_size;
      }
    }

    *data_uninit_opt = false;
  } break;

  case InstrKindRefProc: {
    locs->items[instr->as.ref_proc.dest_index].kind = ValueKindUnsigned;

    write_cstr(stream, "  lea ");
    write_loc_ensure_in_reg(stream, locs->items + instr->as.ref_proc.dest_index, 0);
    write_cstr(stream, ",");
    write_str(stream, get_mem_prefix(8));
    write_cstr(stream, "[");
    write_str(stream, instr->as.ref_proc.proc_name);
    write_cstr(stream, "]\n");

    if (locs->items[instr->as.ref_proc.dest_index].value < 0) {
      write_cstr(stream, "  mov ");
      write_loc(stream, locs->items + instr->as.ref_proc.dest_index);
      write_cstr(stream, ",");
      write_str(stream, get_temp_regs(8)[0]);
      write_cstr(stream, "\n");
    }
  } break;

  case InstrKindStoreUninit: {
    locs->items[instr->as.store_uninit.index].kind = ValueKindUnsigned;

    if (locs->items[instr->as.store_uninit.index].uses == 2 &&
        index + 1 < instrs->len &&
        !instr[1].has_label &&
        ((instr[1].kind == InstrKindCopyToRef &&
          instr[1].as.copy_to_ref.dest_index ==
          instr->as.store_uninit.index) ||
         (instr[1].kind == InstrKindCopyFromRef &&
          instr[1].as.copy_from_ref.src_index ==
          instr->as.store_uninit.index) ||
         (instr[1].kind == InstrKindCopyToRefFixed &&
          instr[1].as.copy_to_ref_fixed.dest_index ==
          instr->as.store_uninit.index) ||
         (instr[1].kind == InstrKindCopyFromRefFixed &&
          instr[1].as.copy_from_ref_fixed.src_index ==
          instr->as.store_uninit.index))) {
      *data_uninit_opt = true;
    } else {
      write_cstr(stream, "  lea ");
      write_loc_ensure_in_reg(stream, locs->items + instr->as.store_uninit.index, 0);
      write_cstr(stream, ",");
      write_str(stream, get_mem_prefix(8));
      fprintf(stream, "[uninit_%u]\n", instr->as.store_uninit.uninit_index);

      if (locs->items[instr->as.store_uninit.index].value < 0) {
        write_cstr(stream, "  mov ");
        write_loc(stream, locs->items + instr->as.store_uninit.index);
        write_cstr(stream, ",");
        write_str(stream, get_temp_regs(locs->items[instr->as.store_uninit.index].size)[0]);
        write_cstr(stream, "\n");
      }
    }
  } break;

  case InstrKindNot: {
    VarLoc *dest_loc = locs->items + instr->as.not.dest_index;
    VarLoc *src_loc = locs->items + instr->as.not.src_index;

    dest_loc->kind = src_loc->kind;

    ensure_not_imm(stream, src_loc, 0);

    write_cstr(stream, "  cmp ");
    write_loc_ensure_not_imm(stream, src_loc, 0);
    write_cstr(stream, ",0\n");

    if (dest_loc->size > 1) {
      write_cstr(stream, "  mov ");
      write_loc(stream, dest_loc);
      write_cstr(stream, ",0\n");
    }

    write_cstr(stream, "  sete ");
    write_loc_of_size(stream, dest_loc, 1);
    write_cstr(stream, "\n");
  } break;
  }
}

void write_ir_as_asm_yasm_x86_64(FILE *stream, Ir *ir, bool debug) {
  bool has_main = false;

  for (u32 i = 0; i < ir->procs.len; ++i) {
    if (str_eq(ir->procs.items[i].name, STR_LIT("main"))) {
      has_main = true;
      break;
    }
  }

  write_cstr(stream, "section '.text'\n");
  if (has_main) {
    write_cstr(stream, "global _start\n");
    write_cstr(stream, "_start:\n");
    write_cstr(stream, "  lea rsi,[rsp+8]\n");
    write_cstr(stream, "  mov rdi,[rsp]\n");
    write_cstr(stream, "  call $main\n");
    write_cstr(stream, "  mov rdi,rax\n");
    write_cstr(stream, "  mov rax,60\n");
    write_cstr(stream, "  syscall\n");
  }

  VarLocs locs = {0};

  for (u32 i = 0; i < ir->procs.len; ++i) {
    Proc *proc = ir->procs.items + i;

    bool has_nested_call = get_have_function_call(&proc->instrs);
    bool instrs_clutter_second_return_reg = false;
    if (proc->args.len >= 3) {
      instrs_clutter_second_return_reg =
        clutter_reg(&proc->instrs, clutters_second_return_reg_x86_64);
      if (instrs_clutter_second_return_reg)
        locs.items[2].is_arg = false;
    }

    u32 return_size_args_offset = proc->return_size > 16;

    u32 target_cap = proc->args.len;
    if (locs.cap < target_cap) {
      u32 new_cap = locs.cap;
      if (new_cap < target_cap)
        new_cap = target_cap;
      if (locs.items)
        locs.items = realloc(locs.items, new_cap * sizeof(VarLoc));
      else
        locs.items = malloc(new_cap * sizeof(VarLoc));
      memset(locs.items + locs.cap, 0, (new_cap - locs.cap) * sizeof(VarLoc));
      locs.cap = new_cap;
    }

    SpaceUsed args_space = {0};
    args_space.stack_size = ARGS_STACK_OFFSET;
    args_space.regs += return_size_args_offset;

    bool has_stack_args = false;

    for (u32 j = 0; j < proc->args.len; ++j) {
      u32 size = proc->args.items[j].size;
      i64 value;
      if (size <= 8) {
        if (args_space.regs < ARRAY_LEN(arg_regs8)) {
          value = args_space.regs++;
        } else {
          value = -args_space.stack_size;
          args_space.stack_size += size;
          has_stack_args = true;
        }
      } else if (size == 16) {
        if (args_space.regs + 1 < ARRAY_LEN(arg_regs8)) {
          value = args_space.regs;
          args_space.regs += 2;
        } else {
          value = -args_space.stack_size;
          args_space.stack_size += size;
          has_stack_args = true;
        }
      } else {
        value = -args_space.stack_size;
        args_space.stack_size += size;
        has_stack_args = true;
      }

      bool is_arg =
        !has_nested_call ||
        (size > 8 && size != 16) ||
        args_space.regs >= ARRAY_LEN(arg_regs8);
      VarLoc loc = {
        value, proc->args.items[j].kind, size <= 8 ? 8 : size,
        0, 0, 0, false, is_arg, false, 0, false,
      };
      locs.items[j] = loc;
    }

    opt_before_var_locs(proc);

    add_var_locs(&locs, proc);
    promote_lifetimes_of_pre_loop_vars_to_ends_of_loops(proc, &locs);

    opt_after_var_locs(proc, &locs);

    SpaceUsed space_used = var_locs_set_values(&locs, ARRAY_LEN(scratch_regs8),
                                               Arch_X86_64);
    u32 total_space_used = DEFAULT_STACK_SIZE + space_used.regs * 8 +
                                                space_used.stack_size;

    for (u32 j = 0; j < proc->args.len; ++j)
      locs.items[j].size = proc->args.items[j].size;

    if (debug)
      proc_print(proc, &locs);

    write_cstr(stream, "global $");
    write_str(stream, proc->name);
    write_cstr(stream, "\n");
    write_cstr(stream, "$");
    write_str(stream, proc->name);
    write_cstr(stream, ":\n");

    space_used.stack_size =
      align(space_used.stack_size + space_used.regs * 8, 16) -
      space_used.regs * 8;

    if (has_nested_call ||
        has_stack_args ||
        space_used.stack_size > 0 ||
        proc->args.len > ARRAY_LEN(arg_regs8)) {
      write_cstr(stream, "  push rbp\n");
      write_cstr(stream, "  mov rbp,rsp\n");
    }

    if (space_used.stack_size > 0)
      fprintf(stream, "  sub rsp,%u\n", space_used.stack_size);

    for (u32 j = 0; j < space_used.regs; ++j)
      fprintf(stream, "  push "STR_FMT"\n", STR_ARG(scratch_regs8[j]));

    write_cstr(stream, ".begin:\n");

    if (has_nested_call || instrs_clutter_second_return_reg) {
      u32 arg_reg = 0;

      if (return_size_args_offset) {
        write_cstr(stream, "  mov ");
        write_loc_of_size(stream, locs.items, 8);
        write_cstr(stream, ",");
        write_str(stream, arg_regs8[arg_reg++]);
        write_cstr(stream, "\n");
      }

      for (u32 j = 0; j < proc->args.len; ++j) {
        VarLoc *loc = locs.items + j;

        if (loc->is_arg || loc->uses == 0) {
          arg_reg++;
          continue;
        }

        if (loc->size <= 8) {
          write_cstr(stream, "  mov ");
          write_loc_of_size(stream, loc, 8);
          write_cstr(stream, ",");
          write_str(stream, arg_regs8[arg_reg++]);
          write_cstr(stream, "\n");
        } else if (loc->size == 16) {
          write_cstr(stream, "  mov ");
          write_loc_part_of_size(stream, loc, 0, 8);
          write_cstr(stream, ",");
          write_str(stream, get_arg_regs(8)[arg_reg++]);
          write_cstr(stream, "\n");

          write_cstr(stream, "  mov ");
          write_loc_part_of_size(stream, loc, 8, 8);
          write_cstr(stream, ",");
          write_str(stream, get_arg_regs(8)[arg_reg++]);
          write_cstr(stream, "\n");
        }
      }
    }

    JumpOpt jump_opt = {0};
    bool data_uninit_opt = false;

    for (u32 j = 0; j < proc->instrs.len; ++j) {
      if (proc->instrs.items[j].has_label)
        fprintf(stream, ".l%u:\n", j);
      if (proc->instrs.items[j].has_label ||
          proc->instrs.items[j].kind == InstrKindCopyToRef ||
          proc->instrs.items[j].kind == InstrKindCopyToRefFixed)
        for (u32 k = 0; k < locs.cap; ++k)
          locs.items[k].has_imm_value = false;
      write_instr(stream, proc, &proc->instrs, j, &locs, &jump_opt,
                  &data_uninit_opt, proc->name, total_space_used, ir);
    }

    if (proc->instrs.items[proc->instrs.len].has_label)
      fprintf(stream, ".l%u:\n", proc->instrs.len);

    write_cstr(stream, ".end:\n");

    bool last_instrs_clutter_first_return_reg =
      clutter_reg(&proc->last_instrs, clutters_first_return_reg_x86_64);
    if (last_instrs_clutter_first_return_reg)
      write_cstr(stream, "  push rax\n");

    jump_opt = (JumpOpt) {0};
    data_uninit_opt = false;

    for (u32 j = 0; j < proc->last_instrs.len; ++j) {
      if (proc->last_instrs.items[j].has_label)
        fprintf(stream, ".l%u:\n", j + proc->instrs.len);
      if (proc->last_instrs.items[j].has_label ||
          proc->last_instrs.items[j].kind == InstrKindCopyToRef ||
          proc->last_instrs.items[j].kind == InstrKindCopyToRefFixed)
        for (u32 k = 0; k < locs.cap; ++k)
          locs.items[k].has_imm_value = false;
      write_instr(stream, proc, &proc->last_instrs, j, &locs, &jump_opt,
                  &data_uninit_opt, proc->name, total_space_used, ir);
    }

    if (proc->last_instrs.items[proc->last_instrs.len].has_label)
      fprintf(stream, ".l%u:\n", proc->last_instrs.len + proc->instrs.len);

    if (last_instrs_clutter_first_return_reg)
      write_cstr(stream, "  pop rax\n");

    for (u32 i = space_used.regs; i > 0; --i)
      fprintf(stream, "  pop "STR_FMT"\n", STR_ARG(scratch_regs8[i - 1]));

    if (space_used.stack_size > 0)
      fprintf(stream, "  add rsp,%u\n", space_used.stack_size);

    if (has_nested_call ||
        has_stack_args ||
        space_used.stack_size > 0 ||
        proc->args.len > ARRAY_LEN(arg_regs8))
      write_cstr(stream, "  leave\n");

    write_cstr(stream, "  ret\n");

    memset(locs.items, 0, locs.cap * sizeof(VarLoc));
  }

  if (locs.items)
    free(locs.items);

  for (u32 i = 0; i < ir->imports.len; ++i)
    fprintf(stream, "extern $"STR_FMT"\n", STR_ARG(ir->imports.items[i].name));

  if (ir->data.len > 0)
    write_cstr(stream, "section '.data'\n");

  for (u32 i = 0; i < ir->data.len; ++i) {
    DataEntry *entry = ir->data.items + i;

    fprintf(stream, "data_%u: db ", i);
    for (u32 j = 0; j < entry->len; ++j) {
      if (j > 0)
        fputc(',', stream);
      fprintf(stream, "%u", entry->data[j]);
    }
    fputc('\n', stream);
  }

  if (ir->uninits.len > 0)
    write_cstr(stream, "section '.bss'\n");

  for (u32 i = 0; i < ir->uninits.len; ++i)
    fprintf(stream, "uninit_%u: resb %u\n", i, ir->uninits.items[i].size);
}
