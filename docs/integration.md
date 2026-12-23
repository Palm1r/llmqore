# Integration

## Package managers

LLMQore 0.9.0 includes a Conan 2 recipe and a vcpkg overlay port. Both build the
library from your LLMQore checkout. These instructions work without a listing in
ConanCenter or the public vcpkg registry.

Both packages expose the same CMake target to your application.

```cmake
find_package(LLMQore CONFIG REQUIRED)
target_compile_features(YourApp PRIVATE cxx_std_20)
target_link_libraries(YourApp PRIVATE LLMQore::LLMQore)
```

To reuse an installed Qt 5.15 or Qt 6.5+, set `CMAKE_PREFIX_PATH` in the environment
for both the package build and the application build. Point it at the kit that
contains `lib/cmake` and matches your compiler and architecture. Use a fresh build
directory when switching kits.

### Conan 2

Run `conan profile detect` once if you don't have a profile. From your application
directory, export the recipe and sources to the local Conan cache, then install
the package with your existing Qt 6.

```sh
export CMAKE_PREFIX_PATH=/path/to/Qt/6.x.x/gcc_64
conan export /path/to/llmqore
conan install --requires=llmqore/0.9.0 -o 'llmqore/*:system_qt=6' \
    -s compiler.cppstd=20 --build=missing -g CMakeDeps -g CMakeToolchain -of build/conan
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/build/conan/conan_toolchain.cmake"
cmake --build build --config Release
```

Use `system_qt=5` for Qt 5.15. Omit `system_qt` to get Qt 6 from Conan.
Add `-o 'llmqore/*:shared=True'` for a shared library. In a Conan project, put
`llmqore/0.9.0` in your requirements and the same options in your profile.
Conan caches the Qt major version for external builds. When changing kits within
one major version, rebuild with `--build='llmqore/*'` instead of `--build=missing`.

### vcpkg

Point vcpkg at the overlay inside the checkout. In classic mode, select
`llmqore[core]` to use the installed Qt without pulling in `qtbase`.

```sh
export CMAKE_PREFIX_PATH=/path/to/Qt/6.x.x/gcc_64
vcpkg install 'llmqore[core]' --overlay-ports=/path/to/llmqore/packaging/vcpkg --no-binarycaching
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Release
```

On Windows, include `CMAKE_PREFIX_PATH` in `VCPKG_KEEP_ENV_VARS` so vcpkg passes
it to the port build. The triplet selects static or shared linkage.

In manifest mode, add the following dependency to the application's `vcpkg.json`
and pass `-DVCPKG_OVERLAY_PORTS=/path/to/llmqore/packaging/vcpkg` to CMake.

```json
{
  "dependencies": [
    { "name": "llmqore", "default-features": false }
  ]
}
```

For vcpkg-managed Qt 6 use `llmqore` without `[core]` or omit
`"default-features": false`. The overlay builds sources outside the port directory.
When changing the checkout or Qt kit, use a fresh install tree or remove and
reinstall the port with binary caching disabled (`VCPKG_BINARY_SOURCES=clear`).

## FetchContent

Add this after creating your application target. For a complete project, see the
[Quick Start](quick-start.md).

```cmake
include(FetchContent)
FetchContent_Declare(
    LLMQore
    GIT_REPOSITORY https://github.com/Palm1r/llmqore.git
    GIT_TAG v0.9.0
)
FetchContent_MakeAvailable(LLMQore)

target_compile_features(YourApp PRIVATE cxx_std_20)
target_link_libraries(YourApp PRIVATE LLMQore::LLMQore)
```

When upgrading from 0.8, follow [Migrating to 0.9](migration-0.9.md) and rebuild
your application. When upgrading from 0.9.0, read
[Changes after 0.9.0](migration-0.9.md#changes-after-090).

## Installed

```bash
cmake -B build -DLLMQORE_INSTALL=ON -DLLMQORE_BUILD_TESTS=OFF \
  -DLLMQORE_BUILD_EXAMPLES=OFF -DLLMQORE_BUILD_MCP_BRIDGE=OFF
cmake --build build
cmake --install build --prefix /usr/local
```

```cmake
find_package(LLMQore 0.9 REQUIRED)
target_compile_features(YourApp PRIVATE cxx_std_20)
target_link_libraries(YourApp PRIVATE LLMQore::LLMQore)
```

The package finds Qt Core and Network automatically. For static builds of
LLMQore, it also finds Qt Concurrent. You don't need a separate
`find_package` call for these dependencies.

## Building from source

```bash
cmake -B build -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x.x/gcc_64
cmake --build build
```

Tests and examples:

```bash
cmake -B build -DLLMQORE_BUILD_TESTS=ON -DLLMQORE_BUILD_EXAMPLES=ON
cmake --build build
ctest --test-dir build
```

The GUI example needs Qt Quick and is Qt 6 only. Under Qt 5.15 configure with
`-DLLMQORE_BUILD_EXAMPLES=OFF`; the library, the unit tests and `mcp-bridge` build either
way.

## Options

| Option | Default | Effect |
|---|---|---|
| `LLMQORE_INSTALL` | on when top-level | generate install targets |
| `LLMQORE_BUILD_TESTS` | on when top-level | build `LLMQoreUnitTests` |
| `LLMQORE_BUILD_EXAMPLES` | on when top-level | build `example-chat`, `example-mcp-server`, `example-mcp-http-probe` |
| `LLMQORE_BUILD_MCP_BRIDGE` | on when top-level | build the `mcp-bridge` CLI |
| `LLMQORE_BUILD_INTEGRATION_TESTS` | off | build tests that need live credentials |
| `BUILD_SHARED_LIBS` | CMake default | static build defines `LLMQORE_STATIC_LIB` for consumers |
