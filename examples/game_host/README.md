# Embed LucidScript in a C11 game host

This is a standalone CMake project. The toy engine loads `gameplay.lux`,
binds a read-only `pointsForFrame` capability, and runs two frames on one
script instance. `Update` yields at `wait`. The host supplies the frame input,
resumes the task with a fresh budget, and reads the accumulated score. The
demo has no graphics, engine SDK, or timing dependencies.

## Build, stage, and run

Run these commands from the LucidScript repository root. You need CMake 3.20+
and a C/C++ toolchain that can build the runtime with C++20. Build and consume
the static libraries with compatible toolchains, architecture, build
configuration, and (where applicable) C/C++ runtime settings.

On Windows with a Visual Studio CMake generator (PowerShell):

```powershell
cmake -S . -B build/runtime
cmake --build build/runtime --config Debug --target lucid
cmake --install build/runtime --config Debug --prefix "$PWD/build/lucid-sdk"
cmake -S examples/game_host -B build/game-host "-DCMAKE_PREFIX_PATH=$PWD/build/lucid-sdk"
cmake --build build/game-host --config Debug
.\build\runtime\Debug\lucid.exe build examples/game_host/gameplay.luc -o build/game-host/gameplay.lux
.\build\game-host\Debug\game_host.exe build/game-host/gameplay.lux
```

On a Unix-like system with a single-configuration CMake generator:

```sh
cmake -S . -B build/runtime -DCMAKE_BUILD_TYPE=Debug
cmake --build build/runtime --target lucid
cmake --install build/runtime --prefix "$PWD/build/lucid-sdk"
cmake -S examples/game_host -B build/game-host -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_PREFIX_PATH="$PWD/build/lucid-sdk"
cmake --build build/game-host
./build/runtime/lucid build examples/game_host/gameplay.luc -o build/game-host/gameplay.lux
./build/game-host/game_host build/game-host/gameplay.lux
```

Expected output:

```text
frame 1: score 10
frame 2: score 25
```

Once `gameplay.lux` is available, `ctest --test-dir build/game-host -C Debug
--output-on-failure` also runs the standalone host. The LucidScript repository's
`installed_runtime` CTest stages and relocates the package, configures the
example independently, compiles the asset with the build-tree CLI, and checks
the frame output. It runs after a regular full build.

## Link your own host

```cmake
cmake_minimum_required(VERSION 3.20)
project(MyGame LANGUAGES C CXX)
find_package(LucidScript CONFIG REQUIRED)
add_executable(my_game main.c)
set_target_properties(my_game PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF LINKER_LANGUAGE CXX)
target_link_libraries(my_game PRIVATE LucidScript::runtime)
```

`main.c` includes `<lucid/lucid.h>` and is compiled as C. CMake enables CXX
and uses its linker driver for the executable because the static runtime is
implemented in C++. The imported target supplies the include path and the
required format library automatically. The install contains only the C
header, the two static libraries, and CMake package files. The `lucid` CLI
stays in the original build tree and is only needed to turn `.luc` source into
`.lux` assets, for example in an asset build or packaging job.

## Integrate with an engine loop

- Keep script state in an instance and reuse that instance across frames.
  Serialize execution on a given instance and don't reenter it from a callback.
  Separate instances can run on separate threads; synchronize any shared host
  callback context yourself and keep it alive as long as it can be called.
- Register only the capabilities the script needs. Callback arguments are
  borrowed for the duration of the callback. Copy borrowed string data if
  keeping it beyond its documented lifetime. Use the matching API to release
  returned buffers and tokens; don't `free` runtime-owned memory.
- Set a finite fuel budget per call or resume. An explicit `wait` hands
  control back to the engine; fuel exhaustion is an error that poisons the
  instance, not a way to yield. Fuel does not meter native callback work or
  give a wall-clock deadline. Bound callback work separately. Release tasks
  after completion or when abandoning them. `lucid_task_run` can also return
  another suspension, or a pause if debugging is enabled.
- If scripts need engine resources, use typed opaque handles backed by an
  engine lookup table. Validate handle bits at the point of use; the VM
  cannot tell whether an engine resource was destroyed.
- For save or reload, take a snapshot at a point the engine considers
  consistent. It captures serializable instance fields, not suspended
  frames, engine resources, or handles. Restore into a new instance and
  check the report before swapping. Recreate tasks and rebind resources on
  the host side as needed.
