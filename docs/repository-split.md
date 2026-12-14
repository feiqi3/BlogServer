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

## GitHub repositories and checkout

FeiLib is published at [feiqi3/FeiLib](https://github.com/feiqi3/FeiLib).
BlogServer's split development branch is `codex/split-feilib`. `.gitmodules`
uses `../FeiLib.git`, which resolves to the sibling repository of BlogServer's
remote, such as `https://github.com/feiqi3/FeiLib.git`.

To review the split in a fresh directory:

```bash
git clone --branch codex/split-feilib --recurse-submodules https://github.com/feiqi3/BlogServer.git
```

For a checkout of pre-split revisions, keep the old checkout while transferring
local work to a fresh clone. Old dependency metadata occupies
`.git/modules/FeiLib/`, which is now the library submodule's Git directory;
running `git submodule update` alone is not the one-time migration. The original
working checkout was migrated with metadata backups as described below.

Always push library commits before publishing BlogServer commits that reference
them. The working checkout now uses the GitHub submodule URL. The local bare
mirror at `.cache/feilib-split/FeiLib.git` is retained as a recovery/offline copy;
it is not needed to clone or build either published repository.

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

The first GitHub Clang 21 build exposed an older bundled fmt constant-expression
bug. FeiLib now pins official spdlog v1.15.3 (bundled fmt 11.2.0), which includes
the upstream format-string checking fix. The same local Clang reproduction
failed before the dependency update and passed afterward. FeiLib CI now also
builds with Clang, in addition to its GCC and Windows lanes.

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
thread's connection and registered statements. SQLite stays initialized because other
query caches may still finalize statements after the database service is gone.
The database regression also removes its fixture after object destruction to
verify that handles are released before thread exit.

Detailed logs are in `.cache/feilib-split/windows-library-fixed.log`,
`windows-blogserver-fixed.log`, `linux-library-crash-fixes.log`, and
`linux-blogserver-crash-fixes.log` under the same directory.
