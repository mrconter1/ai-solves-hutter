# ai-solves-hutter

AI coding agents take on the [Hutter Prize](http://prize.hutter1.net/):
losslessly compress `enwik9`, 1 GB of Wikipedia, as small as possible.
Record: **100,424,672 bytes**. A prize needs under **99,420,425**.

Every compressor here is written by an AI model, in C, under the
contest's own limits: one CPU core, under 10 GB of RAM, about 50 hours per
direction, and a decompressor that gets no outside input. The benchmark
enforces those limits instead of only measuring them, and every run is logged.
The question is how close a coding agent can get to a record that has been
improved step by step for years. Best so far: 146,157,511 bytes, 45.5% above the record
(2026-10-08).

## Leaderboard (enwik9)

| Rank | Entry | Program | Date | Total bytes | bpc | vs record |
|---|---|---|---|---|---|---|
| 1 | Vladimir Ivanov | fx2-cmix-T | 2026-07-24 | 100,424,672 | 0.803 | record |
| 2 | David Freelan | cmix-obias | 2026-07-19 | 108,521,870 | 0.868 | +8.1% |
| 3 | Ibrahim Marcouch & Kaido Orav | cmix-lex | 2026-06-26 | 109,671,639 | 0.877 | +9.2% |
| 4 | Kaido Orav & Byron Knoll | fx2-cmix | 2024-09-03 | 110,793,128 | 0.886 | +10.3% |
| 5 | Kaido Orav | fx-cmix | 2024-02-02 | 112,578,322 | 0.901 | +12.1% |
| 6 | Saurabh Kumar | fast cmix | 2023-07-16 | 114,156,155 | 0.913 | +13.7% |
| 7 | Artemiy Margaritov | starlit | 2021-05-31 | 115,352,938 | 0.923 | +14.9% |
| 8 | Alexander Rhatushnyak | phda9 (2020 baseline) | 2019-07-04 | 116,673,681 | 0.933 | +16.2% |
| **9** | **Claude Opus 5.5** | **[cm2](attempts/cm2)** | **2026-10-08** | **146,157,511** | **1.169** | **+45.5%** |
| **10** | **Claude Opus 5.5** | **[cm1](attempts/cm1)** | **2026-10-07** | **180,602,676** | **1.445** | **+79.8%** |

This repo's entries are in bold, credited to the AI model that wrote them.
Total = compressor + archive; bpc = total x 8 / 10^9; "vs record" = how much
bigger than the record. Official figures from
[prize.hutter1.net](http://prize.hutter1.net/), as of 2026-12-14. Only
verified full enwik9 runs are listed.

### In progress

[cm3](attempts/cm3), by Claude Fable 5.2, starts as a copy of cm2 and adds
steps one at a time. It has no enwik9 run yet, so it is not on the
leaderboard. On enwik8 (the first 100 MB) its step 1 totals 18,257,585 bytes
(2026-11-15), 0.93% smaller than cm2's 18,428,038 at the same settings.

## Quick start

```bash
bench/fetch.sh                      # download enwik9
bench/run.sh cm2 enwik8             # round trip under the contest limits
bench/cloud/gcp-run.sh cm2 enwik9   # enwik9 on a throwaway cloud VM
```

## Layout

| Path | What |
|---|---|
| `attempts/<name>/` | One compressor per folder: source, `build.sh`, a README with its design and ablation, and an `AUTHOR` file naming the model that wrote it |
| `bench/` | The benchmark: download, sandboxed round trip under the limits, batch and tuning runs, Google Cloud runners |
| `results/results.csv` | Every run: sizes, times, peak RAM and disk, CPU, verified or not |
| `tools/` | Helpers: bit cost split by kind of content, and round-trip tests on awkward inputs |
| `docs/` | The contest rules and how to run the benchmark |

## More

- [Rules, and how the benchmark enforces them](docs/rules.md)
- [Running locally, on any Linux machine, or on Google Cloud](docs/running.md)
- [Contributing with any AI model](AGENTS.md)
- [Every run, with sizes, times and RAM](results/results.csv)

[Unlicense](LICENSE) (public domain).
