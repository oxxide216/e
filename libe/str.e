use mem

struct String
  data: &u8,
  len: u32,
end

proc string() -> String
  retval String:
    data = null,
    len = 0 as u32,
  end
end

proc string(data: &u8, len: u32) -> String
  retval String:
    data = data,
    len = len,
  end
end

proc string(data: &u8) -> String
  retval String:
    data = data,
    len = cstr_len(data),
  end
end

proc drop(self: &String)
  if self.data != null
    mem::free(self.data)
  end
end

proc cstr_len(str: &u8) -> u32
  let len = 0 as u32
  while str[len]
    len = len + 1 as u32
  end
  retval len
end
