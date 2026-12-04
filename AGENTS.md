# peachq ↔ rayforce upstream sync state

peachq is a hard fork of rayforce (own git history since 2023, separate repo;
upstream at /home/o/workspace/rayforce). It adds the q/kdb dialect layer
(`src/qlang/`, ~100 files) and deliberately removed upstream subsystems
(commit 3b146200 removed the on-disk format; 9ee43aac removed datalog/rayfall).

## Sync mechanics (used 2026-12-04, branch `rayforce-sync`)

Per-file 3-way merge: for each shared file, base = upstream commit whose blob
has minimal diff to peachq's copy (`git log --follow src/F` + per-commit diff
size), ours = peachq, theirs = upstream HEAD, then `git merge-file`.

- 124 shared files; 43 were byte-exact to some upstream commit (peachq never
  touched them), 81 carried local deltas.
- Semantic-fork conflicts resolve to peachq's side; upstream progress in
  non-conflict regions is kept. Fork regions: kdb type numbering (RAY_BYTE_ONLY
  vs upstream RAY_U8, RAY_TYPE_COUNT 22 vs 17, RAY_SEL 96 vs 14), live-infinity
  float model (only NaN is null), `-u`/`-b` IPC flags vs upstream `-U`,
  RAY_TEMPORAL32/64_CASES macros, RAY_LIST_MAPMARK "kxn" aux mark, kdb `g`/`p`
  attrs (RAY_MARK_PARTED/GROUPED), the `peach` pool model (\s concurrency).
- Files pulling upstream-only subsystems (store/enccol.h, ops/colbind.h,
  store/colrange.h, core/qstats.h, core/timespan.h, ops/walkmemo.h,
  store/part.h, mem/read_budget.h, ops/datalog.h) were reverted to peachq.

## Build & verify

    make -j8            # produces ./q
    echo 'sum til 10' | ./q -q

No test suite ships in this tree (Makefile.dev is dev-only, not present).

## Upstream's memory-release design (not yet backported)

Upstream heap.c (4963 lines vs peachq's 2120) releases freed pages via
aged free blocks (`blk->attrs` = GC-pass counter, release after
RAY_FREE_AGE_RELEASE=3 visits), budgeted incremental pass-5 sweeps
(RAY_P5_VISIT_BUDGET/RELEASE_BUDGET), automatic per-statement GC
(repl.c) and event-loop idle decay (epoll/kqueue). peachq instead has
eager MADV_DONTNEED in heap_coalesce (>=2MB blocks) + unconditional
caller-heap pass 5 — see commit 77e1a85f.

## Env flags added by peachq (not upstream)

- `RAY_FADV_DONTNEED` — ON BY DEFAULT, `RAY_FADV_DONTNEED=0` disables.
  `posix_fadvise(POSIX_FADV_DONTNEED)` each range read
  via io_local_read (read1/`1:`/read0 file transport) and q_io_read_fd
  (sequential handle reads), and — for spans >= 8MB — `sync_file_range`
  (WAIT_BEFORE|WRITE|WAIT_AFTER) + DONTNEED after each q_io_fwrite /
  q_io_write_fd (dirty pages can't be evicted; same sequence as upstream's
  write-behind END). Read-once ETL inputs and write-once outputs stop
  filling the page cache; matters on WSL2 where the guest never feels
  reclaim pressure. Splayed-column reads (q_io_pread) are NOT covered —
  those want cache. Set =0 when a workload re-reads files or shares them
  across processes.
