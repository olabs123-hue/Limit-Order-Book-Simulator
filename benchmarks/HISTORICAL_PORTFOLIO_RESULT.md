# Historical benchmark — separate local implementation

These measurements were recorded on 2026-10-22 from a **separate local portfolio implementation**, not independently reproduced against this GitHub repository's current code. Do not interpret the figure as a benchmark of the code in this repository until the corresponding benchmark executable has been integrated and rerun.

- Median: 8,337,080 operations/second across five 100,000-operation runs
- Workload: non-crossing order insertions
- Machine: AMD EPYC 9V74 shared cloud CPU
- Compiler: GCC 14.2.0; C++17 Release build
- Original command: `./build/matching_benchmark 100000`
- Limitations: synthetic, single-process, in-memory microbenchmark; excludes networking, disk I/O, Kafka, and end-to-end latency

**Next:** integrate the exact matching benchmark source and its dependencies, run five times against the current repository code, and commit raw per-run results. The earlier portfolio archive contains the original benchmark implementation and raw outputs.
