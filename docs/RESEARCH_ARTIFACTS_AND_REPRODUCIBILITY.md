# Research artifacts and reproducibility

Read the [final compliance audit](FINAL_RESEARCH_COMPLIANCE.md) for evidence and interpretation. The archived studies provide results and commands without requiring any experiment to run again.

## Artifact inventory and storage

| Evidence group | Local paths relative to the repository | Contents |
|---|---|---|
| Approved specification | Outside the checkout. The backup carries `specification/AdaptiveCore_First_Review.pptx`. | Original First Review presentation, verified by SHA-256 |
| Historical primary | [build/primary_sweep_fe6e238](../build/primary_sweep_fe6e238) | 720 job directories, raw 6,564-file index, exact commands, aggregate and validation ledgers, all statistical tables, 11 figures in PDF/PNG/SVG, and analysis scripts and report under `analysis_20261026` |
| Historical launch and calibration | [build/launch_gate_20261026_fe6e238](../build/launch_gate_20261026_fe6e238), `build/pre_sweep_20261014`, `build/research_pilots_20261014_53f480b` | Frozen command descriptors, launcher and gate proofs, scheduler and throughput screening, resource and reverse-write diagnostics, feasibility and exclusions |
| Matched follow-up | [build/matched_followup_eval](../build/matched_followup_eval), `build/matched_followup_20261209` | 240 jobs in `full`, original preflight and launch/build metadata, 15 CSV result tables and six vector figures in `analysis`. Earlier matched smoke, resource and open-loop calibration evidence is retained from the protection inventory. |
| G5 pressure | [build/g5_eval](../build/g5_eval), `build/g5_pressure_20261209` | 320 jobs in `full`, calibration and command/validation ledgers, 13 CSV result tables and seven vector figures in `analysis`. Prior bounded screen, confirmation groups and exploratory natural reverse-cancellation probe are preserved. |
| Official Dynamic PGM integration | [build/official_migration_20261208](../build/official_migration_20261208) | Build/test declarations, Release and Debug logs, six-edge validation, dependency and pre-existing artifact checks, sanitizer availability. |
| Original study executables | `build/AdaptiveCoreResearchPilot.exe`, `build/matched_followup_eval/release/AdaptiveCorePerformanceExperiment.exe`, `build/matched_followup_eval/release/AdaptiveCoreMatchedExperiment.exe`, `build/g5_eval/release/AdaptiveCoreResearchPilot.exe` | Hash-matched executables with adjacent caches or preserved launch metadata. Other narrow test/provenance binaries are listed in the inventory. |
| Source, configurations and protocols | [configs](../configs), [scripts](../scripts), [tests](../tests), [docs](.), [src](../src), [CMake](../CMakeLists.txt) | Git-tracked implementation, deterministic generators, configs, analysis tools, documentation and test suite. Legacy `results/graphs` files and the existing root executable are tracked. |
| Literature audit | `AdaptiveCore_Literature_Audit_Report.docx` | Pre-existing local untracked file. Included in the local backup. |

The first inventory at source checkpoint `1d189c4657e8d75c68b70a15732f2c5828210b48` covered **19,475 files, 7,145,964,027 bytes (6.66 GiB)**. It contained 175 tracked files and 19,300 local-only files. The final backup also includes the consolidation files and an offline Git bundle with the research checkpoints. `SHA256_INVENTORY.csv` in the backup gives relative path, exact bytes, SHA-256, and Git status of each payload. `BACKUP_VERIFICATION.json` records copy verification. All prior checks are verified against their original indexes, including 6,564 primary raw files, 1,944 matched raw files, 4,804 pressure raw files, and the 13,631-file preservation inventory. Overlapping indexes refer to the same payload files.

The inventory includes original evidence and its provenance. Intermediate figure review previews, duplicate analysis drafts, and build caches or objects outside the listed evidence and prior protected inventory are outside its scope. Copied study directories retain their relative layout. Repository-backed files and the Git bundle make the archive portable. The backup resides on the same local drive and covers accidental project-directory loss independent of the checkout.

## Supplementary migration extensions

These results extend the research prototype beyond the original First Review studies. Their checkpoint, executable hashes, raw and derived checksum indexes, seed schedules, and validation ledgers are recorded separately.

| Study | Frozen manifest and report | Local evidence |
|---|---|---|
| Sequence-safe mutation-log compression | [Manifest](../configs/mutation_log_compression_study.json) · [Results](MUTATION_LOG_COMPRESSION_RESULTS.md) | [Preflight](../build/migration_extensions/compression_preflight) · [Final run](../build/migration_extensions/compression_final) · [Analysis](../build/migration_extensions/compression_analysis) |
| Latency-aware scheduling with compression factorial | [Manifest](../configs/latency_migration_scheduler_study.json) · [Results](LATENCY_AWARE_MIGRATION_RESULTS.md) | [Preflight](../build/migration_extensions/scheduler_corrected_preflight) · [Final run](../build/migration_extensions/scheduler_corrected_final) · [Analysis](../build/migration_extensions/scheduler_corrected_analysis) |

## Build and dependencies

- Windows PowerShell and Git. The recorded Release build uses MSYS2 MinGW-w64 GCC/G++ **15.2.0**, C++17, Ninja and CMake 3.20 or later for the documented presets. Inspect the archived CMake caches for the exact configuration. The benchmark and verification launchers used Python 3.11.9.
- Official Dynamic PGM is disabled for the three performance studies. The separate test milestone also used `-DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON` in Release and Debug and verified six paths. The vendored upstream revision for the official adapter is `c6fcf3d34e55eb0061b01e2f49dfcbdb711f1407`.
- The matched and pressure offline analyses used Python 3.12.14 and NumPy 2.3.5, with ReportLab 4.4.9 for vector figures. Historical offline analysis additionally uses Node and Sharp for figure rendering. Its preserved PowerShell script records the original Python and Node locations. PDF rendering for review can use Poppler. Python 3.11+ is required by the SHA-256 verification script.

Typical build commands from the study's source commit in a dedicated checkout:

```powershell
cmake -S . -B build/<study>/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=OFF
cmake --build build/<study>/release --parallel 4
ctest --test-dir build/<study>/release --timeout 120 --output-on-failure
```

Replace `<study>` with the directory used by the archived launcher, or use an isolated directory matched to the CLI. Use `-DCMAKE_BUILD_TYPE=Debug` in a separate build directory for correctness checks. A rebuilt executable is a new binary unless its SHA-256 matches the archived executable.

## Historical primary study

Source `fe6e2386e1338d3f932d4ed6c88878e156a5baf1`, seeds **2026–2045**. The exact program was `build/AdaptiveCoreResearchPilot.exe`. The launcher checks the source commit, frozen manifest and binary hash and requires its successful gate. The saved command was:

```powershell
python build/launch_gate_20261026_fe6e238/launch_frozen.py --execute-primary --output build/primary_sweep_fe6e238
```

The saved `execution_manifest.json` contains each child command and validation record. The gate's `prepared/primary_commands_NOT_EXECUTED.json` records the earlier prepared plan, prior to the completed execution. For an authorized reproduction, use a dedicated checkout of the historical commit, stage the preserved gate and exact executable in the expected layout, and set `--output` to a fresh directory. The archived data is audit evidence and should remain untouched.

For offline historical analysis, place a complete copy of the historical study and required companion evidence in a scratch checkout, then run `build/primary_sweep_fe6e238/analysis_20261026/REPRODUCE_ANALYSIS.ps1` there. Its figures/tables are written alongside the local scripts. Restore Python/Node dependency paths if the scratch host differs. Use the archived checksums for verification-only work. Aggregate and analysis outputs stay with `primary_run_index.csv`, `g5_trajectory_index.csv`, `invalid_run_ledger.csv`, and `analysis_20261026`.

## Matched five-baseline follow-up

Source `06d6db700ada47111b5f8aacafc542454ffadb4d`, seeds **9020–9039**; calibration seeds 9000–9001. The archived full launch produces a single `full` directory with one child per job, preserved manifest, `launch.json`, build cache and `execution_ledger.json`.

```powershell
python scripts/run_matched_followup.py --manifest configs/matched_five_baseline_followup.json --plan
python scripts/run_matched_followup.py --manifest configs/matched_five_baseline_followup.json --build build/matched_followup_eval/release --output build/matched_followup_eval/full --execute
python scripts/analyze_matched_followup.py --raw build/matched_followup_eval/full --output build/matched_followup_eval/analysis
python scripts/plot_matched_followup.py build/matched_followup_eval/analysis
```

The analysis and plotting steps are available in the analysis checkpoint or this final archive. Use fresh output locations for benchmarking or analysis. Shared fingerprints, scheduled timestamps, correct initialization and measurement boundaries are required. Only the timing coverage of the fixed-PGM seed 9034 is excluded by the frozen 1 ms dispatch-p99 gate. Preserve outcome counts and all-outcome-valid sensitivity analysis. The checked tiers require oracle replies, exact contents and protocol integrity.

## G5 pressure study

Source `b760d1f846f45a667c0c285ec51c148d7fbfd7eb`, seeds **9120–9139**; calibration seed 9101. The launcher writes each child's parameters, output and process status under `full`, plus the global `ledger.json`. The analysis produces validity, stage, interval-rate, statistical and figure files under `analysis`.

```powershell
python scripts/g5_pressure.py --manifest configs/g5_pressure_study.json --plan
python scripts/g5_pressure.py --manifest configs/g5_pressure_study.json --build build/g5_eval/release --output build/g5_eval/full --execute
python scripts/analyze_g5_pressure.py --raw build/g5_eval/full --output build/g5_eval/analysis
python scripts/plot_g5_pressure.py build/g5_eval/analysis
python scripts/package_g5_pressure.py build/g5_eval/analysis --runtime build/g5_eval/full_runtime.json --interpretation docs/G5_PRESSURE_RESULTS.md
python tests/G5PressureAnalysisTests.py
```

Bounds are 4 seconds of offered exposure, 4,096 pending entries, a 6-second cooperative migration deadline, an 18-second child watchdog, 90 minutes overall, 4 GiB raw output, and a 256 MiB post-child peak working-set check. Validate fingerprints, schedules and write-only snapshot boundary, exact final state, publication parity, source authority and cleanup. Preserve backlog-terminated and short valid attempts as outcomes. Report scheduler, trajectory and stronger replay-exposure coverage separately. The saved `full_runtime.json` records the observed study wall time and exit status. The pressure analysis tools were committed at the results milestone. The [frozen protocol](G5_PRESSURE_STUDY.md) has exact validity criteria.

## Verification and restoration

Run the verification command against the local backup. It reads payloads only and runs no benchmark.

```powershell
python scripts/preserve_research_evidence.py --verify-backup C:/Users/akhil/AdaptiveCore-Research-Backup-1d189c4
```

To independently check the source tree against existing research indexes and produce a fresh inventory, pass the original deck path or its backup copy:

```powershell
python scripts/preserve_research_evidence.py --deck C:/Users/akhil/AdaptiveCore-Research-Backup-1d189c4/specification/AdaptiveCore_First_Review.pptx --inventory-output build/research_verification_fresh
```

For recovery, verify the payload then clone `provenance/AdaptiveCore.bundle` to a fresh local directory. Check out the source commit for the chosen study. Copy the archived `build/<study>` payload into the corresponding path in that scratch checkout. The official integration test logs are past evidence. The verification commands do not execute them. Treat embedded Windows absolute paths in caches and executed command ledgers as provenance. Rebuild in a fresh directory or adapt offline analysis paths if the installation moved.

## Supplementary migration optimization artifacts

The additional evidence is isolated in `build/admission_followup`. Raw results, launch receipts, executed commands, build caches, original experiment executables, and checksums are local. Git tracks the frozen plans, calibration tables, analysis tools, tests and reports.

| Study | Calibration or preflight jobs | Held-out jobs | Frozen plan and report |
|---|---:|---:|---|
| Admission | 36 + 60 | 600 | [Manifest](../configs/admission_study.json) · [Report and commands](MIGRATION_ADMISSION_RESULTS.md) |
| Selective replay | 30 | 300 | [Manifest](../configs/selective_compression_study.json) · [Report and commands](SELECTIVE_COMPRESSION_RESULTS.md) |
| Scheduling | 24 | 240 | [Manifest](../configs/simplified_scheduling_study.json) · [Report and commands](SIMPLIFIED_SCHEDULING_RESULTS.md) |
| Stage forecasts | 12 | 120 | [Manifest](../configs/stage_migration_study.json) · [Report and commands](STAGE_AWARE_MIGRATION_COSTS.md) |
| Memory and contention | 16 | 160 | [Manifest](../configs/migration_contention_study.json) · [Report and commands](MIGRATION_MEMORY_AND_CONTENTION.md) |

Each run contains the frozen `manifest.json`, exact per-job `ledger.jsonl`, build cache, `launch.json`, execution summary and `SHA256SUMS.txt`. The four-configuration test and extended-history files are separate from performance data. The new archive also preserves pre-edit copies of the shared README, compliance report and inventory. Install GNU C++ 15.2, Ninja, CMake and Python 3.11 with the MinGW runtime on PATH to reproduce the Windows configuration. Verify payload checksums before offline reanalysis. [Validation and preservation](MIGRATION_OPTIMIZATION_VALIDATION.md)

## Formal and event-memory evidence

The formal source and TLC configurations reside under `formal/`. [Formal results](FORMAL_VERIFICATION_RESULTS.md) give the exact command, jar digest, and search bounds. Full TLC logs, mutant counterexamples, partial search state, and receipts remain in `build/formal_memory_followup/formal_final` and `formal_reduced`. The model-checker and portable Java runtime were staged under the ignored build directory.

The [event-memory manifest](../configs/event_memory_study.json), [calibration table](../configs/event_memory_calibration.txt), and [results](MEMORY_AWARE_ADMISSION_RESULTS.md) describe the additional experiments. The run tree contains preliminary receipts and failed preflights, the confirming preflight, held-out ledgers, and checked analysis outputs. Use the case-level SHA-256 inventories to verify the raw evidence before reanalysis. Frozen historical studies retain their prior protocol and denominators.
