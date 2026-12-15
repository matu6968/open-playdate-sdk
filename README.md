# open-playdate-sdk

Host tools and the C API layout used to build Playdate games. Point `PLAYDATE_SDK_PATH` at this directory. `C_API/` and `CoreLibs/` are the paths games already look up; the sources stay in `include/`, `src/buildsupport/`, and `src/lua/`.

Build the tools, then a sample `.pdx`:

```sh
make
export PLAYDATE_SDK_PATH="$PWD"
make examples
```

`make examples` packages `examples/c/Hello World/HelloWorld.pdx` (device ELF and simulator library) and `examples/lua/ControllerTest/ControllerTest.pdx` (Lua that imports CoreLibs). To build one C example yourself:

```sh
make -C "examples/c/Hello World"
```

This tree does not include the Playdate Simulator. `pdutil install` is not implemented. A `.pdx` is the build result.
