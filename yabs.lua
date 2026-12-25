project {
    "lutetium",
    supported_compilers = { GCC, CLANG },
    standard = "gnu23",
    default_config = "release",
}

config {
    "release",
    optimization = 2,
    debug_info = false,
    sanitize = false,
    defines = { "NDEBUG" },
}

config {
    "debug",
    optimization = 0,
    debug_info = true,
    sanitize = true,
    defines = { "DEBUG" },
}

local exe = executable {
    "lutc",
    sources = {
        "src/main.c",
        "src/ast.c",
        "src/lexer.c",
        "src/analysis.c",
        "src/compile.c",
    },
    includes = {
        "include",
    },
    libs = {
        { "gccjit" }
    }
}

command {
    "run",
    function(_, rest)
        exe:run(rest)
    end,
    variadic = true,
    depends = { "lutc" }
}


command {
    "build",
    run_if_change = true,
    depends = { "lutc" },
}
