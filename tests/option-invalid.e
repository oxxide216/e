enum Option: u8
  None,
  Some,
end

proc main() -> s64
  retval Option~None + Option~Some
end
