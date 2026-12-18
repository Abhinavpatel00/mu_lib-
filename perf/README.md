# Performance rule benchmarks

Standalone experiments backing (or correcting) the performance claims in
`AGENTS.md`. These are not engine tests yet; each directory has its own
`RESULTS.md`, reproduction commands and measured environment.

| Directory | Rule under test | Outcome |
|---|---|---|
| `bitfields/` | No C bit-field structs in hot arrays | **Partially supported**: scalar reads equal; GCC toggles 1.6–2.25× slower, Clang equal; real reasons are implementation-defined layout/signedness and TSan-confirmed races (adjacent bit-fields are one memory location) |
| `branches/` | No data-dependent branches in hot loops | **Too broad**: unpredictable 50 % branch costs 8–10× vs branchless; predictable branches are 2–70 % *faster* than branchless by skipping work |
| `byvalue/` | Hot structs ≤ 16 B by value; larger by `const T*` | **Confirmed on x86-64 System V**: ≤16 B equal/faster by value, 24 B+ 1.1–1.75× faster by pointer; Windows x64 cutoff is 8 B |

All measurements: Intel Core i3-1125G4, Linux x86_64, GCC 16.2.1 and
Clang 23.1.1, pinned to CPU 0. See each `RESULTS.md` for flags and numbers.
