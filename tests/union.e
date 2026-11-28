union Foo
  a: s64,
  b: s64,
end

proc main() -> s64
  let foo = Foo~a = 13
  retval foo.b
end
