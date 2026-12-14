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

Build flags added by cm3 (the rest are cm2's):

| Flag | Effect |
|---|---|
| `-DPP_T2=n` | Second-byte values that end a two-byte code; the other 128-n continue into a third byte. Default 64; 128 = no three-byte codes, as cm2 |
| `-DPP_MAXDICT=n` | Dictionary size cap (default 14000) |
| `-DPP_MINLEN3=n` | Shortest word that may get a three-byte code (default 4) |
| `-DPP_SORT=3` | Codes ordered by use (default). 1 = alphabetical, as cm2 |
| `-DWCLS=mask` | Word class models: 1 previous class, 2 previous two classes (default 3) |
| `-DWCLS_FINE=n` | Top n bits of the second code byte added to the class (default 2) |
| `-DMIX2_SETS=mask` | As cm2, plus 16: first-layer mixer chosen by the previous word's class (default 20) |

`-DPP_T2=128 -DPP_MAXDICT=1000000 -DPP_SORT=1 -DWCLS=0 -DWCLS_FINE=0 -DMIX2_SETS=4`
is cm2 exactly (enwik8 18,369,270).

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
| 1 | Three-byte codes, 14,000 words ordered by use, word class models, class mixer | 18,190,625 | 1.455 | **-0.97%** vs the baseline |

## Step 1: three-byte codes, codes ordered by use, word classes

cm2's dictionary stopped at the code space the free byte values gave it
(1,696 words on enwik8, 2,584 on enwik9). Step 1 has four parts:

- **Three-byte codes** (`PP_T2`). The second byte of a code is 0x80..0xff.
  The first `PP_T2` of those values end a two-byte code, the rest continue
  into a third byte. Each prefix byte owns one contiguous run of the ordered
  dictionary, and inside it the most frequent words get the two-byte codes.
  `PP_T2=128` is cm2's layout.
- **Codes ordered by use** (`PP_SORT=3`). Every dictionary word gets a vector:
  which of the 63 commonest words stand directly before and after it, and
  which punctuation touches it. The words are cut in two along the direction
  of largest spread, at the median, and again inside each half, down to
  single words. Codes follow that order, so words used alike share the high
  bits of their codes: the first code byte is roughly a word class. Only the
  compressor computes this. The decompressor reads the order from the
  dictionary at the start of the stream, so no floating point can break a
  round trip.
- **Word class models** (`WCLS`, `WCLS_FINE`). Two hashed models keyed on the
  word so far plus the class of the previous word, or of the previous two.
  The class is the first code byte plus the top two bits of the second.
- **A mixer chosen by class** (`MIX2_SETS` bit 16): one more first-layer mixer,
  its weight set picked by the class of the previous word.

Two cloud batches on enwik8 (runs `20261115-080901` and `20261115-082657`,
eight variants each on one VM, all round trips verified, edge cases passed).
Base is 18,369,270.

| Variant | enwik8 archive bytes | vs base |
|---|---|---|
| 44,000 words, alphabetical codes, nothing else | 18,377,691 | +0.05% |
| 44,000 words, codes by use | 18,363,602 | -0.03% |
| 44,000 words, alphabetical, class models | 18,351,007 | -0.10% |
| 44,000 words, by use, class models | 18,317,080 | -0.28% |
| 100,000 words, by use, class models | 18,334,849 | -0.19% |
| 20,000 words, by use, class models | 18,266,791 | -0.56% |
| 20,000 words, + finer classes + class mixer | 18,206,966 | -0.88% |
| 28,000 words, same | 18,214,506 | -0.84% |
| 10,000 words, same | 18,194,957 | -0.95% |
| **14,000 words, same (new default)** | **18,190,625** | **-0.97%** |
| 20,000 words, same, `PP_T2=96` | 18,198,406 | -0.93% |
| 20,000 words, same, three-byte codes only for 5+ letters | 18,231,475 | -0.75% |
| 20,000 words, same, + cm2's release options (`MIX2_SETS=21 WIKICTX=55`) | 18,065,380 | -0.77% vs those options alone (18,205,802) |

What this says:

- **A larger dictionary alone gains nothing.** A rare word spelled out is
  already cheap for the word models after its first letters, and its code is
  three hard-to-predict bytes. The dictionary also has to be sent: on enwik7,
  12,352 words cost 22.9 KB in alphabetical order and 37.3 KB ordered by use.
- **The order is what pays, together with models that read it.** Ordered by
  use and with the class models, the coded text itself shrank 1.3% on enwik7
  before the cost of the dictionary; alphabetical order with the same models
  gave 0.5%.
- **On enwik8 the best size is 10,000 to 20,000 words.** The cost of sending
  the dictionary is fixed, so on enwik9 (ten times the text) a larger one
  should win. That needs an enwik9 run to settle; `PP_MAXDICT` is the knob.

Acceptance on a single cloud core (n2d, EPYC 7B13), round trip verified,
commit `f3ab4c1`: 18,190,625 archive bytes, 18,257,585 with the 66,960-byte
binary (cm2 step 7: 18,428,038, so -0.93% in total; the binary grew 8 KB),
253 s to compress and 247 s to decompress (cm2: 223 s / 210 s), 2.5 GB peak.

Edge cases: all 11 pass on the new default (run locally under WSL).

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
