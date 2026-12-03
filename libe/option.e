enum OptionKind
  None,
  Some,
end

struct Option<:T:>
  kind: OptionKind,
  value: T,
end

proc some<:T:>(value: T) -> Option<:T:>
  retval Option<:T:>:
    kind = OptionKind~Some,
    value = value,
  end
end

proc none<:T:>() -> Option<:T:>
  retval Option<:T:>:
    kind = OptionKind~None,
  end
end

proc drop<:T:>(self: &Option<:T:>)
  if self.kind == OptionKind~Some
    drop(&self.value)
  end
end
