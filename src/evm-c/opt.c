#include "opt.h"
#include "utils.h"

typedef struct {
  u32 dest;
  u32 src;
  u32 instr_index;
} CopyProp;

typedef Da(CopyProp) CopyProps;

void opt_merge_derefs(Instrs *instrs) {
  for (u32 i = 0; i + 1 < instrs->len; ++i) {
    Instr *instr = instrs->items + i;

    if (instr->kind == InstrKindCopyFromRefFixed &&
        !instr->as.copy_from_ref_fixed.deref &&
        instr->as.copy_from_ref_fixed.take_ref &&
        !instr[1].has_label) {
      if (instr[1].kind == InstrKindCopyToRefFixed &&
          instr[1].as.copy_to_ref_fixed.src_index ==
          instr->as.copy_from_ref_fixed.dest_index) {
        instr[1].as.copy_to_ref_fixed.dest_offset +=
          instr->as.copy_from_ref_fixed.src_offset;
        instr[1].as.copy_to_ref_fixed.src_index =
          instr->as.copy_from_ref_fixed.src_index;
      } else if (instr[1].kind == InstrKindCopyFromRefFixed &&
                 instr[1].as.copy_from_ref_fixed.src_index ==
                 instr->as.copy_from_ref_fixed.dest_index) {
        instr[1].as.copy_from_ref_fixed.src_offset +=
          instr->as.copy_from_ref_fixed.src_offset;
        instr[1].as.copy_from_ref_fixed.src_index =
          instr->as.copy_from_ref_fixed.src_index;
      }
    }
  }
}

void opt_derefs_to_copies(Instrs *instrs, VarLocs *locs) {
  for (u32 i = 0; i < instrs->len; ++i) {
    Instr *instr = instrs->items + i;

    if (instr->kind == InstrKindCopyToRefFixed) {
      if (!instr->as.copy_to_ref_fixed.deref) {
        VarLoc *dest_loc = locs->items + instr->as.copy_to_ref_fixed.dest_index;
        VarLoc *src_loc = locs->items + instr->as.copy_to_ref_fixed.src_index;

        if (instr->as.copy_to_ref_fixed.dest_offset == 0 && dest_loc->size == src_loc->size) {
          Instr new_instr = {
            InstrKindCopy,
            {
              .copy = {
                instr->as.copy_to_ref_fixed.dest_index,
                instr->as.copy_to_ref_fixed.src_index,
              },
            },
            instr->has_label,
          };
          *instr = new_instr;
        }
      }
    } else if (instr->kind == InstrKindCopyFromRefFixed) {
      if (!instr->as.copy_from_ref_fixed.deref &&
          !instr->as.copy_from_ref_fixed.take_ref) {
        VarLoc *dest_loc = locs->items + instr->as.copy_from_ref_fixed.dest_index;
        VarLoc *src_loc = locs->items + instr->as.copy_from_ref_fixed.src_index;

        if (instr->as.copy_from_ref_fixed.src_offset == 0 && dest_loc->size == src_loc->size) {
          Instr new_instr = {
            InstrKindCopy,
            {
              .copy = {
                instr->as.copy_from_ref_fixed.dest_index,
                instr->as.copy_from_ref_fixed.src_index,
              },
            },
            instr->has_label,
          };
          *instr = new_instr;
        }
      }
    }
  }
}

static u32 get_prop_index_by_dest(CopyProps *props, u32 dest) {
  for (u32 i = 0; i < props->len; ++i)
    if (props->items[i].dest == dest)
      return i;

  return (u32) -1;
}

static u32 get_prop_index_by_src(CopyProps *props, u32 src) {
  for (u32 i = 0; i < props->len; ++i)
    if (props->items[i].src == src)
      return i;

  return (u32) -1;
}

static void remove_instr(Instrs *instrs, VarLocs *locs, u32 index) {
  instrs->items[index + 1].has_label |= instrs->items[index].has_label;

  DA_REMOVE_AT(*instrs, index);

  instrs->items[instrs->len].has_label |=
    instrs->items[instrs->len + 1].has_label;

  for (u32 i = 0; i < instrs->len; ++i) {
    Instr *instr = instrs->items + i;

    if (instr->kind == InstrKindJump &&
        instr->as.jump.target > index)
      --instr->as.jump.target;
    else if (instr->kind == InstrKindJumpIf &&
             instr->as.jump_if.target > index)
      --instr->as.jump_if.target;
    else if (instr->kind == InstrKindJumpIfNot &&
             instr->as.jump_if_not.target > index)
      --instr->as.jump_if_not.target;
  }

  for (u32 i = 0; i < locs->cap; ++i) {
    if (locs->items[i].begin > index)
      --locs->items[i].begin;
    if (locs->items[i].end > index)
      --locs->items[i].end;
  }
}

void opt_copy_prop(Instrs *instrs, VarLocs *locs) {
  CopyProps props = {0};

  for (u32 i = 0; i < instrs->len; ++i) {
    Instr *instr = instrs->items + i;

    if (instr->has_label ||
        instr->kind == InstrKindCopyToRef ||
        instr->kind == InstrKindCopyToRefFixed)
      props.len = 0;

    if (instr->kind == InstrKindRef)
      for (u32 j = props.len; j > 0; --j)
        if (props.items[j - 1].dest == instr->as.ref.src_index)
          DA_REMOVE_AT(props, j - 1);

    if (instr->kind != InstrKindRef &&
        (instr->kind != InstrKindCopyFromRef ||
         !instr->as.copy_from_ref.take_ref) &&
        (instr->kind != InstrKindCopyFromRefFixed ||
         !instr->as.copy_from_ref_fixed.take_ref)) {
      u32 j = 0;
      u32 *arg;
      while ((arg = get_nth_arg(instr, j++))) {
        u32 index = get_prop_index_by_dest(&props, *arg);
        if (index != (u32) -1) {
          CopyProp *prop = props.items + index;
          *arg = prop->src;
          locs->items[prop->src].is_stack_only |= locs->items[prop->dest].is_stack_only;
            ++locs->items[prop->src].uses;
          if (locs->items[prop->src].end < i)
            locs->items[prop->src].end = i;
          if (locs->items[prop->dest].uses > 0)
            --locs->items[prop->dest].uses;
        }
      }
    }

    if (props.len > 0) {
      u32 *dest = get_dest(instr);
      if (dest) {
        u32 index;
        while ((index = get_prop_index_by_dest(&props, *dest)) != (u32) -1)
          DA_REMOVE_AT(props, index);
        while ((index = get_prop_index_by_src(&props, *dest)) != (u32) -1)
          DA_REMOVE_AT(props, index);
      }
    }

    if (instr->kind == InstrKindCopy) {
      CopyProp prop = {
        instr->as.copy.dest_index,
        instr->as.copy.src_index,
        i,
      };
      DA_APPEND(props, prop);
    }
  }

  if (props.items)
    free(props.items);
}

void opt_const_prop(Instrs *instrs, VarLocs *locs) {
  CopyProps props = {0};

  for (u32 i = 0; i < instrs->len; ++i) {
    Instr *instr = instrs->items + i;

    if (instr->has_label ||
        instr->kind == InstrKindCopyToRef ||
        instr->kind == InstrKindCopyToRefFixed)
      props.len = 0;

    if (instr->kind == InstrKindRef)
      for (u32 j = props.len; j > 0; --j)
        if (props.items[j - 1].dest == instr->as.ref.src_index)
          DA_REMOVE_AT(props, j - 1);

    if (instr->kind != InstrKindJumpIfNot &&
        instr->kind != InstrKindRef) {
      u32 j = 0;
      u32 *arg;
      while ((arg = get_nth_arg(instr, j++))) {
        u32 index = get_prop_index_by_dest(&props, *arg);
        if (index != (u32) -1) {
          CopyProp *prop = props.items + index;
          if (locs->items[prop->dest].uses > 0)
            --locs->items[prop->dest].uses;
        }
      }
    }

    if (props.len > 0) {
      u32 *dest = get_dest(instr);
      if (dest) {
        u32 index;
        while ((index = get_prop_index_by_dest(&props, *dest)) != (u32) -1)
          DA_REMOVE_AT(props, index);
      }
    }

    if (instr->kind == InstrKindStore) {
      CopyProp prop = { instr->as.copy.dest_index, 0, 0 };
      DA_APPEND(props, prop);
    }
  }

  if (props.items)
    free(props.items);
}

void opt_dce(Instrs *instrs, VarLocs *locs) {
  for (u32 i = 0; i < instrs->len; ++i) {
    Instr *instr = instrs->items + i;

    u32 *dest = get_dest(instr);
    if (dest) {
      if (locs->items[*dest].uses <= 1) {
        if (instr->kind == InstrKindCallAssign) {
          --locs->items[*dest].uses;
          Instr replacement = {
            InstrKindCall,
            {
              .call = {
                instr->as.call_assign.name,
                instr->as.call_assign.arg_indices,
              },
            },
            instr->has_label,
          };
          *instr = replacement;
        } else if (instr->kind == InstrKindCallRefAssign) {
          --locs->items[*dest].uses;
          Instr replacement = {
            InstrKindCallRef,
            {
              .call_ref = {
                instr->as.call_ref_assign.index,
                instr->as.call_ref_assign.arg_indices,
              },
            },
            instr->has_label,
          };
          *instr = replacement;
        } else if (instr->kind != InstrKindStore) {
          --locs->items[*dest].uses;
          remove_instr(instrs, locs, i);
          --i;
        }
      }
    }
  }
}

void opt_before_var_locs(Proc *proc) {
  opt_merge_derefs(&proc->instrs);

  opt_merge_derefs(&proc->last_instrs);
}

void opt_after_var_locs(Proc *proc, VarLocs *locs) {
  opt_derefs_to_copies(&proc->instrs, locs);
  opt_copy_prop(&proc->instrs, locs);
  opt_const_prop(&proc->instrs, locs);
  opt_dce(&proc->instrs, locs);

  opt_derefs_to_copies(&proc->last_instrs, locs);
  opt_copy_prop(&proc->last_instrs, locs);
  opt_const_prop(&proc->last_instrs, locs);
  opt_dce(&proc->last_instrs, locs);
}
