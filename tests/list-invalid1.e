use libe::list

proc main() -> s64
  let list = list::list\s64/()
  list::push\u64/(&list, 13 as u64)

  retval 0
end
