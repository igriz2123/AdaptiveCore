"""Write a compact Markdown report and inventory for an analyzed G5 launch."""
import argparse
import csv
import json
from pathlib import Path
import sys
import reportlab

sys.dont_write_bytecode = True
from analyze_g5_pressure import AFTER, BACKLOG, DURING, sha
from plot_g5_pressure import GROUPS


def table(header, rows):
    return "\n".join(["| "+" | ".join(header)+" |",
                     "| "+" | ".join(["---"]*len(header))+" |",
                     *("| "+" | ".join(map(str,row))+" |" for row in rows)])


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def csv_file(base, name):
    with (base/name).open(encoding="utf-8",newline="") as f:
        return list(csv.DictReader(f))


def summary(base, runtime):
    m = load(base/"analysis_metadata.json")
    outcomes = csv_file(base,"outcomes.csv")
    cover = csv_file(base,"coverage.csv")
    stats = csv_file(base,"primary_rate_paired.csv")
    desc = csv_file(base,"descriptive.csv")
    valid = csv_file(base,"validity.csv")
    record = csv_file(base,"per_job.csv")
    valid_online = sum(r["arm"]=="online" and r["outcome_valid"]=="True" for r in valid)
    valid_fixed = m["outcome_valid"]-valid_online
    attempted_seeds = len({r["seed"] for r in valid if r["attempted"]=="True"})
    guard_pre = sum(int(r["guard_before_replay"]) for r in cover)
    guard_post = sum(int(r["guard_after_replay"]) for r in cover)
    guard_pre_catchup = sum(int(r["guard_before_catchup"]) for r in cover)
    gap = [float(r["post_write_zero_to_ready_ms"]) for r in record if r.get("post_write_zero_to_ready_ms")]
    outcomes_table, coverage_table, rate_table, overhead_table = [], [], [], []
    costs = csv_file(base,"exploratory_paired.csv")
    def outcome_cell(group, label):
        row = next((r for r in group if r["outcome"]==label),None)
        return f"{row['count']}/{row['n']} [{float(row['ci_low']):.3f}, {float(row['ci_high']):.3f}]" if row else "Unavailable"
    def fmt(row,metric,scope):
        v = next((r for r in row if r["metric"]==metric and r["scope"]==scope),None)
        return f"{float(v['median']):,.0f} (n={v['n']})" if v and v["median"] else "Unavailable"
    for cell,source,name in GROUPS:
        os = [r for r in outcomes if r["cell"]==cell and r["source"]==source]
        other = [r for r in os if r["outcome"] not in (DURING,AFTER,BACKLOG) and int(r["count"])]
        outcomes_table.append((name,*[outcome_cell(os,k) for k in (DURING,AFTER,BACKLOG)],
                               ", ".join(outcome_cell(os,r["outcome"])+" "+r["outcome"] for r in other) or "0"))
        row = next((r for r in cover if r["cell"]==cell and r["source"]==source),None)
        if row is None:
            coverage_table.append((name,*["0"]*6))
        else:
            coverage_table.append((name,row["outcome_n"],row["scheduler_ok"],row["weak_trajectory_ok"],
                                  row["strong_trajectory_n"],row["guard_before_replay"],row["guard_after_replay"]))
        data = [r for r in desc if r["cell"]==cell and r["source"]==source and r["arm"]=="online"]
        rate_table.append((name,fmt(data,"active_lambda","trajectory_sufficient"),fmt(data,"active_mu","trajectory_sufficient"),
                           fmt(data,"positive_replay_lambda","strong_replay_exposure"),fmt(data,"positive_replay_mu","strong_replay_exposure")))
        effects = {r["metric"]:r for r in costs if r["scope"]=="eligible_online_minus_fixed"
                   and r["arm_a"]==f"{cell}-{source}-online"}
        values = []
        for key,precision in (("response_p99_ms",3),("fixed_window_ops_s",1),("cpu_ms",1),("peak_working_set_mib",2)):
            r = effects.get(key)
            if r is None or not r["mean"]:
                values.append("Unavailable")
                continue
            estimate = f"{float(r['mean']):+.{precision}f}"
            interval = (f"[{float(r['ci_low']):+.{precision}f}, {float(r['ci_high']):+.{precision}f}]"
                        if r["ci_low"] else "CI unavailable")
            values.append(f"{estimate} {interval} (n={r['n']})")
        overhead_table.append((name,*values))
    inference = [(r["arm_a"]+" vs "+r["arm_b"],r["n"],r["a_only"],r["b_only"],
                  f"{float(r['paired_proportion_difference']):+.2f}" if r["paired_proportion_difference"] else "Unavailable",
                  f"{float(r['p_holm']):.4g}" if r["p_holm"] else "Unavailable") for r in stats]
    gap_text = (f"{len(gap)} attempts had post-write zero lag observed before Ready. Observed lower bounds "
                f"ranged from {min(gap):.3f} to {max(gap):.3f} ms." if gap else
                "The logger captured no post-write zero-lag observation before Ready in this launch.")
    notes = [
        "# G5 convergence pressure evaluation",
        (f"The frozen plan produced **{m['outcome_valid']}/{m['planned']} outcome-valid jobs**. "
         f"The sample contains {valid_online} online attempts and {valid_fixed} fixed-source controls. "
         f"{m['metric_coverage_valid']} jobs met scheduled metric coverage, {m['trajectory_valid']} online attempts met "
         f"trajectory coverage, and {m['strong_trajectory_valid']} also met the stronger replay-exposure rule."),
        "## Provenance and execution",
        (f"Source commit `{m['launch']['head']}`. Manifest SHA-256 `{m['launch']['manifest_sha256']}`. "
         f"Executable SHA-256 `{m['launch']['executable_sha256']}`. Release, GNU 15.2.0, Ninja and educational PGM. "
         f"{attempted_seeds} evaluation seed blocks were attempted serially on one Windows host. The calibration seed is distinct."),
        (f"Attempted {m['attempted']}. Completed {m['completed']}. Hard-invalid {m['hard_invalid']}. "
         f"Incomplete {m['incomplete']}. Unattempted {m['unattempted']}. Watchdogs {m['watchdogs']}. "
         f"Runtime {runtime['wall_seconds']:.2f} s. Raw output {m['raw_bytes']/2**30:.3f} GiB."),
        "## Terminal outcomes",
        "Counts use all outcome-valid attempts. Brackets are exact 95% binomial proportion intervals.",
        table(("Configuration","During load","After writes ceased","Backlog guard","Other"),outcomes_table),
        (f"The backlog guard fired {guard_pre} times before any replay application and {guard_post} times after replay progress. "
         f"Within the pre-application group, {guard_pre_catchup} lacked a recorded catch-up interval and "
         f"{guard_pre-guard_pre_catchup} had entered catch-up."),
        "## Primary rate contrasts",
        ("The outcome is convergence during load. Each row pairs the same seed across two rates with shape, "
         "starting population and offered horizon held fixed. Holm adjustment covers the three exact discordance tests."),
        table(("Higher vs lower offered rate","Pairs","Higher only","Lower only","Paired risk difference","Holm p"),inference),
        "## Replay coverage and measured rates",
        table(("Configuration","Outcome n","Timing n","Trajectory n","Stronger n","Guard before replay","Guard after replay"),coverage_table),
        ("Median successful foreground returns and applied candidate events per second use the same complete 1 ms windows. "
         "The positive-lag columns additionally require sampled CatchingUp with positive lag and replay events. "
         "Trajectory coverage and sustained replay exposure are distinct. Same-bin events and observations do not imply "
         "continuous service occupancy."),
        table(("Configuration","Active arrivals/s","Active applies/s","Positive-lag arrivals/s","Positive-lag applies/s"),rate_table),
        gap_text,
        "## Foreground, stages, and resource attribution",
        ("Drain-inclusive throughput and completions in the fixed offered horizon are separate. Service and response p50/p95/p99 "
         "use the deterministic stride-32 sample. The paired tables require both arms to pass the scheduler gate for timing comparisons. "
         "All reported differences are seed-paired and exploratory outside the three primary outcome tests. "
         "Process CPU, peak working set and private commit include the workload and measurement harness. "
         "Peak retained-log bytes estimate logical retained records. Exact snapshot bytes were unavailable in the frozen pressure CSVs. "
         "Publication duration covers the recorded publication step, and the stage intervals can overlap."),
        ("Paired means below use online minus fixed-source with exploratory 95% BCa intervals. "
         "For a publishing online attempt, the target can serve the rest of the workload, so this is an end-to-end arm contrast."),
        table(("Configuration","Response p99 (ms)","In-window ops/s","Process CPU (ms)","Peak working set (MiB)"),overhead_table),
        "## Tables and figures",
        "[Validity ledger](validity.csv) · [Outcome intervals](outcomes.csv) · [Coverage](coverage.csv) · [Matched fingerprints](paired_fingerprints.csv)",
        "[Primary tests](primary_rate_paired.csv) · [Matched direction tests](direction_outcome_paired.csv) · [Exploratory effects](exploratory_paired.csv)",
        "[Run-level metrics](per_job.csv) · [Descriptive statistics](descriptive.csv) · [Conditional stages](conditional_stages.csv) · [Active 1 ms event windows](active_event_windows_1ms.csv)",
        "[Figure inventory](FIGURE_INVENTORY.md) · [Vector figure packet](G5_PRESSURE_FIGURES.pdf) · [Raw checksums](raw_checksums.csv) · [Output checksums](output_checksums.json)",
    ]
    return "\n\n".join(notes)+"\n"


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("analysis",type=Path)
    p.add_argument("--runtime",type=Path,required=True)
    p.add_argument("--interpretation",type=Path,required=True)
    args = p.parse_args()
    base = args.analysis
    text = summary(base,load(args.runtime))+"\n"+args.interpretation.read_text(encoding="utf-8")
    (base/"RESEARCH_ANALYSIS_REPORT.md").write_text(text,encoding="utf-8")
    sources = [Path(p) for p in ("scripts/analyze_g5_pressure.py","scripts/plot_g5_pressure.py",
                               "scripts/package_g5_pressure.py","scripts/g5_pressure.py","scripts/research_telemetry.py",
                               "scripts/analyze_matched_followup.py","scripts/plot_matched_followup.py",
                               "scripts/run_research_pilots.py","scripts/run_performance_cases.py",
                               "configs/g5_pressure_study.json")]
    files = {p.relative_to(base).as_posix():sha(p) for p in sorted(base.rglob("*")) if p.is_file()
             and p.name != "output_checksums.json"}
    (base/"output_checksums.json").write_text(json.dumps({
        "files":files,"sources":{p.as_posix():sha(p) for p in sources},
        "interpretation":{args.interpretation.as_posix():sha(args.interpretation)},"reportlab":reportlab.Version,
        "runtime":load(args.runtime)},indent=2)+"\n",encoding="utf-8")


if __name__=="__main__":
    main()
