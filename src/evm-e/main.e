use libe::str -> String
use libe::io
use libe::mem
use libe::unix

struct Config
  input_path: &u8,
  output_path: String,
  debug: bool,
end

proc main(argc: s32, argv: &&u8) -> u8
  create_config(argc, argv)

  retval 0
end

proc print_usage(program_name: &u8)
  io::print("Usage: ")
  io::print(program_name)
  io::print(" [options...] <input file>\n")
  io::print("Options:\n")
  io::print("       -o <output file>          Specify output file\n")
  io::print("       --debug                   Enable debug output (for compiler developers)\n")
  io::print("       --help                    Show this message and exit\n")
end

proc create_config(argc: s32, argv: &&u8) -> Config
  let config = Config:
    input_path = null,
    output_path = str::string(),
    debug = false,
  end

  let i = 1 as s32
  while i < argc
    if str::eq(argv[i], "-o")
      if i + 1 == argc
        print_usage(argv[0])
        io::print("Option ")
        io::print(argv[i])
        io::println(" requires an argument")
        unix::exit(1 as u8)
      end

      i = i + 1
      config.output_path = str::copy(&str::string(argv[i]))
    elif str::eq(argv[i], "--debug")
      config.debug = true
    elif str::eq(argv[i], "--help")
      print_usage(argv[0])
      unix::exit(0 as u8)
    elif argv[i][0] == 45
      print_usage(argv[0])
      io::print("[ERROR] Unknown option: ")
      io::println(argv[i])
      unix::exit(1 as u8)
    else
      if config.input_path != null
        print_usage(argv[0])
        io::println("[ERROR] More than one input file was provided")
        unix::exit(1 as u8)
      end

      config.input_path = argv[i]
    end

    i = i + 1
  end

  if config.input_path == null
    print_usage(argv[0])
    io::println("[ERROR] Input file was not provided")
    unix::exit(1 as u8)
  end

  if config.output_path.len == 0
    if str::ends_with(config.input_path, ".eir")
      config.output_path.len = str::cstr_len(config.input_path) - ".eir".len + 2
      config.output_path.data = mem::alloc(config.output_path.len as u64 + 1)
      mem::copy(config.output_path.data,
                config.input_path,
                config.output_path.len as u64)
      config.output_path.data[config.output_path.len - 2] = 46
      config.output_path.data[config.output_path.len - 1] = 115
      config.output_path.data[config.output_path.len] = 0
    else
      config.output_path = str::concat(config.input_path, ".s")
    end
  end

  retval config
end
