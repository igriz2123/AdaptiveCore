"""Render vector research figures from the follow-up analysis tables."""
import argparse
import csv
from pathlib import Path

import numpy as np
from reportlab.lib.colors import HexColor, white
from reportlab.pdfgen.canvas import Canvas

INK = HexColor("#202833")
MUTED = HexColor("#536174")
GRID = HexColor("#dae2ea")
BLUE = HexColor("#156887")
ORANGE = HexColor("#ae501d")
GRAY = HexColor("#606d7b")
ARMS = ["fixed-bplus", "fixed-pgm", "historical", "online-enabled", "online-disabled"]
LABELS = ["Fixed B+Tree", "Fixed PGM", "Historical AdaptiveIndex", "Online, cancel enabled", "Online, cancel disabled"]
COLORS = [GRAY, GRAY, GRAY, BLUE, ORANGE]
WIDTH, HEIGHT = 820, 600


def read(folder, name):
    with (folder/name).open(encoding="utf-8", newline="") as stream:
        return list(csv.DictReader(stream))


def label(canvas, x, y, value, size=10, color=INK, bold=False, align="left"):
    canvas.setFillColor(color)
    canvas.setFont("Helvetica-Bold" if bold else "Helvetica", size)
    {"left":canvas.drawString, "right":canvas.drawRightString, "center":canvas.drawCentredString}[align](x,y,str(value))


def line(canvas, x0, y0, x1, y1, color=GRID, width=.7):
    canvas.setStrokeColor(color)
    canvas.setLineWidth(width)
    canvas.line(x0,y0,x1,y1)


def heading(canvas, name, subtitle):
    canvas.setFillColor(white)
    canvas.rect(0,0,WIDTH,HEIGHT,stroke=0,fill=1)
    label(canvas,32,555,name,23,bold=True)
    label(canvas,32,530,subtitle,11,MUTED)
    line(canvas,32,513,788,513)


def axis(canvas, x0, y0, width, height, positions, caption):
    for fraction,text in positions:
        x = x0 + width*fraction
        line(canvas,x,y0,x,y0+height)
        label(canvas,x,y0-15,text,8,MUTED,align="center")
    label(canvas,x0+width/2,y0-31,caption,9,MUTED,align="center")


def point_panel(canvas, records, arms, metric, x0, y0, width, height, ticks, caption,
                logarithmic=False, colors=None):
    ticks = np.array(ticks,dtype=float)
    limits = np.log10(ticks) if logarithmic else ticks
    pos = lambda z: (np.log10(z) if logarithmic else z)-limits[0]
    x = lambda z: float(x0+width*pos(z)/(limits[-1]-limits[0]))
    axis(canvas,x0,y0,width,height,[(pos(t)/(limits[-1]-limits[0]), f"{t:g}") for t in ticks],caption)
    for index,arm in enumerate(arms):
        colors = colors if colors is not None else COLORS
        color = colors[index]
        values = [float(r[metric]) for r in records if r["arm"] == arm and r[metric] != ""]
        y = y0+height-(index+.5)*height/len(arms)
        if not values:
            continue
        for j,value in enumerate(values):
            canvas.setFillColor(color)
            canvas.circle(x(value), y+((j*7)%11-5)*.95,1.4,fill=1,stroke=0)
        q25, med, q75 = np.quantile(values,[.25,.5,.75])
        line(canvas,x(q25),y-9,x(q75),y-9,color,2.1)
        line(canvas,x(med),y-12,x(med),y-6,INK,1.5)


def baseline_figure(canvas, performance):
    eligible = [r for r in performance if r["scheduler_pass"] == "True"]
    heading(canvas,"Five-baseline foreground performance",
            "Dots are seed-level runs. Lines show the middle 50%; ticks mark medians. Fixed PGM has 19 eligible runs.")
    for i, name in enumerate(LABELS):
        label(canvas,38,195+270-(i+.5)*54-4,name,10,COLORS[i])
    point_panel(canvas,eligible,ARMS,"response_p99_ms",205,195,240,270,[.4,1,2,5,10,20,50],
                "Whole-trace response p99 (ms, log scale)",True)
    point_panel(canvas,eligible,ARMS,"fixed_window_ops_s",522,195,245,270,[4500,6000,7500,9000,10000],
                "Completions/s in 76.8 ms")
    label(canvas,38,116,"Offered load 10,000 ops/s. The fixed window counts completions before the deadline.",10,MUTED)
    label(canvas,38,95,"A historical run completed 383/768 operations within the window and drained the remainder.",10,MUTED)


def effect_figure(canvas, effects):
    heading(canvas,"Paired effects of running online with cancellation",
            "Enabled minus comparator, restricted to pairs meeting the dispatch-lateness coverage rule.")
    for i,name in enumerate((LABELS[0],LABELS[1],LABELS[2],LABELS[4])):
        label(canvas,38,220+236-(i+.5)*59-4,name)
    for x0,width,metric,ticks,unit in (
        (205,246,"response_p99_ms",[-50,-40,-30,-20,-10,0,5],"Response p99 difference (ms)"),
        (530,240,"fixed_window_ops_s",[-100,0,300,600,900,1300],"Fixed-window rate difference (ops/s)")):
        x = lambda v: x0+width*(v-ticks[0])/(ticks[-1]-ticks[0])
        axis(canvas,x0,220,width,236,[((x(t)-x0)/width,t) for t in ticks],unit)
        line(canvas,x(0),220,x(0),456,MUTED,1)
        for i,row in enumerate(r for r in effects if r["scope"] == "scheduler_eligible" and r["metric"] == metric):
            y = 456-(i+.5)*59
            if row["ci_low"]:
                lo,hi = x(float(row["ci_low"])),x(float(row["ci_high"]))
                line(canvas,lo,y,hi,y,BLUE,1.5)
                for end in (lo,hi):
                    line(canvas,end,y-4,end,y+4,BLUE,1.2)
            canvas.setFillColor(BLUE)
            canvas.circle(x(float(row["mean"])),y,3.4,fill=1,stroke=0)
    label(canvas,38,147,"Dots show paired means and bars show 95% BCa intervals.",10,MUTED)
    label(canvas,38,126,"Holm-adjusted signed-rank tests support p99 differences versus fixed PGM and historical AdaptiveIndex.",10,MUTED)


def controller_figure(canvas, outcomes, decisions):
    heading(canvas,"Workload reversal and controller outcomes",
            "Events are aligned by offered operation ID. Counts summarize the full 20-seed scheduled sample per arm.")
    x = lambda i: 96+float(i)*.87
    for start,end,name,color in [(0,128,"Point lookups",HexColor("#e1edf0")),
                                 (128,256,"Mixed operations",HexColor("#f3e7d9")),
                                 (256,768,"Point lookups",HexColor("#e1edf0"))]:
        canvas.setFillColor(color)
        canvas.rect(x(start),447,x(end)-x(start),25,stroke=0,fill=1)
        label(canvas,(x(start)+x(end))/2,457,name,8,align="center")
    for i in (0,128,192,256,384,768):
        line(canvas,x(i),334,x(i),447)
        label(canvas,x(i),319,i,8,MUTED,align="center")
    label(canvas,426,302,"Offered operation ID",9,MUTED,align="center")
    actions = {"1":"Start","2":"Cancel","4":"Suppress"}
    for j,arm in enumerate(ARMS[-2:]):
        color = COLORS[-2+j]
        y = 419-58*j
        label(canvas,38,y-3,"Enabled" if j == 0 else "Disabled",9,color,bold=True)
        events = {(int(r["observation"]),r["action"]) for r in decisions if r["arm"] == arm and
                  (r["action"] in ("1","2") or "disabled by ablation" in r["reason"])}
        for i,action in sorted(events):
            canvas.setFillColor(color)
            canvas.circle(x(i),y,3.5,fill=1,stroke=0)
            label(canvas,x(i),y+11,actions[action],8,color,align="center")
    columns = [("Attempts","attempts"),("Cancelled","natural_cancellations"),("Suppressed","suppression_decisions"),
               ("Published","total_publications"),("Cleanup passed","cleanup_passes")]
    for i,(name,key) in enumerate(columns):
        cx = 260+110*i
        label(canvas,cx,245,name,9,bold=True,align="center")
        for j,arm in enumerate(ARMS[-2:]):
            count = sum(int(r[key]) for r in outcomes if r["arm"] == arm)
            label(canvas,cx,213-j*24,count,12,COLORS[-2+j],bold=True,align="center")
    for j,arm in enumerate(ARMS[-2:]):
        label(canvas,42,213-j*24,LABELS[-2+j],10,COLORS[-2+j])
    label(canvas,42,132,"Enabled arms restarted after the second point-read window and published their second candidate.",10,MUTED)
    label(canvas,42,111,"The disabled controller suppressed reversal twice per seed. Each first candidate published.",10,MUTED)


def resource_figure(canvas, performance):
    heading(canvas,"Process CPU and peak resident memory",
            "All 20 outcome-valid runs per arm. Each dot is one process. Bars show the middle 50% of observed values.")
    for i, name in enumerate(LABELS):
        label(canvas,38,195+270-(i+.5)*54-4,name,10,COLORS[i])
    for i,metric,ticks,caption in (
        (0,"process_cpu_ms",[0,25,50,75,100,125],"Whole-call process CPU (ms)"),
        (1,"peak_working_set_mib",[5.6,5.8,6,6.2,6.4,6.6],"Process peak working set (MiB)")):
        point_panel(canvas,performance,ARMS,metric,205+317*i,195,245,270,ticks,caption)
    label(canvas,38,117,"Process CPU includes initialization, foreground, settlement and validation. OS CPU counters are coarse.",10,MUTED)
    label(canvas,38,96,"Process peak working set includes the measurement harness and trace storage.",10,MUTED)


def control_figure(canvas, controls):
    heading(canvas,"Same-trigger control in the checked harness",
            "Twenty seed pairs use B+Tree to educational PGM after 128 requests. The checked pass is unpaced.")
    arms = ["control-online","control-forced"]
    for i,text in enumerate(["Online migration","Forced synchronous"]):
        label(canvas,38,370-i*112,text,11,[BLUE,ORANGE][i])
    point_panel(canvas,controls,arms,"migration_ms",205,204,240,224,[0,2,4,6,8,10],
                "Migration duration (ms)",colors=[BLUE,ORANGE])
    point_panel(canvas,controls,arms,"checked_p99_ms",527,204,240,224,[.001,.01,.1,1,3],
                "Checked foreground p99 (ms, log scale)",True,[BLUE,ORANGE])
    label(canvas,38,128,"Dots show run-level observations and lines show IQR. Quantile ticks mark medians.",10,MUTED)
    label(canvas,38,108,"Checked timing includes harness coordination and describes a separate experiment.",10,MUTED)


def validity_figure(canvas, validity):
    heading(canvas,"Validity and correctness coverage",
            "Coverage is tier-specific. The scheduler rule applies to scheduled performance runs.")
    tiers = [("Scheduled performance","performance"),("Checked correctness","checked"),("Same-trigger control","same_trigger")]
    for x,name in [(364,"Planned"),(465,"Completed"),(590,"Outcome valid"),(727,"Coverage valid")]:
        label(canvas,x,443,name,10,bold=True,align="center")
    for i,(name,tier) in enumerate(tiers):
        subset = [r for r in validity if r["tier"] == tier]
        y = 405-i*47
        canvas.setFillColor(HexColor("#eef3f6"))
        canvas.rect(33,y-16,753,35,stroke=0,fill=1)
        label(canvas,49,y-2,name,11)
        for x,k in [(364,None),(465,"completed"),(590,"outcome_valid"),(727,"metric_coverage_valid")]:
            count = len(subset) if k is None else sum(r[k] == "True" for r in subset)
            label(canvas,x,y-2,count,12,bold=True,align="center")
    label(canvas,40,221,"All checked companion and same-trigger jobs passed the read-reply oracle and final-state validation.",10,MUTED)
    label(canvas,40,198,"One fixed-PGM run exceeded the frozen 1 ms dispatch-p99 cutoff. Its outcome enters sensitivity analysis.",10,MUTED)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("analysis", type=Path)
    args = parser.parse_args()
    folder = args.analysis
    figures = folder/"figures"
    figures.mkdir(exist_ok=False)
    performance = read(folder,"performance_per_seed.csv")
    pages = [
        ("01_baselines",baseline_figure,(performance,)),
        ("02_paired_effects",effect_figure,(read(folder,"primary_paired.csv"),)),
        ("03_controller",controller_figure,(read(folder,"cancellation_per_seed.csv"), read(folder,"controller_events.csv"))),
        ("04_resources",resource_figure,(performance,)),
        ("05_same_trigger",control_figure,(read(folder,"same_trigger_per_seed.csv"),)),
        ("06_validity",validity_figure,(read(folder,"job_validity.csv"),)),
    ]
    combined = Canvas(str(folder/"MATCHED_FOLLOWUP_FIGURES.pdf"),pagesize=(WIDTH,HEIGHT),invariant=1)
    combined.setTitle("AdaptiveCore matched five-baseline follow-up")
    for name,draw,params in pages:
        vector = Canvas(str(figures/(name+".pdf")),pagesize=(WIDTH,HEIGHT),invariant=1)
        vector.setTitle(name)
        for canvas in (vector,combined):
            draw(canvas,*params)
            canvas.showPage()
        vector.save()
    combined.save()


if __name__ == "__main__":
    main()
