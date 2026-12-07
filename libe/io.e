use unix -> O_RDONLY
use str -> String, string
use mem
use option -> Option, some, none

const STDOUT_BUFFER_CAP = 4096

static stdout_buffer: [u8;; 4096]
static stdout_buffer_len: u64

proc print(str: &u8, len: u32)
  # TODO: fix this when compiler will be fixed
  if *&stdout_buffer_len + len as u64 > STDOUT_BUFFER_CAP as u64
    unix::write(1, (&stdout_buffer) as &u8, *&stdout_buffer_len)
    stdout_buffer_len = 0
  end

  if *&stdout_buffer_len + len as u64 > STDOUT_BUFFER_CAP as u64 ||
     (len > 0 && str[len - 1 as u32] == 10)
    if *&stdout_buffer_len > 0
      unix::write(1, (&stdout_buffer) as &u8, *&stdout_buffer_len)
      stdout_buffer_len = 0
    end
    unix::write(1, str, len as u64)
  else
    mem::copy((&stdout_buffer) as &u8 + *&stdout_buffer_len, str, len as u64)
    stdout_buffer_len = *&stdout_buffer_len + len as u64
  end
end

proc println(str: &u8, len: u32)
  print(str, len)
  print("\n")
end

proc print(str: str)
  print(str.data, str.len)
end

proc println(str: str)
  print(str)
  print("\n")
end

proc print(str: &u8)
  print(str, str::cstr_len(str))
end

proc println(str: &u8)
  print(str)
  print("\n")
end

proc print(str: &String)
  print(str.data, str.len)
end

proc println(str: &String)
  print(str)
  print("\n")
end

proc print(num: s64)
  if num == 0
    print("0")
    ret
  end

  let neg = false
  if num < 0
    neg = true
    num = 0 - num
  end

  let buf = [u8;; 64]
  let len = 0

  while num > 0
    buf[63 - len] = (num % 10 + 48) as u8
    num = num / 10
    len = len + 1
  end

  if neg
    buf[63 - len] = 45
    len = len + 1
  end

  print(&buf[64 - len], len as u32)
end

proc println(num: s64)
  print(num)
  print("\n")
end

proc print(num: u64)
  if num == 0
    print("0")
    ret
  end

  let buf = [u8;; 64]
  let len = 0

  while num > 0
    buf[63 - len] = (num % 10 + 48) as u8
    num = num / 10
    len = len + 1
  end

  print(&buf[64 - len], len as u32)
end

proc println(num: u64)
  print(num)
  print("\n")
end

proc read_file(path: &u8) -> Option<:String:>
  let fs = unix::FileStat: end
  if unix::stat(path, &fs) < 0
    retval none<:String:>()
  end

  let fd = unix::open(path, O_RDONLY as s32, 0 as s32)
  if fd < 0
    retval none<:String:>()
  end

  let result = mem::alloc(fs.st_size as u64 + 1 as u64)
  if result == null
    retval none<:String:>()
  end

  unix::read(fd, result, fs.st_size as u64)
  result[fs.st_size as u64] = 0
  unix::close(fd)

  retval some<:String:>(string(result, fs.st_size as u32))
end

proc read_file(path: str) -> Option<:String:>
  retval read_file(path.data)
end

proc read_file(path: String) -> Option<:String:>
  retval read_file(path.data)
end
