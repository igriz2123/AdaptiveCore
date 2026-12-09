# Matched five-baseline follow-up

## Question and design

On identical offered requests, how do fixed B+Tree, fixed educational PGM, historical synchronous adaptation, and online adaptation with or without workload-reversal cancellation compare in foreground latency, throughput, resources, and correctness?

The scheduled experiment uses the existing `PerformanceRunner`, `ArrivalScheduler`, `PointUpdatePointV1` trace, and online controller. The two adaptive implementations retain their own policies. The historical arm is the original `AdaptiveIndex`, primed to B+Tree before the timed origin. Its policy can also select Hash. Fixed PGM begins in PGM, while the other arms begin in B+Tree. All begin with identical logical contents. The official Dynamic PGM backend is disabled.

One scheduled client preserves request order while the migration worker can run in parallel. Each fresh process gets 2,048 initial sequential keys and 768 deterministic requests at 10,000 offered operations per second. The phases contain 128 point lookups, 128 requests cycling through insert, delete, range and point, and 512 point lookups. The controller uses its default 64-operation windows, two-window start persistence and two-window cooldown. The two online arms differ only in the workload-reversal cancellation setting. Core deadline and backlog safeguards remain active.

For this trace, observation 128 is the first persistent PGM recommendation, and observation 192 is the first B+Tree recommendation after load changes. Natural reversal requires a controller start, an in-flight unpublished migration when the controller recommends its source, a successful controller cancellation request, and a terminal Cancelled record without publication. The matched disabled arm must log suppression while unpublished and let the first attempt complete and publish for the preflight pair to validate. There are no test pauses, explicit cancellation commands from the driver, or controller changes in this experiment. A settlement timeout fails a timed follow-up attempt and the destructor tears down the worker.

## Preflight and confirmation

The bounded stock screen used seed 2026 and four pairs at 2,048/10,000, 8,192/10,000, 8,192/20,000 and 32,768/10,000 entries/offered ops/s. Each enabled arm cancelled the first attempt. Each disabled arm suppressed the request and published. The smallest successful configuration went into independent confirmation on the two reserved seeds 9000 and 9001. The other stock configurations and any confirmation outcomes remain in the isolated preflight directories. The stock CSV has a duplicate target header, so the follow-up mode uses a distinct migration-target field.

Confirmation comprises ten scheduled runs, ten checked companions and four same-trigger runs. Seeds 9020–9039 are reserved consecutively for the future study. Non-cancellation outcomes, scheduler excursions and failed attempts remain in the ledger and cannot trigger seed selection. The preflight validates feasibility and measurement contracts and carries no performance conclusion.

The final confirmation passed all 24 jobs. The two trace fingerprints were `13123320751435492098` and `12248245549779141551`, shared across every arm and tier within each seed. Each enabled timed arm cancelled while catching up at observation 192, before publication. Each disabled timed arm suppressed that decision at the same observation and published its first candidate. The enabled checked arms also cancelled once per seed and passed the reply oracle. The full suite passed 25 tests in Release and 25 in Debug with official PGM disabled.

The stage-controlled `ResearchReversal` harness remains the historical protocol-safety study. This follow-up uses the same cleanup and discarded-work concepts with controller events as evidence of the trigger.

## Measurement

- **Common offered cohort and window.** For all five arms, arrival ID \(i\) is scheduled at \(\lfloor(i-1)10^9/10000\rfloor\) ns. The shared window is `[0, 76,800,000)` ns. The ledger records completions, achieved throughput in this window, and operations left outstanding. It separately preserves the process's drain-inclusive throughput. Service latency starts at execution admission. Response latency starts at scheduled arrival. Whole-trace and phase p50/p95/p99 use all requests, including requests finishing after the shared window. Phase membership follows offered IDs. Phase-specific empirical p99 has limited resolution.
- **Transitions.** Online rows include snapshot, construction, active replay, catch-up, PGM preparation, publication and gate wait where observed. Stage durations may overlap. Publication is measured inside cutover and does not give total foreground blocking. Cancellation-to-terminal cleanup includes cooperative stop, candidate destruction and temporary-state clearance. Clearance has its own sub-duration. Exact worker-stop and destruction-only durations are unavailable. Discarded construction reports the last checkpoint observed, with zero meaning no positive checkpoint was reported. The count omits intermediate/model work outside those checkpoints. Discarded replay counts mutations already applied to the candidate before discard. The historical baseline exports aggregate synchronous switch duration and the triggering foreground observation after subtracting priming calls. Its stage-level breakdown and publication-only duration are unavailable. Blank means unavailable or inapplicable.
- **Resources.** Whole-call process CPU includes initialization, measurement and verification. Foreground CPU brackets scheduled execution and drain. OS working set, process-lifetime peak working set and private commit include harness memory. Logical snapshots and mutation/progress counts stay separate. All arms use the same timing/profile flags and full latency sampling. Instrumentation overhead and any online-only probes bound interpretation of absolute timings.
- **Checked companion.** A separate unpaced, conflict-preserving oracle pass uses the same initial map, trace and cancellation setting. It checks point/range replies, delete returns, exact-once execution, final contents, the global successful-mutation sequence on online arms, publication parity and reclamation, and cleanup after cancellation. Its scheduling and latency belong to the checked harness. The scheduled timed pass checks write-journal continuity and final state outside the foreground measurement.
- **Same-trigger control.** The checked harness runs an additional pair on the same trace: online and forced synchronous B+Tree→PGM. Both trigger after exactly 128 completed requests, before the first request in phase two, with the same bulk-loaded target family. Report paired transition duration and checked foreground latency separately. The forced arm does not replace historical `AdaptiveIndex` in the five-way comparison.

## Analysis and budget

The [frozen manifest](../configs/matched_five_baseline_followup.json) specifies 20 seed blocks, 100 scheduled runs, 100 checked companion runs and 40 same-trigger runs. Rotating within blocks balances arm positions. The paired unit is the seed. Primary endpoints are whole-trace response p99 and fixed-window completions/second. Report enabled-minus-comparator paired mean differences with 95% BCa intervals from 30,000 seeded resamples, signed-rank where defined, and Holm over the eight primary endpoint/comparator tests. Report sample counts, medians/IQR, means/SD and outcome counts. The scheduler coverage gate applies to dispatch lateness only. Report all outcome-valid timing as a sensitivity analysis. Use exact binomial intervals for terminal outcome proportions and exact paired discordance tests where applicable. Missing stage metrics keep their actual denominator. Report all outcome-valid non-cancellations.

Reserve 15 minutes, 256 MiB for artifacts and one serial trial process on the evaluation host, excluding compilation. The 24-job confirmation wrote about 5.3 MiB, supporting an output estimate near 55 MiB for 240 jobs. The 30-second per-child watchdog is a failure limit. Longer schedules, other workloads and a separate G5 pressure study are outside this manifest.

## Reproduction

Use the validated follow-up commit and a fresh build/output directory. Record the checkout HEAD, copied manifest, compiler/cache and executable hashes. Run the plan-only command to inspect the 240 jobs without executing them. The final command is for the eventual evaluation and was not run during this milestone.

```powershell
cmake -S . -B build/matched_followup_eval/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=OFF
cmake --build build/matched_followup_eval/release --parallel 4
ctest --test-dir build/matched_followup_eval/release --timeout 120 --output-on-failure
python scripts/run_matched_followup.py --manifest configs/matched_five_baseline_followup.json --plan
python scripts/run_matched_followup.py --manifest configs/matched_five_baseline_followup.json --build build/matched_followup_eval/release --output build/matched_followup_eval/preflight --preflight
python scripts/run_matched_followup.py --manifest configs/matched_five_baseline_followup.json --build build/matched_followup_eval/release --output build/matched_followup_eval/full --execute
```

The design covers one initial size, one direction for the deliberate first reversal, one offered rate, a synthetic trace and one scheduled client. It does not measure a G5 pressure boundary or official Dynamic PGM performance. All preflight raw artifacts and protected-file hash inventories stay in the ignored follow-up directory.
