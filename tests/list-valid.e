use libe::list

proc main() -> s64
  let list = list::list<:s64:>()
  list::push<:s64:>(&list, 13)
  retval list.items[0]
end
