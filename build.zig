const std = @import("std");

/// Cross-platform build for A-UI (Linux, Windows, macOS).
///
///   zig build                 build into zig-out/bin/aui
///   zig build run -- [path]   build and open the GPU window
pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});
    const os = target.result.os.tag;

    const module = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .link_libcpp = true,
    });

    const version = @import("build.zig.zon").version;
    const cpp_flags = [_][]const u8{
        "-std=c++23",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-DIMGUI_USE_WCHAR32",
        b.fmt("-DAUI_VERSION=\"{s}\"", .{version}),
    };
    const imgui_flags = [_][]const u8{
        "-std=c++23",
        "-DIMGUI_USE_WCHAR32",
    };

    module.addIncludePath(b.path("src"));
    module.addSystemIncludePath(b.path("thirdparty/imgui"));
    module.addSystemIncludePath(b.path("thirdparty/imgui/backends"));
    module.addSystemIncludePath(b.path("thirdparty/nlohmann"));
    module.addSystemIncludePath(b.path("thirdparty/stb"));
    module.addSystemIncludePath(b.path("thirdparty/sdl3-install/include"));

    // Dear ImGui (docking branch) with SDL3 + OpenGL3 GPU backends.
    module.addCSourceFiles(.{
        .root = b.path("thirdparty/imgui"),
        .files = &.{
            "imgui.cpp",
            "imgui_draw.cpp",
            "imgui_tables.cpp",
            "imgui_widgets.cpp",
            "misc/cpp/imgui_stdlib.cpp",
            "backends/imgui_impl_sdl3.cpp",
            "backends/imgui_impl_opengl3.cpp",
        },
        .flags = &imgui_flags,
    });

    // Core A-UI C++23 sources.
    module.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &.{
            "main.cpp",
            "platform/gpu_sdl_gl.cpp",
            "platform/process.cpp",
            "agent/acp_link.cpp",
            "agent/http_link.cpp",
            "remote/registry.cpp",
            "remote/channel.cpp",
            "mods/mod_host.cpp",
            "services/supervisor.cpp",
            "ui/theme.cpp",
            "ui/markdown.cpp",
            "ui/viewport3d.cpp",
            "ui/code_view.cpp",
            "app/app.cpp",
        },
        .flags = &cpp_flags,
    });

    // Static SDL3 built via CMake into thirdparty/sdl3-install.
    module.addLibraryPath(b.path("thirdparty/sdl3-install/lib"));
    module.linkSystemLibrary("SDL3", .{});

    switch (os) {
        .linux => {
            for ([_][]const u8{ "GL", "dl", "pthread", "m" }) |lib| {
                module.linkSystemLibrary(lib, .{});
            }
        },
        .windows => {
            for ([_][]const u8{ "opengl32", "gdi32", "user32", "shell32", "ole32", "oleaut32", "imm32", "winmm", "setupapi", "version", "advapi32" }) |lib| {
                module.linkSystemLibrary(lib, .{});
            }
        },
        .macos => {
            module.linkFramework("OpenGL", .{});
            module.linkFramework("Cocoa", .{});
            module.linkFramework("IOKit", .{});
            module.linkFramework("CoreVideo", .{});
            module.linkFramework("CoreFoundation", .{});
            module.linkFramework("Carbon", .{});
            module.linkFramework("Metal", .{});
            module.linkFramework("QuartzCore", .{});
            module.linkFramework("UniformTypeIdentifiers", .{});
        },
        else => @panic("A-UI targets Linux, Windows, and macOS"),
    }

    const exe = b.addExecutable(.{
        .name = "aui",
        .root_module = module,
    });
    b.installArtifact(exe);

    // Companion updater binary (`aui-update`), mirroring NextEditor's `nextupdate`.
    const update_mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .link_libcpp = true,
    });
    update_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &.{"update/update_main.cpp"},
        .flags = &cpp_flags,
    });
    const update_exe = b.addExecutable(.{
        .name = "aui-update",
        .root_module = update_mod,
    });
    b.installArtifact(update_exe);
    b.installDirectory(.{
        .source_dir = b.path("python"),
        .install_dir = .bin,
        .install_subdir = "python",
        .exclude_extensions = &.{".pyc"},
    });
    b.installDirectory(.{
        .source_dir = b.path("assets"),
        .install_dir = .bin,
        .install_subdir = "assets",
    });
    b.installDirectory(.{
        .source_dir = b.path("marketplace"),
        .install_dir = .bin,
        .install_subdir = "marketplace",
        .exclude_extensions = &.{".pyc"},
    });

    const run = b.addRunArtifact(exe);
    run.step.dependOn(b.getInstallStep());
    b.step("run", "Build and run A-UI").dependOn(&run.step);

    // Unit test runner (`zig build test`).
    const test_mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .link_libcpp = true,
    });
    test_mod.addIncludePath(b.path("src"));
    test_mod.addSystemIncludePath(b.path("thirdparty/imgui"));
    test_mod.addSystemIncludePath(b.path("thirdparty/imgui/backends"));
    test_mod.addSystemIncludePath(b.path("thirdparty/nlohmann"));
    test_mod.addSystemIncludePath(b.path("thirdparty/stb"));
    test_mod.addSystemIncludePath(b.path("thirdparty/sdl3-install/include"));
    test_mod.addCSourceFiles(.{
        .root = b.path("thirdparty/imgui"),
        .files = &.{
            "imgui.cpp",
            "imgui_draw.cpp",
            "imgui_tables.cpp",
            "imgui_widgets.cpp",
            "misc/cpp/imgui_stdlib.cpp",
            "backends/imgui_impl_sdl3.cpp",
            "backends/imgui_impl_opengl3.cpp",
        },
        .flags = &imgui_flags,
    });
    test_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &.{
            "platform/gpu_sdl_gl.cpp",
            "platform/process.cpp",
            "remote/registry.cpp",
            "remote/channel.cpp",
            "mods/mod_host.cpp",
            "services/supervisor.cpp",
            "ui/theme.cpp",
            "ui/viewport3d.cpp",
            "ui/code_view.cpp",
        },
        .flags = &cpp_flags,
    });
    test_mod.addCSourceFiles(.{
        .root = b.path("tests"),
        .files = &.{"cpp_tests.cpp"},
        .flags = &cpp_flags,
    });
    test_mod.addLibraryPath(b.path("thirdparty/sdl3-install/lib"));
    test_mod.linkSystemLibrary("SDL3", .{});
    switch (os) {
        .linux => {
            for ([_][]const u8{ "GL", "dl", "pthread", "m" }) |lib| test_mod.linkSystemLibrary(lib, .{});
        },
        .windows => {
            for ([_][]const u8{ "opengl32", "gdi32", "user32", "shell32", "ole32", "oleaut32", "imm32", "winmm", "setupapi", "version", "advapi32" }) |lib| test_mod.linkSystemLibrary(lib, .{});
        },
        .macos => {
            for ([_][]const u8{ "OpenGL", "Cocoa", "IOKit", "CoreVideo", "CoreFoundation", "Carbon", "Metal", "QuartzCore", "UniformTypeIdentifiers" }) |fw| test_mod.linkFramework(fw, .{});
        },
        else => {},
    }
    const test_exe = b.addExecutable(.{
        .name = "aui-tests",
        .root_module = test_mod,
    });
    const run_tests = b.addRunArtifact(test_exe);
    b.step("test", "Build and run C++ unit tests").dependOn(&run_tests.step);
}
