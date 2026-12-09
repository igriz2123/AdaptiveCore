"""Render standalone vector figures from the verified G5 tables."""
import argparse
from collections import defaultdict
from pathlib import Path
import math

from reportlab.lib.colors import HexColor
from reportlab.pdfgen.canvas import Canvas

from plot_matched_followup import BLUE, GRAY, GRID, HEIGHT, INK, MUTED, ORANGE, WIDTH, heading, label, line, read

GROUPS = [
    ("ow16k10","bplus","16k overwrite, 10k / forward"),
    ("ow16k10","pgm","16k overwrite, 10k / reverse"),
    ("ow16k40","bplus","16k overwrite, 40k / forward"),
    ("ow16k40","pgm","16k overwrite, 40k / reverse"),
    ("del16k20","bplus","16k delete-heavy, 20k / forward"),
    ("del16k20","pgm","16k delete-heavy, 20k / reverse"),
    ("ow64k40","pgm","64k overwrite, 40k / reverse"),
    ("ow64k80","pgm","64k overwrite, 80k / reverse"),
]
OUTCOME_COLORS = {
    "CONVERGED_DURING_LOAD": (BLUE,"During load"),
    "CONVERGED_AFTER_QUIESCENCE": (HexColor("#49785f"),"After writes ceased"),
    "BACKLOG_LIMIT_CANCELLED": (ORANGE,"Backlog guard"),
    "TIMEOUT_CANCELLED": (HexColor("#95598a"),"Migration deadline"),
    "SETTLEMENT_TIMEOUT_CANCELLED_INFERRED": (HexColor("#95598a"),"Settlement limit"),
    "CONVERGED_DURING_OFFERED_BACKLOG_DRAIN": (HexColor("#427b76"),"During offered backlog drain"),
    "AMBIGUOUS_PUBLICATION_LOAD_BOUNDARY": (GRAY,"Ambiguous boundary"),
}


def rect(c,x,y,w,h,color):
    c.setFillColor(color)
    c.rect(x,y,w,h,stroke=0,fill=1)


def circle(c,x,y,color,r=3):
    c.setFillColor(color)
    c.circle(x,y,r,fill=1,stroke=0)


def usable(data, metric):
    return [float(row[metric]) for row in data if row[metric] != ""]


def same(row,cell,source):
    return row["cell"] == cell and row["source"] == source


def grid(c,x0,y0,w,h,ticks,scale):
    for n in ticks:
        x = scale(n)
        line(c,x,y0,x,y0+h,GRID)
        label(c,x,y0-16,f"{n:g}",8,MUTED,align="center")


def outcomes(c, data, cover):
    heading(c,"Convergence outcomes under pressure","Each row is one configuration and direction. Labels give counts of outcome-valid attempts.")
    actual = list(dict.fromkeys(r["outcome"] for r in data if int(r["count"])))
    for i,(cell,src,name) in enumerate(GROUPS):
        rows = [r for r in data if same(r,cell,src)]
        count = int(rows[0]["n"]) if rows else 0
        y = 462-i*42
        label(c,37,y+4,name)
        if not count:
            label(c,256,y+4,"No outcome-valid jobs",9,MUTED)
        x = 256
        for outcome in actual:
            k = next((int(r["count"]) for r in rows if r["outcome"] == outcome),0)
            if not k:
                continue
            color,_ = OUTCOME_COLORS.get(outcome,(GRAY,outcome))
            w = 492*k/count
            rect(c,x,y,w,16,color)
            label(c,x+w/2,y+4,k,9 if w>24 else 7,HexColor("#ffffff"),True,"center")
            x += w
        label(c,776,y+4,f"n={count}",8,MUTED,align="right")
    for i,outcome in enumerate(actual):
        x,y = 38+(i%4)*188,125-(i//4)*21
        color,name = OUTCOME_COLORS.get(outcome,(GRAY,outcome))
        rect(c,x,y-2,11,9,color)
        label(c,x+17,y,name,8)
    pre = sum(int(r["guard_before_replay"]) for r in cover)
    post = sum(int(r["guard_after_replay"]) for r in cover)
    pre_catchup = sum(int(r["guard_before_catchup"]) for r in cover)
    label(c,38,63,f"Backlog guard breakdown: {pre} before any replay application and {post} after replay progress.",10,MUTED)
    label(c,38,43,f"Of the {pre} pre-application guard cases, {pre_catchup} had no recorded catch-up interval.",9,MUTED)


def lag_panels(c, points):
    heading(c,"Observed sequence lag and pending mutations",
            "Deterministic display sample: the lowest seed with trajectory coverage in each shown configuration.")
    selected = [GROUPS[i] for i in (0,4,6,3)]
    for j,(cell,source,name) in enumerate(selected):
        data = [r for r in points if same(r,cell,source)]
        x0 = 73+400*(j%2)
        y0 = 310-208*(j//2)
        label(c,x0,y0+169,name,10,bold=True)
        if not data:
            label(c,x0,y0+90,"Trajectory coverage unavailable",10,MUTED)
            continue
        seed = min(int(r["seed"]) for r in data)
        data = [r for r in data if int(r["seed"])==seed]
        max_t = max(float(r["relative_ms"]) for r in data)
        max_t = max(5,math.ceil(max_t/5)*5)
        ceiling = max(max(int(r["lag"]),int(r["pending"])) for r in data)
        ymax = max(100,500*math.ceil(ceiling/500))
        x = lambda t: x0+315*t/max_t
        y = lambda v: y0+140*v/ymax
        grid(c,x0,y0,315,140,[0,round(max_t/2,1),max_t],x)
        for value in (0,ymax//2,ymax):
            line(c,x0,y(value),x0+315,y(value))
            label(c,x0-8,y(value)-3,value,7,MUTED,align="right")
        for previous,current in zip(data,data[1:]):
            if int(current["bin_5ms"])-int(previous["bin_5ms"]) != 1:
                continue
            a,b = x(float(previous["relative_ms"])),x(float(current["relative_ms"]))
            for key,color in (("lag",BLUE),("pending",ORANGE)):
                line(c,a,y(int(previous[key])),b,y(int(current[key])),color,.7)
        for o in data:
            for key,color,rad in (("lag",BLUE,1.25),("pending",ORANGE,.6)):
                circle(c,x(float(o["relative_ms"])),y(int(o[key])),color,rad)
        label(c,x0,y0+153,f"Seed {seed}",8,MUTED)
    label(c,38,48,"Horizontal axes show milliseconds from start observation. Vertical axes show mutation counts.",9,MUTED)
    label(c,38,31,"Blue = sequence lag. Orange = pending queue. Missing observations leave gaps. Panel scales differ.",9,MUTED)


def rate_panels(c, descriptive):
    heading(c,"Successful arrivals and observed replay",
            "Dots show medians and bars show IQR over qualifying seeds. Each rate uses its named 1 ms windows.")
    panels = [
        ("active_lambda","active_mu","All observed-active offered windows","Trajectory coverage required"),
        ("positive_replay_lambda","positive_replay_mu","Positive-lag CatchingUp bins with replay","At least three qualifying replay bins"),
    ]
    for i,(cell,src,name) in enumerate(GROUPS):
        label(c,37,435-i*37,name,9)
    for j,(lam,mu,title,subtitle) in enumerate(panels):
        x0 = 250+276*j
        w = 193
        y0 = 147
        subset = [r for r in descriptive if r["arm"]=="online" and r["metric"] in (lam,mu)
                  and r["scope"] in ("trajectory_sufficient","strong_replay_exposure")]
        ceil = max(1, max((float(r["q75"]) for r in subset if r["q75"]), default=1))/1000
        step = 10**math.floor(math.log10(ceil))
        high = math.ceil(ceil/step)*step
        x = lambda n:x0+w*n/high
        label(c,x0,475,title,9,bold=True)
        label(c,x0,459,subtitle,8,MUTED)
        grid(c,x0,y0,w,304,[0,high/2,high],x)
        for i,(cell,src,_) in enumerate(GROUPS):
            y = 438-i*37
            rows = [next((r for r in subset if same(r,cell,src) and r["metric"]==m),None) for m in (lam,mu)]
            if not rows[0] or not rows[0]["median"]:
                label(c,x0+7,y-2,"Unavailable",8,MUTED)
                continue
            for k,(row,color) in enumerate(zip(rows,(BLUE,ORANGE))):
                if row and row["median"]:
                    yy = y+4-9*k
                    line(c,x(float(row["q25"])/1000),yy,x(float(row["q75"])/1000),yy,color,1.8)
                    circle(c,x(float(row["median"])/1000),yy,color)
            label(c,x0+w+8,y-2,f"n={rows[0]['n']}",7,MUTED)
    label(c,38,82,"Rates are thousands of mutation events/s. Blue = successful foreground returns. Orange = replay applications.",9,MUTED)
    label(c,38,62,"Positive-lag replay bins select observed bursts and do not measure continuous service capacity.",9,MUTED)


def stages(c, rows):
    heading(c,"Migration stages by configuration","Medians among attempts with each stage measured. Stage times may overlap. Blank cells are unavailable.")
    columns = [("Snapshot","snapshot_ms"),("Build","build_ms"),("Catch-up","catchup_ms"),
               ("Prepare","prepare_ms"),("Total","migration_ms")]
    for i,(name,_) in enumerate(columns):
        label(c,310+99*i,465,name,9,bold=True,align="center")
    for i,(cell,source,name) in enumerate(GROUPS):
        y = 429-40*i
        if i%2==0:
            rect(c,36,y-12,747,27,HexColor("#eef3f6"))
        label(c,43,y,name,9)
        subset = [r for r in rows if same(r,cell,source) and r["arm"]=="online"]
        for j,(_,metric) in enumerate(columns):
            row = next((r for r in subset if r["metric"]==metric),None)
            if row and row["median"]:
                label(c,310+99*j,y,f"{float(row['median']):,.2f}",10,INK,False,"center")
                label(c,310+99*j,y-9,f"n={row['n']}",6,MUTED,False,"center")
    label(c,39,79,"Durations are milliseconds. Total includes terminal cleanup or reader drain where applicable.",9,MUTED)


def paired_table(c, data, metrics, title, subtitle, note):
    heading(c,title,subtitle)
    series = {r["arm_a"]:{} for r in data if r["scope"]=="eligible_online_minus_fixed"}
    for r in data:
        if r["scope"]=="eligible_online_minus_fixed":
            series[r["arm_a"]][r["metric"]]=r
    for j,(name,_,_) in enumerate(metrics):
        label(c,280+180*j,464,name,9,bold=True,align="center")
    for i,(cell,src,name) in enumerate(GROUPS):
        y = 432-41*i
        if i%2==0:
            rect(c,34,y-14,751,32,HexColor("#eef3f6"))
        label(c,38,y,name,9)
        for j,(_,metric,precision) in enumerate(metrics):
            r = series.get(f"{cell}-{src}-online",{}).get(metric)
            x = 280+180*j
            if not r or not r["mean"]:
                label(c,x,y,"Unavailable",8,MUTED,align="center")
                continue
            label(c,x,y+3,f"{float(r['mean']):+.{precision}f}   (n={r['n']})",10,BLUE,True,"center")
            ci = (f"[{float(r['ci_low']):+.{precision}f}, {float(r['ci_high']):+.{precision}f}]"
                  if r["ci_low"] else "Interval unavailable")
            label(c,x,y-9,ci,8,MUTED,align="center")
    label(c,38,67,note,9,MUTED)


def readiness_and_validity(c, per_job, valid, cover):
    heading(c,"Readiness observations and evidence coverage",
            "An observed post-write zero-lag state and a later Ready hook bound distinct conditions.")
    c1 = [("Scheduled metric coverage","scheduler_ok"),("Trajectory coverage","weak_trajectory_ok"),
          ("Stronger replay exposure","strong_trajectory_n"),("Post-write zero lag to Ready","readiness_zero_lag_observed")]
    for i,(text,_) in enumerate(c1):
        label(c,272+143*i,462,text,7.7,bold=True,align="center")
    for i,(cell,src,name) in enumerate(GROUPS):
        y = 432-28*i
        label(c,36,y,name,8.5)
        row = next((r for r in cover if same(r,cell,src)),None)
        if row:
            for j,(_,k) in enumerate(c1):
                label(c,272+143*j,y,f"{row[k]}/{row['outcome_n']}",9,MUTED,align="center")
    gaps = usable(per_job,"post_write_zero_to_ready_ms")
    message = (f"Observed lower bounds to Ready: {min(gaps):.2f} to {max(gaps):.2f} ms across {len(gaps)} runs."
               if gaps else "A post-write zero-lag observation before Ready was unavailable in this study.")
    label(c,37,157,message,10)
    valid_n = sum(r["outcome_valid"]=="True" for r in valid)
    metric_n = sum(r["metric_coverage_valid"]=="True" for r in valid)
    label(c,37,128,f"All jobs: {valid_n}/{len(valid)} outcome valid. {metric_n}/{len(valid)} meet scheduled metric coverage.",10)
    label(c,37,101,"Trajectory and stronger replay coverage apply to migrations only. Outcome denominators retain short and guard-limited runs.",9,MUTED)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("analysis",type=Path)
    base = parser.parse_args().analysis
    d = lambda name: read(base,name+".csv")
    course, ds, p = d("coverage"),d("descriptive"),d("exploratory_paired")
    points = d("trajectory_observations_5ms") if (base/"trajectory_observations_5ms.csv").exists() else []
    pages = [
        ("01_outcomes",outcomes,(d("outcomes"),course)),
        ("02_lag",lag_panels,(points,)),
        ("03_rates",rate_panels,(ds,)),
        ("04_stages",stages,(ds,)),
        ("05_foreground",paired_table,(p,[("Response p99 (ms)","response_p99_ms",3),
             ("Service p99 (ms)","service_p99_ms",3),("In-window ops/s","fixed_window_ops_s",1)],
             "Foreground overhead","Online minus matched fixed-source control, restricted to scheduler-eligible pairs.",
             "Mean differences and exploratory 95% BCa intervals. Both arms receive the same offered trace.")),
        ("06_resources",paired_table,(p,[("Whole-call CPU (ms)","cpu_ms",1),("Peak working set (MiB)","peak_working_set_mib",2),
             ("End private commit (MiB)","private_commit_end_mib",2)],
             "Process resource overhead","Online minus matched fixed-source control, restricted to scheduler-eligible pairs.",
             "Mean differences and exploratory 95% BCa intervals. OS figures include the process and harness.")),
        ("07_coverage",readiness_and_validity,(d("per_job"),d("validity"),course)),
    ]
    folder = base/"figures"
    folder.mkdir(exist_ok=False)
    pdf = Canvas(str(base/"G5_PRESSURE_FIGURES.pdf"),pagesize=(WIDTH,HEIGHT),invariant=1)
    pdf.setTitle("AdaptiveCore G5 convergence pressure")
    inventory = []
    for index,(name,draw,args) in enumerate(pages,1):
        vector = Canvas(str(folder/(name+".pdf")),pagesize=(WIDTH,HEIGHT),invariant=1)
        vector.setTitle(name)
        for c in (pdf,vector):
            draw(c,*args)
            c.showPage()
        vector.save()
        inventory.append(f"| {index} | [{name}](figures/{name}.pdf) |")
    pdf.save()
    (base/"FIGURE_INVENTORY.md").write_text("# G5 figure inventory\n\n| Combined PDF page | Standalone vector figure |\n|---:|---|\n"+
                                           "\n".join(inventory)+"\n",encoding="utf-8")


if __name__=="__main__":
    main()
