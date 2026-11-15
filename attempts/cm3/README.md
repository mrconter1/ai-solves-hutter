# cm3

The third attempt, written by Claude Fable 5.2. It starts as an exact copy of
[cm2](../cm2) (same source, same defaults, so the same enwik8 size:
18,369,270 archive bytes). Steps are added behind compile-time flags, measured
on enwik8 and kept only if they gain. The build flags are those of cm2 until a
step adds its own.

```
cm3 c <input> <archive>
cm3 d <archive> <output>
```

## Starting point: spend the time budget

cm2's release run took 42 minutes per direction on enwik9, against a limit of
50 hours. It chose its defaults by gain per second, and left out everything
that cost more than a few percent of time. cm3 drops that criterion: time is
free until a run gets near the limit, so a step is judged on size alone.

Plan, in order:

1. **Step 0: what cm2 left switched off.** All four second-layer selectors
   (`MIX2_SETS=15`) and all six structure models (`WIKICTX=63`), as one cloud
   batch on enwik8. No new code.
2. **A larger word dictionary.** cm2's dictionary stops at 2,584 words on
   enwik9 because it runs out of free byte values (13 prefix bytes x 128 + the
   one-byte codes). Three-byte codes lift the cap.
3. **More context models and mixer selectors**, now that time is not the
   limit.
4. **Article reordering** and the long match table, both judged at enwik9
   scale: on enwik8 the tables never fill, so it says little about them.
5. **An online LSTM** as one more input to the mixer.

## Ablation

Every step, measured on enwik8 (10^8 bytes). Archive bytes exclude the binary.

| Step | Change | enwik8 archive bytes | bpc | vs previous |
|---|---|---|---|---|
| 0 | Baseline: identical to cm2 (reproduced in the cloud batch) | 18,369,270 | 1.470 | |
| 0 | cm2's release options at dev table size (`MIX2_SETS=5 WIKICTX=55`) | 18,205,802 | 1.456 | -0.89% |
| 0 | Everything cm2 left off (`MIX2_SETS=15 WIKICTX=55`), not kept | 18,198,636 | 1.456 | -0.04% vs the row above |

## Step 0: what cm2 left switched off

One cloud batch on enwik8 (run `20261115-021540-cm3-enwik8`, commit `e5e50c5`,
seven variants side by side on one VM, every round trip verified, edge cases
passed). Times are inflated by contention and only comparable to each other.

| Variant | enwik8 archive bytes | vs base | Compress / decompress | Peak RAM |
|---|---|---|---|---|
| `MIX2_SETS=15 WIKICTX=55` | 18,198,636 | -0.93% | 602 s / 474 s | 2.5 GB |
| `MIX2_SETS=15 WIKICTX=63` | 18,199,336 | -0.93% | 614 s / 390 s | 2.6 GB |
| `MIX2_SETS=13 WIKICTX=63` | 18,201,897 | -0.91% | 546 s / 462 s | 2.6 GB |
| `MIX2_SETS=7 WIKICTX=63` | 18,204,473 | -0.90% | 562 s / 387 s | 2.6 GB |
| `MIX2_SETS=5 WIKICTX=55` (cm2 release options) | 18,205,802 | -0.89% | 307 s / 336 s | 2.5 GB |
| `MIX2_SETS=5 WIKICTX=63` | 18,207,072 | -0.88% | 515 s / 404 s | 2.6 GB |
| base | 18,369,270 | | 392 s / 377 s | 2.3 GB |

**Nothing left to switch on.** The two selectors and one model that cm2's
release build already used carry the whole gain. All four selectors together
add 0.04% on top, and the number model (`WIKICTX=63`) adds nothing or loses.
The existing flags are exhausted: the next gains need new code, starting with
the larger dictionary.
