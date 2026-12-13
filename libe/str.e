use mem

struct String
  data: &u8,
  len: u32,
end

proc string() -> String
  retval String:
    data = null,
    len = 0,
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

proc copy(self: &String) -> String
  let result = String:
    data = mem::alloc(self.len as u64),
    len = self.len,
  end
  mem::copy(result.data, self.data, result.len as u64)
  retval result
end

# concat

proc concat(a: &u8, a_len: u32, b: &u8, b_len: u32) -> String
  let len = a_len + b_len
  let data = mem::alloc(len as u64 + 1)
  mem::copy(data,                a, a_len as u64)
  mem::copy(data + a_len as u64, b, b_len as u64)
  data[len as u64] = 0
  retval String:
    data = data,
    len = len,
  end
end

proc concat(a: str, b: str) -> String
  retval concat(a.data, a.len, b.data, b.len)
end

proc concat(a: str, b: &String) -> String
  retval concat(a.data, a.len, b.data, b.len)
end

proc concat(a: &String, b: str) -> String
  retval concat(a.data, a.len, b.data, b.len)
end

proc concat(a: &String, b: &String) -> String
  retval concat(a.data, a.len, b.data, b.len)
end

proc concat(a: str, b: &u8) -> String
  retval concat(a.data, a.len, b, cstr_len(b))
end

proc concat(a: &String, b: &u8) -> String
  retval concat(a.data, a.len, b, cstr_len(b))
end

proc concat(a: &u8, b: str) -> String
  retval concat(a, cstr_len(a), b.data, b.len)
end

proc concat(a: &u8, b: &String) -> String
  retval concat(a, cstr_len(a), b.data, b.len)
end

# eq

proc eq(a: &u8, a_len: u32, b: &u8, b_len: u32) -> bool
  if a_len != b_len
    retval false
  end

  let i = 0 as u32
  while i < a_len
    if a[i] != b[i]
      retval false
    end
    i = i + 1
  end

  retval true
end

proc eq(a: str, b: str) -> bool
  retval eq(a.data, a.len, b.data, b.len)
end

proc eq(a: str, b: &String) -> bool
  retval eq(a.data, a.len, b.data, b.len)
end

proc eq(a: &String, b: str) -> bool
  retval eq(a.data, a.len, b.data, b.len)
end

proc eq(a: &String, b: &String) -> bool
  retval eq(a.data, a.len, b.data, b.len)
end

proc eq(a: str, b: &u8) -> bool
  retval eq(a.data, a.len, b, cstr_len(b))
end

proc eq(a: &String, b: &u8) -> bool
  retval eq(a.data, a.len, b, cstr_len(b))
end

proc eq(a: &u8, b: str) -> bool
  retval eq(a, cstr_len(a), b.data, b.len)
end

proc eq(a: &u8, b: &String) -> bool
  retval eq(a, cstr_len(a), b.data, b.len)
end

# ends_with

proc ends_with(a: &u8, a_len: u32, b: &u8, b_len: u32) -> bool
  if a_len < b_len
    retval false
  end

  let i = 0 as u32
  while i < b_len
    if a[i + a_len - b_len] != b[i]
      retval false
    end
    i = i + 1
  end

  retval true
end

proc ends_with(a: str, b: str) -> bool
  retval ends_with(a.data, a.len, b.data, b.len)
end

proc ends_with(a: str, b: &String) -> bool
  retval ends_with(a.data, a.len, b.data, b.len)
end

proc ends_with(a: &String, b: str) -> bool
  retval ends_with(a.data, a.len, b.data, b.len)
end

proc ends_with(a: &String, b: &String) -> bool
  retval ends_with(a.data, a.len, b.data, b.len)
end

proc ends_with(a: str, b: &u8) -> bool
  retval ends_with(a.data, a.len, b, cstr_len(b))
end

proc ends_with(a: &String, b: &u8) -> bool
  retval ends_with(a.data, a.len, b, cstr_len(b))
end

proc ends_with(a: &u8, b: str) -> bool
  retval ends_with(a, cstr_len(a), b.data, b.len)
end

proc ends_with(a: &u8, b: &String) -> bool
  retval ends_with(a, cstr_len(a), b.data, b.len)
end

proc cstr_len(str: &u8) -> u32
  let len = 0 as u32
  while str[len]
    len = len + 1
  end
  retval len
end
