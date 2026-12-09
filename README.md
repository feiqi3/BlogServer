A hand-made Http Server for my blog ["feiqi3.cn"](feiqi3.cn).    

Currently can run on linux and windows.     

This Server focus on the following features:    
- Http support   
- TLS1.2/1.3 support     
- HTTP2 support     
- An easy to use RESTful API system
- An Orm System   
- sqlite3 database   


Enjoy!

## Checkout and build

FeiLib is maintained in a separate repository and pinned here as a Git submodule.
Its own third-party dependencies and library tests belong to that repository.

```bash
git clone --recurse-submodules https://github.com/feiqi3/BlogServer.git
cd BlogServer
# For an existing checkout:
git submodule update --init --recursive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 2
ctest --test-dir build -C Release --output-on-failure
```

C++20, CMake 3.16+, OpenSSL development files, Python 3 and the `openssl`
executable are required when building and running tests. Set `BUILD_TEST=OFF`
to omit tests and examples. Consumers link `FeiLib::FeiLib`; no generated headers
under `3rd/FeiLib` are needed.

Windows builds with Visual Studio have been confirmed by the maintainer,
including the GitHub-hosted Windows CI environment. The workflow does not pin a
specific Visual Studio version.

Enable optional QuickJS scripting with `-DFEILIB_ENABLE_SCRIPT=ON`. The split was
independently validated on Linux with scripting enabled. The existing Windows CI
configuration leaves scripting disabled by default; its successful builds do not
establish support for that optional configuration.

See [repository ownership and dependency updates](docs/repository-split.md) for
the local split, publication order, and working on both repositories.

Documentation:
- [Asynchronous image requests and dimension updates](docs/image-requester.md)
- [Image validation](docs/image-requester-acceptance.md)
- [Built-in scripting API](https://github.com/feiqi3/FeiLib/blob/main/docs/script-system.md)
- [Script administration and configuration](Server/ScriptRuntime/README.md)
- [Profiling configuration and output](docs/profiling.md)
- [FeiScope and asynchronous spans](https://github.com/feiqi3/FeiLib/blob/main/docs/profiling.md)
