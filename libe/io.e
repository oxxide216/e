use unix -> O_RDONLY
use str
use mem

const STDOUT_BUFFER_CAP = 4096

static stdout_buffer: [u8;; 4096]
static stdout_buffer_len: u64

proc print(str: str)
  # TODO: fix this when compiler will be fixed
  if *&stdout_buffer_len + str.len as u64 > STDOUT_BUFFER_CAP as u64
    unix::write(1, (&stdout_buffer) as &u8, *&stdout_buffer_len)
    stdout_buffer_len = 0 as u64
  end

  if *&stdout_buffer_len + str.len as u64 > STDOUT_BUFFER_CAP as u64 ||
     (str.len > 0 as u32 && str.ptr[str.len - 1 as u32] == 10 as u8)
    if *&stdout_buffer_len > 0 as u64
      unix::write(1, (&stdout_buffer) as &u8, *&stdout_buffer_len)
      stdout_buffer_len = 0 as u64
    end
    unix::write(1, str.ptr, str.len as u64)
  else
    mem::copy((&stdout_buffer) as &u8 + *&stdout_buffer_len, str.ptr, str.len as u64)
    stdout_buffer_len = *&stdout_buffer_len + str.len as u64
  end
end

proc println(str: str)
  print(str)
  print("\n")
end

proc print(str: &u8)
  let len = str::cstr_len(str) as u64

  if *&stdout_buffer_len + len > STDOUT_BUFFER_CAP as u64
    unix::write(1, (&stdout_buffer) as &u8, *&stdout_buffer_len)
    stdout_buffer_len = 0 as u64
  end

  if *&stdout_buffer_len + len > STDOUT_BUFFER_CAP as u64 ||
     (len > 0 as u64 && str[len - 1 as u64] == 10 as u8)
    if *&stdout_buffer_len > 0 as u64
      unix::write(1, (&stdout_buffer) as &u8, *&stdout_buffer_len)
      stdout_buffer_len = 0 as u64
    end
    unix::write(1, str, len as u64)
  else
    mem::copy((&stdout_buffer) as &u8 + *&stdout_buffer_len, str, len)
    stdout_buffer_len = *&stdout_buffer_len + len
  end
end

proc println(str: &u8)
  print(str)
  print("\n")
end

# TODO: make it return String when such type will be introduced
proc read_file(path: &u8) -> &u8
  let fs = unix::FileStat: end
  if unix::stat(path, &fs) < 0
    retval null
  end

  let fd = unix::open(path, O_RDONLY as s32, 0 as s32)
  if fd < 0
    retval null
  end

  let result = mem::alloc(fs.st_size as u64 + 1 as u64)
  if result == null
    retval null
  end

  unix::read(fd, result, fs.st_size as u64)
  result[fs.st_size as u64] = 0 as u8
  unix::close(fd)

  retval result
end

proc read_file(path: str) -> &u8
  retval read_file(path.ptr)
end
