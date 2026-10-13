"""Render diagnostic source/replay rates and observed lag using ReportLab charts."""
import argparse
import json
from pathlib import Path

from reportlab.graphics.shapes import Drawing, String
from reportlab.graphics.charts.lineplots import LinePlot
from reportlab.graphics import renderSVG
from reportlab.lib import colors


def plot(summary, output):
    data = json.loads(Path(summary).read_text())
    runs = data[0]["runs"]
    selected = [next(r for r in runs if r["name"].endswith("refine-2000")),
                next(r for r in runs if r["name"].endswith("source-high-guard"))]
    drawing = Drawing(760, 560)
    drawing.add(String(380, 540, "Prototype convergence diagnostics: exact bins, sampled status", textAnchor="middle", fontName="Helvetica-Bold", fontSize=13))
    drawing.add(String(380, 523, "Single pilots; curves do not establish a universal replay-capacity threshold", textAnchor="middle", fontSize=9))
    blue, orange, gray = colors.HexColor("#2364AA"), colors.HexColor("#C66A16"), colors.HexColor("#444444")
    for row, run in enumerate(selected):
        base_y = 300 if row == 0 else 72
        title = "2k offered ops/s: model preparation defers cutover" if row == 0 else "1M diagnostic: backlog cancellation, not a primary load"
        drawing.add(String(58, base_y+198, title, fontName="Helvetica-Bold", fontSize=10))
        windows = run["windows"]
        rate_series = []
        for field in ("SourceLambdaMutationsPerSecond", "MuApplicationsPerSecond"):
            points = []
            for w in windows:
                start, end = int(w["IntervalStartNs"])/1e6, int(w["IntervalEndNs"])/1e6
                if row == 0 and not 30 <= start <= 130:
                    continue
                if w[field]:
                    points.extend([(start, float(w[field])/1000), (end, float(w[field])/1000)])
            rate_series.append(points)
        rate = LinePlot();rate.x=58;rate.y=base_y+30;rate.width=295;rate.height=140;rate.data=rate_series
        rate.lines[0].strokeColor=blue;rate.lines[1].strokeColor=orange
        rate.lines[0].strokeWidth=0.7;rate.lines[1].strokeWidth=0.7
        rate.yValueAxis.valueMin=0;rate.xValueAxis.labels.fontSize=7;rate.yValueAxis.labels.fontSize=7
        drawing.add(rate)
        drawing.add(String(58,base_y+178,"Captured-source lambda (blue), replay mu (orange)",fontSize=8))
        drawing.add(String(58,base_y+12,"Time from foreground start (ms); rates in thousands/s",fontSize=8))
        lag_data=[]
        for field in ("SequenceLag", "PendingEntries", "DetachedUnappliedEntries"):
            points=[]
            for w in windows:
                if not w[field] or w["MigrationStage"] in ("Completed","Cancelled","Failed","Idle"):
                    continue
                t=int(w["StatusReadEndNs"])/1e6
                if row==0 and not 30<=t<=130:
                    continue
                points.append((t,float(w[field])))
            lag_data.append(points)
        if all(lag_data):
            lag=LinePlot();lag.x=412;lag.y=base_y+30;lag.width=290;lag.height=140;lag.data=lag_data
            for i,color in enumerate((blue,orange,gray)):
                lag.lines[i].strokeColor=color;lag.lines[i].strokeWidth=0.7
            lag.yValueAxis.valueMin=0;lag.xValueAxis.labels.fontSize=7;lag.yValueAxis.labels.fontSize=7
            drawing.add(lag)
        drawing.add(String(412,base_y+178,"Observed lag (blue), queued (orange), detached (gray)",fontSize=8))
        drawing.add(String(412,base_y+12,"Read-end times; connections are guides between observations",fontSize=8))
        if row:
            core_max=int(run["migrations"][0]["MaximumObservedSequenceLag"])
            polled=run["window_summary"]["maximum_sampled_lag"]
            drawing.add(String(412,base_y-3,f"Core maximum lag: {core_max:,}; polled maximum: {polled:,}",fontSize=8))
    drawing.add(String(58,28,"Polling missed the exact cancellation peak. Terminal frozen lag is excluded from the observed trajectory.",fontSize=8))
    drawing.add(String(58,14,"Source rates exclude writes after capture closes. Mutation and replay bins share the same steady-clock origin.",fontSize=8))
    output=Path(output)
    if output.exists():
        raise ValueError("Refusing existing chart output")
    renderSVG.drawToFile(drawing,str(output))


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--summary",required=True)
    parser.add_argument("--output",required=True)
    args=parser.parse_args()
    plot(args.summary,args.output)
