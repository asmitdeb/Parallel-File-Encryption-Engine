# Encrypty — Parallel File Encryption Engine

A C++17 command-line tool that walks a directory tree and encrypts or decrypts
every file in it. The point of the project is the concurrency layer: the same
task pipeline is implemented twice, once with processes and once with threads,
so the two can be measured against each other.

## The two backends

Both backends share the traversal, the task representation, and the cipher.
They differ only in how work is dispatched.

### Multiprocessing — branch `add/childProcessing`

`ProcessManagement::submitToQueue` forks a child per task and immediately
`execv`s the standalone `cryption` worker binary. The parent keeps at most
*N* children alive (default: core count) and reaps them with `waitpid`, which is
what bounds the concurrency — without that cap the submit loop would fork once
per file with no ceiling.

Each file is handled by a separate address space, so a segfault or a corrupt
read can only take down the worker holding that one file. The parent records a
non-zero child exit as a failed task and keeps going. The cost is a `fork` +
`execv` per file and no shared state to work with.

### Multithreading — branch `multithreading`

A fixed pool of `hardware_concurrency()` threads is created once and drains a
bounded ring buffer. Two counting semaphores provide the backpressure —
producers block on empty slots when the queue is full, workers block on items
when it is empty — so neither side spins. A mutex guards the buffer indices
only; the encryption itself runs outside it, which is what lets the workers
overlap. `waitForAll()` blocks on a condition variable over an in-flight
counter so no submitted task is dropped at exit.

Cheaper dispatch and shared state, but one uncaught fault takes down the whole
process, so each task body is wrapped in its own handler.

`main` holds this README and the original single-threaded implementation the
two backends grew out of.

## Build and run

Both branches build the same way. On `multithreading` the project lives in
`encrypty_multiprocessing/`, so `cd` there after checking out. You need a `.env`
file in the directory you run the binary from, containing the integer shift key:

```bash
git checkout add/childProcessing      # or: multithreading && cd encrypty_multiprocessing
echo 42 > .env                        # .env is gitignored; create it yourself
make                                  # builds ./encrypt_decrypt and ./cryption

python3 makeDirs.py --files 200 --size-kb 64   # generate a test corpus
./encrypt_decrypt test encrypt
./encrypt_decrypt test decrypt
```

`ENCRYPTY_WORKERS=n` overrides the worker count; `n=1` gives the sequential
baseline. Passing the directory and action as arguments is optional — the tool
prompts if they are omitted.

Each run prints a single summary line:

```
backend=multiprocess workers=8 files=200 skipped=0 failed=0 elapsed=5.198s throughput=38.672files/s
```

## Benchmark

`make bench` regenerates the corpus and times a full encrypt and decrypt pass.
The numbers below come from a worker-scaling sweep: 200 files x 8 KB, corpus
generated once and left in place, three timed passes per point, **minimum of
three** reported. Encrypt and decrypt are symmetric work, so passes alternate.

Machine: Intel i5-1038NG7 (4 physical cores / 8 logical), macOS 15.3.1,
Apple clang 16, `-O0 -g`.

| Workers | Multiprocess | Multithread | MP speedup | MT speedup |
|--------:|-------------:|------------:|-----------:|-----------:|
| 1       | 13.22 s      | 12.35 s     | 1.00x      | 1.00x      |
| 2       | 7.66 s       | 9.15 s      | 1.73x      | 1.35x      |
| 4       | **5.20 s**   | **7.09 s**  | **2.54x**  | **1.74x**  |
| 8       | 6.99 s       | 7.11 s      | 1.89x      | 1.74x      |

### What the numbers say

**Throughput peaks at 4 workers and regresses at 8.** Four is the physical core
count on this machine; 8 is the logical count. The cipher does a per-byte
read-modify-write (`get`, `seekp(-1)`, `put`) on an `fstream`, so the workload
is dominated by syscalls and page-cache traffic rather than arithmetic.
Hyperthread siblings do not help work shaped like that, and past four
concurrent writers the extra contention costs more than the added parallelism
returns. Scaling to the physical core count and then flattening is the expected
shape here, not a bug.

**The two backends land within ~35% of each other.** Multiprocess is ahead at
2-4 workers (5.20 s vs 7.09 s at the peak) and they converge at 8. `fork` +
`execv` costs roughly a millisecond against ~65 ms of work per file, so
dispatch overhead is not what separates them — it is that eight independent
address spaces and eight threads in one address space contend for the same
disk in slightly different ways. On this workload the choice between them is a
reliability decision, not a performance one.

**Measurement caveat.** Run-to-run variance on an unquiet laptop reaches 2x if
the corpus is regenerated inside the timing loop or Spotlight indexes it
mid-run. The table above holds the corpus fixed, excludes it from indexing, and
reports minimums; treat the 1-2-4 trend as solid and the differences at 8
workers as within noise. The sweep processes 201 files — 200 generated plus the
zero-byte marker that keeps the indexer out.

## Layout

```
main.cpp                              directory walk, timing, summary line
src/app/processes/ProcessManagement    the backend (differs per branch)
src/app/processes/Task.hpp             task record + string (de)serialization
src/app/encryptDecrypt/Cryption.cpp    the cipher
src/app/encryptDecrypt/CryptionMain    standalone worker binary (execv target)
src/app/fileHandling/                  file stream and .env handling
makeDirs.py                            corpus generator
```

A task is serialized to a `path,ACTION` record and rehydrated by whoever runs
it, which is what lets the identical `Task` type cross a thread boundary, a
`fork`, and an `execv` into a separate binary.

## Known limitations

The cipher is a byte-shift, not real cryptography — it exists to give the
concurrency layer something to do. The per-byte stream I/O is the throughput
bottleneck and would be the first thing to fix if the goal were speed rather
than a backend comparison. `ReadEnv` is `#include`d as a `.cpp`, and the
Drogon HTTP scaffolding under `encrypty_backend/` on the `multithreading`
branch is incomplete.
