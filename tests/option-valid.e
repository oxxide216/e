enum Option: u8
  None,
  Some,
end

proc main() -> s64
  retval Option~None as s64 + Option~Some as s64
end
