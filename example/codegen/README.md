This example generates some C sources from data. Each file in `data/` lists the values of an enum, and the metaprogram generates code for it.

The point of this example is to show that you can generate arbitrarily many source files in your build, and then compile them in that same build. You don't have to list out every file by hand. This has some great properties:
- Add a line to `data/color.txt`, and `color.c` is regenerated and recompiled
- Add a file to `data/`, and its `.c` is compiled too, without touching `spn.toml`
- Build again without changing anything, and nothing runs
