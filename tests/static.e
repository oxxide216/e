static global: s64

proc main() -> s64
  global = 4
  retval *&global
end
