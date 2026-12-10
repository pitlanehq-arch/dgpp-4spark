# Ergo on four Sparks: build, baseline and optimization plan

A working plan for this fork. It is written from reading three engines'
source and documentation on a machine with no CUDA toolkit and no GB10.
Nothing in it has been built or run on hardware. Every figure is quoted from
the named project's own documentation and is that author's measurement.

Sources read, at these revisions:

| Project | Revision | License |
|---|---|---|
| `HawkBearPig/dgpp` (this fork's upstream) | `6d118fe` | Apache 2.0 |
| `outstandly/ergo-1.1t-4x-dgx-spark` | `54f6235` | MIT |
| `mjjjjaazing/spark-ergo` | `73cb08f` | Apache 2.0 |

The Hugging Face model cards were not read. Facts about the packs come from
`docs/ergo_plan.md` and the other engines' READMEs.

## 1. Where things stand

- Branch `claude/adaptive-lookup-width`, draft pull request #1 on this fork.
- It adds `src/engine/lookup_width.hpp` and `tests/unit/lookup_width_test.cpp`:
  a host-side policy that widens a lookup verify pass from 16 to 32 to 64
  rows while copies are accepted whole.
- The policy is not wired to a pass. The engine behaves exactly as upstream.
- The test's 8 cases passed compiled standalone with g++ 13.3. The CMake
  build and `ctest` have not been run.

## 2. What the three engines measure

| | DGPP | outstandly | spark-ergo |
|---|---|---|---|
| Target pack | 3.08 / 3.25 bpw | 2.50 bpw (Mia-AiLab) | 2.50 bpw (Mia-AiLab) |
| Draft | HawkBearPig 4-bit pack, own head | Amazon-FMR/Ergo-dspark, FP8 | HawkBearPig 4-bit pack |
| Plain pass, one request | 39.2 ms, 25.5 tok/s (3.25 bpw) | 65.7 ms, 15.2 tok/s | not stated |
| Draft pass | 96.9 ms, 4.25 tokens (3.25 bpw) | 105 ms at 5 rows, 123 ms at 9 | 111 to 113 ms |
| New code, one request | about 44 tok/s | 36 to 42 tok/s | 45 to 49 tok/s |
| Five prompt classes, one request | 32 to 53 tok/s (3.08 bpw) | — | — |
| Copy-heavy edits, one request | no separate row | 123 to 137 tok/s | not stated |
| Four requests, summed | 63 to 92 tok/s | not stated | 92 to 97 tok/s |
| Eight requests, summed | 52 to 54 by the wall | not stated | 117 to 126 tok/s |
| Cold prefill | about 550 tok/s | 1,468 to 1,523 tok/s | 1,774 to 2,007 tok/s |
| Context | 481,280 (3.08 bpw) | 1,048,576 | 524,288 |
| Fabric | 200 GbE, no switch | 100 GbE, switched | 200 GbE closed ring |

What follows from it:

1. DGPP's plain pass is near the memory ceiling. One row reads 7.55 GB a
   rank, 32.3 ms at 233.6 GB/s, of 39.2 ms measured. Only fewer bits a weight
   shortens it.
2. outstandly's plain pass is 1.7 times slower than DGPP's at a smaller
   pack. Its headline comes from prompt lookup at 16 to 64 tokens a pass on
   text that repeats the prompt. On new code it is not faster than DGPP.
3. The draft step is 4.3 ms of a 97 ms pass. Draft speed is not the limit.
   Tokens accepted a pass is.
4. DGPP's cold prefill is three to four times slower than the other two.
   For long prompts that is a larger loss than any decode difference.

## 3. Step A: build and take a baseline on the Sparks

Do this before changing anything. Every later step is judged against it.

1. Clone this fork on rank 0 and check out `master`.
2. `./scripts/setup.sh`, template `cluster_ergo_exl3-3.08bpw_w4.example.json`.
   It checks prerequisites, builds the release server, downloads
   `HawkBearPig/Ergo-EXL3-3.08bpw` (about 435 GB) and the draft pack
   `HawkBearPig/Ergo-dspark-EXL3-4bit-english-code`, and syncs the peers.
   Manual equivalent: `cmake --preset release && cmake --build --preset release -j 4`.
3. Before the download, confirm the pack's `SHA256SUMS` file exists on the
   Hub. One search snippet of the card said the upload was still in progress.
4. `python3 scripts/dgpp-cluster doctor --config "$CONFIG"`, then
   `python3 scripts/dgpp-cluster up --config "$CONFIG"`, wait for `READY`.
5. Memory is tight. The 3.08 bpw plan is 114.09 GiB a node and leaves 0.7 to
   1.5 GiB. Run nothing else on the nodes. Check every rank is at zero swap.
6. Baseline, with the shipped template unchanged:
   `python3 scripts/serve_campaign.py run --config "$CONFIG" --out benchmarks/results/<date>-ergo-308-baseline`
   Expect the README's row: 32 to 53 tok/s at one request, 60 to 88 summed at
   four, cold prefill 3.06 / 11.3 / 45.6 s at 2K / 8K / 32K tokens.
7. Add one workload the campaign lacks: a copy-heavy edit. Give the model a
   file of a few thousand tokens and ask for it back with one small change.
   Record tok/s and tokens a pass. This is the workload the wide lookup
   targets, and its baseline does not exist yet.
8. Keep the source revision, executable hash, config and raw results.
   `benchmarks/results/` is ignored by git, so copy them somewhere durable.

## 4. Step B: gains that need no code

Try these first. Each is a config change and a re-run of step A.6 and A.7.

| Change | Where | Expected |
|---|---|---|
| Fabric as a closed ring (four cables) or through a switch | cabling, `./scripts/setup.sh` | The upstream author runs an open chain with one RDMA lane a port and reports retransmits. Unmeasured here. |
| `engine.mtp_schedule_per_request` on (the template sets it) | config | 58.0 against 52.4 tok/s at two requests, 73.2 against 68.8 at four (3.25 bpw) |
| Send work as concurrent requests | client | 63 to 92 tok/s summed at four against 32 to 53 at one |
| `engine.kv_capacity` no larger than needed | config | A token of pool costs 13.4 KiB with the draft. Frees room, not speed. |
| Draft pack through Ergo's own head for non-Latin text | `engine.dflash_model` | The `english-code` head fails on other scripts |
| `mtp_schedule_base_ms` / `mtp_schedule_row_ms` | config | Upstream measured 42.5 against 42.1 tok/s. Not worth time. |

## 5. Step C: the wide lookup pass (the port)

### Why it needs more than the lookup code

- `kSpecRows` is 8 (`src/engine/decode_outputs.hpp`). One request's verify
  pass is the pending token and at most seven drafts.
- The bound is carried by `session_model.hpp` (28 uses), `kernels/spec_step.*`
  (`kSpecMaxDrafts`), the pick kernels' fixed arrays, the captured decode
  graphs and each model's memory plan: about 25 files.
- At 8 rows a lookup inside the draft's window is a loss. `graph_engine.hpp`
  records 4 to 8 % lost on diffs and quoted text, because the draft already
  has 7.0 of 7 accepted there. The gain only exists with more rows a pass.
- So upstream feeds a lookup only for text beyond the draft's 32,768-token
  reach, for a request decoding alone (`maybe_feed_lookup_block`).

### What a wide pass costs and returns

The schedule models a pass as 46.3 ms plus 9.5 ms a verify row. If that
holds linearly past eight rows, which is unmeasured:

| Rows | Pass | If every draft is accepted |
|---|---|---|
| 8 | 122 ms | 66 tok/s |
| 16 | 198 ms | 81 tok/s |
| 32 | 350 ms | 91 tok/s |
| 64 | 654 ms | 98 tok/s |

outstandly's rows are cheaper at width (123 ms at nine rows, then 123 to
137 tok/s sustained at 64), because one expert's weights are read once for
all the rows that route to it. Whether DGPP's row cost falls the same way
past eight rows is the first thing to measure. A 68-token prefill in DGPP
takes 380 ms, 5.6 ms a row, which suggests it does.

### Two ways to build it

**C1. Verify a copied block through the prefill path.** Preferred first try.

- Run the lookup's continuation as a short prefill that returns every row's
  pick, compare with the proposed tokens, keep the accepted prefix, roll the
  rest back with `session_rollback(req, accepted, rows)`.
- Short prefills up to 144 tokens already run on the latency transport.
- Leaves `kSpecRows`, the decode graphs and the pick arrays alone.
- To check in the source first: whether a prefill can return a pick for
  every row and not only the last; whether rollback covers a prefill's rows
  (`snapshot_behind_rows` is bounded by `kSpecRows - 1` in
  `graph_engine.hpp`); whether the draft's five tap planes stay consistent
  after a partial accept, since the draft reads the target's states.

**C2. Raise the verify block.** The general route, and the larger change.

- Raise `kSpecRows` and `kSpecMaxDrafts` to 64, widen the fixed arrays, and
  capture decode graphs at 16, 32 and 64 rows for a single request.
- The 3.08 bpw template already holds 128 decode graphs in about 1 GiB of
  spare memory. Wider graphs need room: budget it with
  `ergo_forward_check --warm-captures`, which prints the memory the graphs
  hold, and expect to give up some `kv_capacity`.

### Order of work, each step built and checked on the Sparks

1. Merge pull request #1 (the policy, host only). Run
   `ctest --test-dir build-ci -L host -LE checkpoint` after a full rebuild.
2. Measure row cost past eight rows with a throwaway probe: verify 16, 32
   and 64 known-correct tokens and time the pass. If a row does not get
   cheaper with width, stop: the table above is the ceiling and the port
   returns about 1.5 times on perfect copies.
3. Build C1 for a request decoding alone, greedy, no grammar active, behind
   a new `engine.lookup_wide` key that defaults off.
4. Lift the "beyond the draft's reach" condition only for wide passes: a
   16-row lookup pass competes with a 7-proposal draft pass on tokens a
   second, not on acceptance alone.
5. Drive the width from `LookupWidthPolicy`: `plan()` before the scan,
   `drafts_for()` on the match, `fed()` or `skipped()` after the verdict.
6. Exactness gate: the transcript must equal the plain decode's token for
   token on every prompt class and on the copy-heavy workload, at one
   request and at four. Upstream holds this for the draft and the gate
   already exists in `ergo_forward_check`.
7. Then sampled requests (a lookup proposal taken with the target's own
   probability of it, as `maybe_feed_lookup_block` does today), then a
   request that shares a pass with others.
8. Replace the history scan with an index. `lookup_propose` is
   O(n × 64) a call and its own comment says a 256K context wants an index.
9. Re-run step A.6 and A.7. Report before and after, by concurrency, with
   cold prefill separately, as the pull request template asks.

### What to watch

- Any rank in swap, or a boot that fails its memory plan.
- Prose and chat: a wide pass that misses costs far more than an 8-row
  miss. The cooldown in `LookupWidthPolicy` is there for this, and its
  constants are outstandly's, tuned on a different engine.
- Grammar-masked output (tool calls, JSON answers): upstream skips the
  lookup while a grammar is active. Keep that.

## 6. Other things worth doing, in order of likely return

1. **Cold prefill.** Three to four times behind both other engines. Their
   stated means: fused FP8 tensor-core unpack for the EXL3 products and
   pipelined sub-chunks on the fabric (outstandly), an RDMA ring off NCCL
   and FP8 flash attention (spark-ergo). Kernel work, hardware required.
2. **Draft acceptance.** `docs/ergo_plan.md` says the draft "runs and is not
   tuned": 2.3 of 7 proposals accepted on held-out text, 4.25 tokens a pass
   on code. outstandly adds a second chained draft pass (up to 16 novel
   tokens in one verify) when the first block's confidence is high. That
   also needs more than eight rows, so it follows C2.
3. **A smaller pack.** `Mia-AiLab/Ergo-1.1T-EXL3-4x-DGX-Sparks` at 2.50 bpw
   (about 363 GiB) shortens every pass and frees about 11 GiB a node. DGPP's
   kernels are compiled for routed widths 2 to 6 and dense widths 5 and 6;
   whether that pack's layout (`up_proj` 2, `down_proj` 3) loads in DGPP is
   unchecked, and no quality score comparable to the 3.08 pack's
   (HumanEval 152 of 164, GSM8K 295 of 300) was found for it.
4. **Try the other engines as they are.** If the workload is mostly
   copy-heavy edits, outstandly's engine already does what section 5 builds.
   It wants a switched 100 GbE fabric and the 2.50 bpw pack. If the workload
   is many concurrent requests or long cold prompts, spark-ergo leads there.
   Both are a day's setup against weeks of porting. Run step A.6 and A.7
   against them before committing to section 5.

## 7. Open questions for the hardware session

- How are the four Sparks cabled: open chain, closed ring, or a switch?
- 1 TB or 4 TB drives? The 3.08 pack is 435 GB before sharding.
- What is the real workload: new code, edits to existing files, chat,
  concurrent agents? Section 6.4 depends on the answer.
- Does the row cost fall past eight rows (section 5, step 2)?
