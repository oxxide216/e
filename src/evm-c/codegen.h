#ifndef CODEGEN_H
#define CODEGEN_H

#include "evm/ir.h"
#include "arena.h"

typedef struct {
  // value >= 0 means register, < 0 means stack
  i32       value;
  ValueKind kind;
  u32       size;
  u32       uses;
  // Lifetime af a variable
  u32       begin;
  u32       end;
  bool      is_stack_only;
  bool      is_arg;
  bool      has_imm_value;
  i64       imm_value;
  bool      is_ret;
} VarLoc;

typedef struct {
  VarLoc *items;
  u32     cap;
} VarLocs;

typedef Da(VarLoc *) VarLocRefs;

typedef struct {
  u32 regs;
  u32 stack_size;
} SpaceUsed;

typedef struct {
  i32 pos;
  u32 size;
} StackLoc;

typedef Da(StackLoc) StackLocs;

typedef struct {
  SpaceUsed  space_used;
  VarLocRefs refs;
  StackLocs  used_stack_locs;
  Arch       arch;
} Allocator;

void      add_var_locs(VarLocs *locs, Proc *proc);
SpaceUsed var_locs_set_values(VarLocs *locs, u32 scratch_regs_len, Arch arch);
void      promote_lifetimes_of_pre_loop_vars_to_ends_of_loops(Proc *proc, VarLocs *locs);

void write_ir_as_asm_yasm_x86_64(FILE *stream, Ir *ir, bool debug);

#endif // CODEGEN_H
