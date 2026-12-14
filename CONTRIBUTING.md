# Contributing

Bug reports, test programs, documentation fixes and code are welcome. Report
security problems privately ([SECURITY.md](SECURITY.md)).

## Bugs

Open a [GitHub issue](https://github.com/joaovbs96/memtex/issues) with the
calls, the consumer, the `memtex:/` path, your platform, compiler, OpenUSD
version and memtex commit, and a small program that shows the problem.

## Changes

Build as in [docs/building-testing.md](docs/building-testing.md) and run the CPU
tests (and `-L gpu` when you change the Hio plugin or anything Storm reads):

```
cmake --build build --config RelWithDebInfo
ctest --test-dir build -C RelWithDebInfo -LE gpu
```

- Add a test for each behaviour change (`tests/`, `tests/python/`).
- Keep mip levels identical to `make_texture`; do not enable fused
  multiply-add.
- Export public symbols with the `MEMTEX_API` macros; public headers are in
  `include/memtex/`.
- Doc code blocks copy the `[doc]` regions of `examples/snippets/`; change
  both together (tested).
- C++20, 4 spaces, `camelCase` members, `PascalCase` types and free
  functions, the SPDX and copyright header in each source file.

Small commits with short imperative subjects; one topic per pull request, with
how you tested it. No unrelated formatting changes, local paths or private
notes. Contributions are licensed under the [Apache License 2.0](LICENSE).
