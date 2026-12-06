# FeiLib and BlogServer repositories

`FeiLib/` is a separate Git repository checked out as a submodule. BlogServer
records one exact FeiLib commit. The Vite frontend in the separate `blogweb`
repository is unaffected.

## Ownership

FeiLib owns `include/`, `src/`, `3rd/`, its public API documentation, and the
transport, event-loop, async, profiling and HTTP examples/tests under `Tests/`.
BlogServer owns the blog application, SQLite integration, admin script hosting,
image workflows, traffic guard and their integration tests. Compatibility CMake
entrypoints in `Tests/AsyncTest`, `Tests/ProfilingTest` and
`Tests/EventLoopRegression` forward to the library tests.

The original BlogServer history is retained. FeiLib history was extracted from
the `FeiLib/` subtree of BlogServer commit
`43b05b4`. The subsequent FeiLib commit adds
its submodule manifest, independent build setup and relocated tests. BlogServer
does not rewrite its earlier commits.

## Initial local split and publication

The split is local until both repositories are published. `.gitmodules` uses
`../FeiLib.git`, which resolves to the sibling repository of BlogServer's remote,
for example `https://github.com/feiqi3/FeiLib.git`. This does not create that
remote repository. Create it empty before publishing. Do not initialize a new
remote with an unrelated README or license commit.

1. Publish FeiLib first: `git -C FeiLib push -u origin main`.
2. Publish the BlogServer split branch only after the referenced FeiLib commit
   is available remotely.
3. Switch this checkout from its local FeiLib source to the published source:
   `git submodule sync --recursive`.
4. On another machine, clone BlogServer with `--recurse-submodules`.

For offline local verification, this checkout overrides `submodule.FeiLib.url`
in its untracked Git config to `.cache/feilib-split/FeiLib.git`. That local bare
repository contains the extracted library history and initial split commit.
The override is not committed and other clones use `.gitmodules`.

Recovery data is under `.cache/feilib-split/`: the pre-split parent index,
Git configuration, submodule manifest, worktree diff, original HEAD, and a
bundle containing the extracted FeiLib history. The old dependency Git metadata
under `.cache/feilib-split/legacy-FeiLib-gitdir/` is retained; the new library uses
the standard metadata location `.git/modules/FeiLib/`. Existing unrelated worktree changes are not
included in the split commits.

## Daily development

Initialize or restore exactly the recorded versions:

```bash
git submodule update --init --recursive
```

To change the library, work and commit inside `FeiLib/`, push that commit, then
record the new pointer in BlogServer:

```bash
git -C FeiLib switch main
# Edit and test the library, then commit and push it.
git add FeiLib
git commit -m "chore: update FeiLib dependency"
```

To use an existing library release, check out its tag or commit inside `FeiLib/`,
update its nested submodules, build and test BlogServer, then commit the pointer.
Avoid automatic `--remote` updates in builds or deployment: they bypass the
version recorded by BlogServer.

## Independent library build

```bash
git clone --recurse-submodules https://github.com/feiqi3/FeiLib.git
cmake -S FeiLib -B build-feilib -DCMAKE_BUILD_TYPE=Release -DFEILIB_ENABLE_SCRIPT=ON
cmake --build build-feilib --config Release --parallel 2
ctest --test-dir build-feilib -C Release --output-on-failure
```

The library has no source or build dependency on BlogServer. Build products stay
in the build tree. Applications can use `add_subdirectory(path/to/FeiLib)` and
`target_link_libraries(app PRIVATE FeiLib::FeiLib)`.

## Validation and Windows compatibility

The current fixes were built in isolated local clones on Linux with
`FEILIB_ENABLE_SCRIPT=ON`: FeiLib passed 10 tests and BlogServer passed 15 tests.

The maintainer confirmed that Windows builds succeed with Visual Studio,
including GitHub's Windows CI environment. The existing BlogServer workflow uses
`windows-latest` and configures `cl`; it does not pin a Visual Studio version.
FeiLib and Server also set `VS_PLATFORM_TOOLSET=ClangCL` for Visual Studio
generators, so the exact tools used must be read from the relevant build logs.

The local split check used Ninja and clang-cl. With scripting enabled it failed
on QuickJS's `sys/time.h` include; with scripting disabled it failed in
spdlog/fmt constant-expression compilation. These failures describe that local
configuration and do not establish incompatibility with Windows, Visual Studio,
or other clang-cl versions/configurations. The existing GitHub Windows job does
not explicitly enable scripting; scripting-enabled Windows compatibility was
not independently established during this split.

On 2026-12-06, a subsequent Windows check built the working checkout with the
Visual Studio 18 2026 generator (VS 18.10.4), x64 Release,
`FEILIB_ENABLE_SCRIPT=OFF`, tests enabled, and BlogServer's FontBaker tool
enabled. Generated projects used MSVC v145 (19.51) for dependencies/tests and
ClangCL 22.1.3 for FeiLib and Server. Both FeiLib.dll and Server.exe linked
successfully. `TrafficGuard.cpp` explicitly includes `windows.h` for the file
replacement API used by ban persistence. `NOMINMAX` and `WIN32_LEAN_AND_MEAN`
are supplied by CMake for Windows targets; FeiLib also propagates them publicly
to consumers. Local definitions were removed from the service source files.

FeiLib passed 10/10 Windows tests and BlogServer passed 15/15. The HTTP test's
earlier crash was an uncaught filesystem exception: spdlog's registry retained
the log file after the Logger facade was destroyed. Logger destruction now
unregisters its console and file loggers, allowing the file to close and Logger instances
to be recreated. The new `FeiLib.LoggerLifecycle` regression checks recreation,
flushing and file release.

The database test's earlier crash happened during thread-local cleanup after
SQLite had already been shut down. Database destruction now closes the current
thread's connection and cached statements before calling `sqlite3_shutdown`.
The database regression also removes its fixture after object destruction to
verify that handles are released before thread exit.

Detailed logs are in `.cache/feilib-split/windows-library-fixed.log`,
`windows-blogserver-fixed.log`, `linux-library-crash-fixes.log`, and
`linux-blogserver-crash-fixes.log` under the same directory.
