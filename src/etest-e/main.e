use libe::io
use libe::str -> String
use libe::list -> List
use libe::unix -> WNOHANG, O_WRONLY

struct Test
  name: str,
  expect_compilation_failure: bool,
  expected_status: s32,
  expected_output: str,
end

struct Process
  test_index: u32,
  pid: s64,
  output_fd: s32,
  path: String,
  output: List<:u8:>
end

enum Status
  None,
  Ok,
  Fail,
end

struct Tester
  compiling: List<:Process:>,
  running: List<:Process:>,
  statuses: List<:Status:>,
  debug: bool,
end

static tests: &Test

proc main() -> s64
  let _tests = [Test;
    Test:
      name = "arrays",
      expect_compilation_failure = false,
      expected_status = 3 as s32,
      expected_output = "",
    end,
    Test:
      name = "asm",
      expect_compilation_failure = false,
      expected_status = 0 as s32,
      expected_output = "Hello, World!\n",
    end,
    Test:
      name = "break-continue",
      expect_compilation_failure = false,
      expected_status = 0 as s32,
      expected_output = "",
    end,
    Test:
      name = "const-struct",
      expect_compilation_failure = false,
      expected_status = 6 as s32,
      expected_output = "",
    end,
    Test:
      name = "drop-tuples",
      expect_compilation_failure = false,
      expected_status = 0 as s32,
      expected_output = "Foo drop!\nFoo drop!\nFoo drop!\n",
    end,
    Test:
      name = "explicit-copy",
      expect_compilation_failure = false,
      expected_status = 0 as s32,
      expected_output = "Foo copied!\nFoo dropped!\nFoo dropped!\n",
    end,
    Test:
      name = "hello",
      expect_compilation_failure = false,
      expected_status = 10 as s32,
      expected_output = "",
    end,
    Test:
      name = "implicit-copy",
      expect_compilation_failure = false,
      expected_status = 0 as s32,
      expected_output = "Foo dropped!\nFoo dropped!\n",
    end,
    Test:
      name = "land-lor",
      expect_compilation_failure = false,
      expected_status = 0 as s32,
      expected_output = "This should happen\ntrue\nfalse\ntrue\nThis should happen\ntrue\n",
    end,
    Test:
      name = "move",
      expect_compilation_failure = true,
      expected_status = 0 as s32,
      expected_output = "",
    end,
    Test:
      name = "nested-structs",
      expect_compilation_failure = false,
      expected_status = 17 as s32,
      expected_output = "A drop!\nB drop!\n",
    end,
    Test:
      name = "nobreak",
      expect_compilation_failure = false,
      expected_status = 0 as s32,
      expected_output = "This should happen\n",
    end,
    Test:
      name = "option-invalid",
      expect_compilation_failure = true,
      expected_status = 0 as s32,
      expected_output = "",
    end,
    Test:
      name = "option-valid",
      expect_compilation_failure = false,
      expected_status = 1 as s32,
      expected_output = "",
    end,
    Test:
      name = "pointers",
      expect_compilation_failure = false,
      expected_status = 6 as s32,
      expected_output = "",
    end,
    Test:
      name = "scope",
      expect_compilation_failure = true,
      expected_status = 0 as s32,
      expected_output = "",
    end,
    Test:
      name = "sized-arrays",
      expect_compilation_failure = false,
      expected_status = 14 as s32,
      expected_output = "",
    end,
    Test:
      name = "sizeof",
      expect_compilation_failure = false,
      expected_status = 144 as s32,
      expected_output = "",
    end,
    Test:
      name = "static",
      expect_compilation_failure = false,
      expected_status = 4 as s32,
      expected_output = "",
    end,
    Test:
      name = "struct-field-copy",
      expect_compilation_failure = false,
      expected_status = 10 as s32,
      expected_output = "",
    end,
    Test:
      name = "struct-return-no-dest",
      expect_compilation_failure = false,
      expected_status = 0 as s32,
      expected_output = "",
    end,
    Test:
      name = "structs",
      expect_compilation_failure = false,
      expected_status = 9 as s32,
      expected_output = "drop!\n",
    end,
    Test:
      name = "temp-ref",
      expect_compilation_failure = false,
      expected_status = 4 as s32,
      expected_output = "",
    end,
    Test:
      name = "tuples",
      expect_compilation_failure = false,
      expected_status = 138 as s32,
      expected_output = "",
    end,
    Test:
      name = "union",
      expect_compilation_failure = false,
      expected_status = 13 as s32,
      expected_output = "",
    end,
    Test:
      name = "list-invalid0",
      expect_compilation_failure = true,
      expected_status = 0 as s32,
      expected_output = "",
    end,
    Test:
      name = "list-invalid1",
      expect_compilation_failure = true,
      expected_status = 0 as s32,
      expected_output = "",
    end,
    Test:
      name = "list-valid",
      expect_compilation_failure = false,
      expected_status = 13 as s32,
      expected_output = "",
    end,
  ]
  tests = (&_tests) as &Test

  let tester = Tester:
    compiling = list::list<:Process:>(),
    running = list::list<:Process:>(),
    statuses = list::list<:Status:>(),
    debug = false,
  end

  let i = 0
  while i < (lenof _tests) as s64
    test(&tester, i as u32)
    i = i + 1
  end

  while step(&tester) end

  print(&tester)

  retval 0
end

proc test(tester: &Tester, index: u32)
  let test = (*&tests)[index]

  let p = Process:
    test_index = index,
    pid = 0 as s64,
    output_fd = 0 as s32,
    path = str::concat("build/", test.name),
    output = list::list<:u8:>(),
  end

  p.pid = unix::fork()
  if p.pid == 0
    let dev_null_fd = unix::open("/dev/null".ptr, O_WRONLY as s32, 0 as s32) as s32
    unix::dup2(dev_null_fd, 1 as s32)
    unix::dup2(dev_null_fd, 2 as s32)
    let input_name = str::concat(test.name, ".e")
    let input_path = str::concat("tests/", &input_name)
    let args = [&u8; "./ec".ptr, "-I".ptr, ".".ptr, "-o".ptr,
                     p.path.data, input_path.data, null]
    if unix::execve(args[0], &args[0], null as &&u8) < 0
      io::println("[ERROR] execve failed while trying to compile")
      unix::exit(1 as u8)
    end
  end

  list::push<:Process:>(&tester.compiling, p)
end

proc step(tester: &Tester) -> bool
  if tester.compiling.count == 0 as u32 &&
     tester.running.count == 0 as u32
    retval false
  end

  let i = 0 as u32
  while i < tester.compiling.count
    let status = 0 as s32
    let pid = unix::wait4(tester.compiling.items[i as u64].pid, &status, WNOHANG as s32)
    if pid > 0
      let index = tester.compiling.items[i as u64].test_index
      let test = (*&tests)[index]

      if unix::wifexited(status) &&
         unix::wexitstatus(status) == 0 as s32
        if test.expect_compilation_failure
          set_status(tester, index, Status~Fail)
          io::println("[INFO] Unexpected compilation success")
        else
          let pipe_fds = [s32;; 2]
          unix::pipe(&pipe_fds)

          let pid = unix::fork()
          if pid == 0
            unix::close(pipe_fds[0] as s64)
            unix::dup2(pipe_fds[1], 1 as s32)
            unix::dup2(pipe_fds[1], 2 as s32)
            let args = [&u8; tester.compiling.items[i].path.data, null]
            if unix::execve(args[0], &args[0], null as &&u8) < 0
              io::println("[ERROR] execve failed while trying to compile")
              unix::exit(1 as u8)
            end
          end

          unix::close(pipe_fds[1] as s64)
          # TODO: translate this to E
          #i32 flags = fcntl(pipe_fds[0], F_GETFL, 0);
          #fcntl(pipe_fds[0], F_SETFL, flags | O_NONBLOCK);

          let p = Process:
            test_index = tester.compiling.items[i].test_index,
            pid = pid,
            output_fd = pipe_fds[0],
            path = tester.compiling.items[i].path,
            output = list::list<:u8:>(),
          end
          list::push<:Process:>(&tester.running, p)
        end
      else
        if test.expect_compilation_failure
          set_status(tester, index, Status~Ok)
        else
          set_status(tester, index, Status~Fail)
          io::println("[INFO] Unexpected compilation failure")
        end
      end
      list::remove<:Process:>(&tester.compiling, i)
    elif pid < 0
      list::remove<:Process:>(&tester.compiling, i)
    else
      i = i + 1 as u32
    end
  end

  let i = 0 as u32
  while i < tester.running.count
    let buffer = [u8;; 1024]
    let len = unix::read(tester.running.items[i].output_fd as s64, &buffer[0], 1024 as u64)
    while len > 0
      let j = 0
      while j < len
        list::push<:u8:>(&tester.running.items[i].output, buffer[j])
        j = j + 1
      end
      len = unix::read(tester.running.items[i].output_fd as s64, &buffer[0], 1024 as u64)
    end

    let status = 0 as s32
    let pid = unix::wait4(tester.running.items[i].pid, &status, WNOHANG as s32)
    if pid > 0
      let index = tester.running.items[i as u64].test_index
      let test = (*&tests)[index]

      let _status = Status~Fail
      if unix::wexitstatus(status) == test.expected_status &&
         str::eq(tester.running.items[i as u64].output.items,
                 tester.running.items[i as u64].output.count,
                 test.expected_output.ptr,
                 test.expected_output.len)
        _status = Status~Ok
      end
      set_status(tester, index, _status)

      if _status != Status~Ok
        if unix::wexitstatus(status) != test.expected_status
          io::println("[INFO] Unexpected exit code")
        else
          io::println("[INFO] Unexpected output:")
          io::println(tester.running.items[i as u64].output.items,
                      tester.running.items[i as u64].output.count)
          io::println("[INFO] Expected:")
          io::println(test.expected_output)
        end
      end

      list::remove<:Process:>(&tester.running, i)
    elif pid < 0
      list::remove<:Process:>(&tester.running, i)
    else
      i = i + 1 as u32
    end
  end

  retval tester.compiling.count > 0 as u32 ||
         tester.running.count > 0 as u32
end

proc set_status(tester: &Tester, index: u32, status: Status)
  while tester.statuses.count <= index
    list::push<:Status:>(&tester.statuses, Status~None)
  end

  tester.statuses.items[index as u64] = status
end

proc print(tester: &Tester)
  let ran_count = 0
  let passed_count = 0

  let i = 0
  while i < tester.statuses.count as s64
    io::print((*&tests)[i].name)
    let j = (*&tests)[i].name.len
    while j < 24 as u32
      io::print(" ")
      j = j + 1 as u32
    end
    io::print("  [")
    if tester.statuses.items[i] == Status~Ok
      io::print("\e[1;32m Ok \e[0m")
      passed_count = passed_count + 1
      ran_count = ran_count + 1
    elif tester.statuses.items[i] == Status~Fail
      io::print("\e[1;31mFail\e[0m")
      ran_count = ran_count + 1
    else
      io::print("    ")
    end
    io::print("]\n")
    i = i + 1
  end

  if ran_count > 0
    io::print("\n")
  end
  io::print("Passed: ")
  io::print(passed_count)
  io::print("/")
  io::print(ran_count)
  io::print("\n")
end
